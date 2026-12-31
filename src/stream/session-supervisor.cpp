/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 moonlight-obs contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "session-supervisor.hpp"
#include "config/identity-manager.hpp"
#include "config/plugin-config.hpp"
#include "network/host-discovery.hpp"
#include "network/nv-http.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <exception>

namespace moonlight_obs {

namespace {

constexpr int kInitialBackoffMs = 1000;
constexpr int kMaxBackoffMs = 5000;
constexpr uint64_t kStallIdrMs = 3000;
constexpr uint64_t kStallIdrRepeatMs = 5000;
constexpr uint64_t kStallRecycleMs = 8000;
constexpr uint64_t kStallRecycleWithAudioMs = 25000;
constexpr uint64_t kAudioActiveWindowMs = 3000;

uint64_t steadyNowMs()
{
	return static_cast<uint64_t>(
		std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
			.count());
}

std::string toLowerCopy(std::string s)
{
	std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return s;
}

int pickTargetAppId(const std::vector<NvApp> &apps, int requestedId)
{
	if (requestedId > 0) {
		for (const auto &a : apps) {
			if (a.id == requestedId) {
				return a.id;
			}
		}
	}
	// Default: prefer "Desktop" (standard Sunshine/Apollo virtual or physical desktop app)
	for (const auto &a : apps) {
		if (toLowerCopy(a.name) == "desktop") {
			return a.id;
		}
	}
	if (!apps.empty()) {
		return apps.front().id;
	}
	return requestedId;
}

} // namespace

SessionSupervisor::SessionSupervisor(Callbacks callbacks) : callbacks_(std::move(callbacks)) {}

SessionSupervisor::~SessionSupervisor()
{
	stop();
}

void SessionSupervisor::start()
{
	if (running_.exchange(true)) {
		return;
	}
	cancelOp_.store(false);

	// Wake up immediately when our target host appears on mDNS (e.g. PC finished booting or changed DHCP IP)
	discoveryListenerId_ = HostDiscovery::instance().addListener([this](const DiscoveredHost &dh) {
		std::lock_guard<std::mutex> lock(mutex_);
		if (!settings_.hostUuid.empty() && dh.uuid == settings_.hostUuid) {
			cv_.notify_all();
		}
	});

	// Reconnect immediately if the user changes/pins this host's Stream IP in Tools -> Moonlight Settings
	hostConfigListenerId_ = PluginConfig::instance().addHostChangedListener([this](const std::string &uuid) {
		std::lock_guard<std::mutex> lock(mutex_);
		if (!settings_.hostUuid.empty() && uuid == settings_.hostUuid) {
			reconnectRequested_ = true;
			cancelOp_.store(true);
			session_.interrupt();
			cv_.notify_all();
		}
	});

	thread_ = std::thread(&SessionSupervisor::runLoop, this);
}

void SessionSupervisor::stop()
{
	if (!running_.exchange(false)) {
		return;
	}
	if (discoveryListenerId_ != 0) {
		HostDiscovery::instance().removeListener(discoveryListenerId_);
		discoveryListenerId_ = 0;
	}
	if (hostConfigListenerId_ != 0) {
		PluginConfig::instance().removeHostChangedListener(hostConfigListenerId_);
		hostConfigListenerId_ = 0;
	}

	cancelOp_.store(true);
	session_.interrupt();
	{
		std::lock_guard<std::mutex> lock(mutex_);
		cv_.notify_all();
	}
	if (thread_.joinable()) {
		thread_.join();
	}
}

void SessionSupervisor::updateSettings(const StreamSettings &settings)
{
	session_.setObsFrameIntervalNs(settings.bltThrottleIntervalNs());
	std::lock_guard<std::mutex> lock(mutex_);
	bool streamChanged = !settings_.streamConfigEquals(settings);
	settings_ = settings;
	if (streamChanged) {
		configChanged_ = true;
		cancelOp_.store(true);
		session_.interrupt();
	}
	cv_.notify_all();
}

void SessionSupervisor::setSourceVisible(bool visible)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (sourceVisible_ == visible) {
		return;
	}
	sourceVisible_ = visible;
	if (!shouldBeConnectedLocked()) {
		cancelOp_.store(true);
		session_.interrupt();
	}
	cv_.notify_all();
}

void SessionSupervisor::requestReconnect()
{
	std::lock_guard<std::mutex> lock(mutex_);
	reconnectRequested_ = true;
	cancelOp_.store(true);
	session_.interrupt();
	cv_.notify_all();
}

void SessionSupervisor::setReservedSlotMask(uint32_t reservedMask)
{
	session_.setReservedSlotMask(reservedMask);
}

void SessionSupervisor::setZeroCopyEnabled(bool enabled)
{
	session_.setZeroCopyEnabled(enabled);
}

StatusSnapshot SessionSupervisor::status() const
{
	std::lock_guard<std::mutex> lock(statusMutex_);
	StatusSnapshot snap = status_;
	if (snap.state == ConnectionState::Streaming) {
		snap.videoStats = session_.videoStats();
		snap.connectionPoor = connectionPoor_.load(std::memory_order_relaxed);
		const auto &vs = snap.videoStats;
		char detail[384] = {};
		const char *decodeLabel = "CPU";
		if (vs.hwDeviceName.find("Zero-Copy") != std::string::npos) {
			decodeLabel = "GPU Direct";
		} else if (!vs.hwDeviceName.empty() && vs.hwDeviceName != "Software") {
			decodeLabel = "GPU";
		}
		int targetFps = activeFps_.load(std::memory_order_relaxed);
		double frameBudgetMs = 1000.0 / std::max(1.0, static_cast<double>(targetFps));
		bool hostEncodeSlow = (vs.avgHostEncodeMs > frameBudgetMs);
		double oneWayNetMs = (vs.rttMs / 2.0) + vs.avgNetReassemblyMs;
		if (vs.fps == 0.0) {
			std::snprintf(detail, sizeof(detail), "Connected: %ux%u (%s, %s) | Measuring FPS...", vs.width,
				      vs.height, vs.codecName.c_str(), decodeLabel);
		} else if (vs.avgHostEncodeMs > 0.0) {
			double totalMs = vs.avgHostEncodeMs + oneWayNetMs + vs.avgDecodeMs;
			std::snprintf(detail, sizeof(detail),
				      "Connected: %ux%u @ %.0f FPS (%s, %s) | %.1f ms delay (Encode: %.1f ms, Network: %.1f ms, Decode: %.1f ms, Ping: %u ms)%s%s",
				      vs.width, vs.height, vs.fps, vs.codecName.c_str(), decodeLabel, totalMs,
				      vs.avgHostEncodeMs, oneWayNetMs, vs.avgDecodeMs, vs.rttMs,
				      snap.connectionPoor ? " [Slow Network]" : "",
				      hostEncodeSlow ? " [Host Encode Slow]" : "");
		} else {
			std::snprintf(detail, sizeof(detail),
				      "Connected: %ux%u @ %.0f FPS (%s, %s) | Network: %.1f ms, Decode: %.1f ms, Ping: %u ms%s",
				      vs.width, vs.height, vs.fps, vs.codecName.c_str(), decodeLabel, oneWayNetMs,
				      vs.avgDecodeMs, vs.rttMs, snap.connectionPoor ? " [Slow Network]" : "");
		}
		snap.message = detail;
	}
	return snap;
}

void SessionSupervisor::setStatus(ConnectionState state, const std::string &message, bool poor)
{
	StatusSnapshot snap;
	{
		std::lock_guard<std::mutex> lock(statusMutex_);
		status_.state = state;
		status_.message = message;
		status_.connectionPoor = poor;
		snap = status_;
	}
	if (callbacks_.onStatusChanged) {
		callbacks_.onStatusChanged(snap);
	}
}

void SessionSupervisor::log(const std::string &msg)
{
	if (callbacks_.onLog) {
		callbacks_.onLog(msg);
	}
}

bool SessionSupervisor::shouldBeConnectedLocked() const
{
	if (settings_.hostUuid.empty()) {
		return false;
	}
	if (!sourceVisible_ && settings_.hiddenBehavior != HiddenBehavior::KeepActive) {
		return false;
	}
	return true;
}

void SessionSupervisor::disconnectActiveSession(bool sendCancelIfConfigured)
{
	if (streamingDiscoveryNotified_) {
		HostDiscovery::instance().setStreamingActive(false);
		streamingDiscoveryNotified_ = false;
	}
	bool wasStreaming = session_.isRunning();
	// Invalidate shared GPU texture handles before destroying the decoder's D3D11 textures
	if (wasStreaming) {
		StreamSettings snap;
		bool visible = true;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			snap = settings_;
			visible = sourceVisible_;
		}
		bool keepLastHidden = (!visible && snap.hiddenBehavior == HiddenBehavior::DisconnectKeepLast);
		if (!keepLastHidden) {
			if (callbacks_.onClearVideoFrame) {
				callbacks_.onClearVideoFrame();
			}
		} else if (callbacks_.onFlushVideoQueue) {
			// Preserve the last latched frame while dropping unlatched FIFO slots & stale pacing state
			callbacks_.onFlushVideoQueue();
		}
	}
	session_.stop();

	if (wasStreaming && sendCancelIfConfigured && !activeAddress_.empty() && !activeServerCertPem_.empty()) {
		StreamSettings snap;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			snap = settings_;
		}
		if (snap.disconnectPolicy == DisconnectPolicy::QuitHostSession) {
			log("Ending host session via /cancel per disconnect policy");
			NvHttp http(activeAddress_, activeHttpPort_, activeHttpsPort_, activeServerCertPem_,
				    activeUseTrueUid_);
			http.quitApp(nullptr);
		}
	}
}

void SessionSupervisor::waitInterruptibleMs(int ms)
{
	std::unique_lock<std::mutex> lock(mutex_);
	cv_.wait_for(lock, std::chrono::milliseconds(ms), [this]() {
		return !running_.load(std::memory_order_relaxed) || reconnectRequested_ || configChanged_ ||
		       !shouldBeConnectedLocked();
	});
}

void SessionSupervisor::runLoop()
{
	// A malformed network reply (or any unexpected exception) must never escape this worker thread and terminate
	// OBS via std::terminate. Recover by tearing down the session and restarting the supervisor loop.
	while (running_.load(std::memory_order_relaxed)) {
		try {
			runLoopBody();
			return;
		} catch (const std::exception &e) {
			log(std::string("Session supervisor recovered from unexpected error: ") + e.what());
		} catch (...) {
			log("Session supervisor recovered from unexpected error");
		}
		try {
			disconnectActiveSession(true);
			setStatus(ConnectionState::ReconnectWait, "Unexpected connection error. Retrying in 3s...");
		} catch (...) {
		}
		waitInterruptibleMs(3000);
	}
	try {
		disconnectActiveSession(true);
		setStatus(ConnectionState::Disconnected, "Disconnected");
	} catch (...) {
	}
}

void SessionSupervisor::runLoopBody()
{
	int backoffMs = kInitialBackoffMs;

	while (running_.load(std::memory_order_relaxed)) {
		StreamSettings cfg;
		bool needConnect = false;
		bool clearFrameOnDisconnect = false;

		{
			std::unique_lock<std::mutex> lock(mutex_);
			configChanged_ = false;
			reconnectRequested_ = false;
			cancelOp_.store(false);

			needConnect = shouldBeConnectedLocked();
			cfg = settings_;
			clearFrameOnDisconnect =
				(!sourceVisible_ && settings_.hiddenBehavior == HiddenBehavior::DisconnectBlank);

			if (!needConnect) {
				lock.unlock();
				disconnectActiveSession(true);
				if (clearFrameOnDisconnect && callbacks_.onClearVideoFrame) {
					callbacks_.onClearVideoFrame();
				}
				setStatus(ConnectionState::Disconnected,
					  cfg.hostUuid.empty() ? "No host PC selected. Pair a PC in Tools -> Moonlight Settings."
							       : "Paused (source hidden)");
				lock.lock();
				cv_.wait(lock, [this]() {
					return !running_.load(std::memory_order_relaxed) || shouldBeConnectedLocked() ||
					       reconnectRequested_ || configChanged_;
				});
				backoffMs = kInitialBackoffMs;
				continue;
			}
		}

		// Ensure client identity exists
		std::string idErr;
		if (!IdentityManager::instance().ensureInitialized(&idErr)) {
			setStatus(ConnectionState::AuthError, "Client identity error: " + idErr);
			waitInterruptibleMs(5000);
			continue;
		}

		// Lookup paired host record
		auto hostOpt = PluginConfig::instance().findHostByUuid(cfg.hostUuid);
		if (!hostOpt || !hostOpt->isPaired()) {
			setStatus(ConnectionState::AuthError,
				  "Host PC is not paired. Open Tools -> Moonlight Settings to pair.");
			waitInterruptibleMs(3000);
			continue;
		}
		PairedHost host = *hostOpt;

		// Build ordered candidate addresses to try (manual override -> cached IP -> live mDNS UUID match)
		setStatus(ConnectionState::Discovering, "Finding " + host.name + "...");
		struct CandidateAddr {
			std::string ip;
			uint16_t httpPort = 47989;
		};
		std::vector<CandidateAddr> candidates;
		auto addCandidate = [&](const std::string &ip, uint16_t port) {
			if (ip.empty())
				return;
			uint16_t p = port ? port : 47989;
			for (const auto &c : candidates) {
				if (c.ip == ip && c.httpPort == p)
					return;
			}
			candidates.push_back({ip, p});
		};

		addCandidate(host.manualAddress, host.httpPort);
		if (host.manualAddress.empty() || !host.lockManualAddress) {
			addCandidate(host.address, host.httpPort);
			if (auto discovered = HostDiscovery::instance().findByUuid(host.uuid)) {
				addCandidate(discovered->address, discovered->httpPort);
				for (const auto &extraIp : discovered->addresses) {
					addCandidate(extraIp, discovered->httpPort);
				}
			}
		}

		// Probe candidates to verify reachability, UUID match, HttpsPort, and PairStatus
		setStatus(ConnectionState::Probing, "Connecting to " + host.name + "...");
		ServerInfo liveInfo;
		CandidateAddr chosen;
		bool reached = false;
		bool sawUnverified = false;
		std::string probeError;

		for (const auto &cand : candidates) {
			if (!running_.load(std::memory_order_relaxed) || cancelOp_.load(std::memory_order_relaxed)) {
				break;
			}
			NvHttp probeHttp(cand.ip, cand.httpPort, host.httpsPort, host.serverCertPem,
					 !host.isNvidiaServerSoftware);
			ServerInfo info;
			NvHttpResult res = probeHttp.getServerInfo(info, true, &cancelOp_);
			if (res.ok()) {
				// Guard against DHCP IP reassignment to a *different* PC!
				if (!info.uuid.empty() && info.uuid != host.uuid) {
					log("IP " + cand.ip + " responded with different host UUID; waiting for mDNS update");
					continue;
				}
				// Only trust a candidate that proved itself over pinned mutual TLS. A candidate that failed
				// pinning (unauthenticated HTTP fallback reports paired=false) may be a stale IP or an impostor,
				// so keep trying the remaining addresses before declaring the pairing reset.
				if (!info.paired || !info.verifiedTls) {
					sawUnverified = true;
					log("Host at " + cand.ip + " did not pass pinned certificate verification; trying next address");
					continue;
				}
				liveInfo = info;
				chosen = cand;
				reached = true;
				break;
			}
			probeError = res.errorMessage;
		}

		if (!running_.load(std::memory_order_relaxed)) {
			break;
		}
		if (cancelOp_.load(std::memory_order_relaxed)) {
			continue;
		}

		if (!reached && sawUnverified) {
			HostDiscovery::instance().triggerImmediateScan();
			setStatus(ConnectionState::AuthError,
				  "Pairing was reset on " + host.name + ". Re-pair in Tools -> Moonlight Settings.");
			waitInterruptibleMs(5000);
			continue;
		}

		if (!reached) {
			HostDiscovery::instance().triggerImmediateScan();
			setStatus(ConnectionState::ReconnectWait,
				  host.name + " is offline (" +
					  (probeError.empty() ? "unreachable" : probeError) + "). Retrying in " +
					  std::to_string(backoffMs / 1000) + "s...");
			waitInterruptibleMs(backoffMs);
			backoffMs = std::min(backoffMs * 2, kMaxBackoffMs);
			continue;
		}

		// Persist any updated IP/port/MAC/codec capabilities discovered from live /serverinfo
		PluginConfig::instance().updateHostNetworkInfo(
			host.uuid, chosen.ip, chosen.httpPort, liveInfo.httpsPort, liveInfo.hostname,
			liveInfo.macAddress, liveInfo.appVersion, liveInfo.gfeVersion, liveInfo.isNvidiaServerSoftware,
			liveInfo.serverCodecModeSupport);

		NvHttp http(chosen.ip, chosen.httpPort, liveInfo.httpsPort, host.serverCertPem,
			    !liveInfo.isNvidiaServerSoftware);

		// Resolve target App ID (auto-selecting "Desktop" if none picked yet)
		int targetAppId = cfg.appId;
		if (targetAppId <= 0) {
			std::vector<NvApp> apps;
			NvHttpResult appRes = http.getAppList(apps, &cancelOp_);
			if (appRes.ok() && !apps.empty()) {
				targetAppId = pickTargetAppId(apps, 0);
			}
		}
		if (targetAppId <= 0) {
			setStatus(ConnectionState::ReconnectWait,
				  "No applications found on " + host.name + " (check Sunshine Apps or Apollo permissions)");
			waitInterruptibleMs(backoffMs);
			backoffMs = std::min(backoffMs * 2, kMaxBackoffMs);
			continue;
		}

		// Smart /launch vs /resume decision (never kill an active game unless explicitly requested)
		std::string verb = "launch";
		int effectiveAppId = targetAppId;
		if (liveInfo.currentGameId != 0) {
			if (liveInfo.currentGameId == targetAppId) {
				verb = "resume";
				effectiveAppId = targetAppId;
			} else if (cfg.resumePolicy == ResumePolicy::ResumeExisting) {
				verb = "resume";
				effectiveAppId = liveInfo.currentGameId;
				log("Host already running app #" + std::to_string(liveInfo.currentGameId) +
				    "; resuming active session cleanly");
			} else {
				log("Quitting existing host app #" + std::to_string(liveInfo.currentGameId) +
				    " before launching #" + std::to_string(targetAppId));
				http.quitApp(&cancelOp_);
				verb = "launch";
				effectiveAppId = targetAppId;
			}
		}

		STREAM_CONFIGURATION streamCfg = MoonlightSession::buildStreamConfig(cfg, liveInfo);

		setStatus(ConnectionState::Launching,
			  (verb == "resume" ? "Resuming stream on " : "Starting stream on ") + host.name + "...");
		std::string rtspSessionUrl;
		NvHttpResult launchRes = http.startApp(verb, liveInfo.isNvidiaServerSoftware, effectiveAppId, streamCfg,
						       false /* sops=0: don't alter gaming PC graphics settings */,
						       cfg.localAudioPlayMode, rtspSessionUrl, &cancelOp_);
		if (!launchRes.ok()) {
			if (cancelOp_.load(std::memory_order_relaxed)) {
				continue;
			}
			// Detect Apollo missing Launch permission cleanly
			std::string lowerErr = toLowerCopy(launchRes.errorMessage);
			if (launchRes.statusCode == 403 || lowerErr.find("permission") != std::string::npos ||
			    lowerErr.find("denied") != std::string::npos) {
				setStatus(ConnectionState::AuthError,
					  "Host denied launch permission (" + launchRes.errorMessage +
						  "). Check Apollo client permissions.");
				waitInterruptibleMs(5000);
				continue;
			}

			setStatus(ConnectionState::ReconnectWait,
				  "Failed to " + verb + " stream: " + launchRes.errorMessage + ". Retrying in " +
					  std::to_string(backoffMs / 1000) + "s...");
			waitInterruptibleMs(backoffMs);
			backoffMs = std::min(backoffMs * 2, kMaxBackoffMs);
			continue;
		}

		// Start RTSP/RTP streaming session via moonlight-common-c
		setStatus(ConnectionState::Connecting, "Connecting to " + host.name + "...");
		sessionTerminated_.store(false);
		connectionPoor_.store(false);
		terminatedReason_.clear();

		SessionCallbacks sessCbs;
		sessCbs.onVideoFrame = callbacks_.onVideoFrame;
		sessCbs.onGpuVideoFrame = callbacks_.onGpuVideoFrame;
		sessCbs.onAudioFrame = callbacks_.onAudioFrame;
		sessCbs.onLog = callbacks_.onLog;
		sessCbs.onConnectionQuality = [this](bool poor) {
			connectionPoor_.store(poor, std::memory_order_relaxed);
		};
		sessCbs.onTerminated = [this](int /*code*/, const std::string &reason) {
			{
				std::lock_guard<std::mutex> lock(mutex_);
				terminatedReason_ = reason;
			}
			sessionTerminated_.store(true, std::memory_order_release);
			cv_.notify_all();
		};

		activeAddress_ = chosen.ip;
		activeHttpPort_ = chosen.httpPort;
		activeHttpsPort_ = liveInfo.httpsPort;
		activeServerCertPem_ = host.serverCertPem;
		activeUseTrueUid_ = !liveInfo.isNvidiaServerSoftware;

		std::string startErr;
		bool busy = false;
		if (!session_.start(liveInfo, chosen.ip, rtspSessionUrl, streamCfg, cfg, std::move(sessCbs), startErr,
				    busy)) {
			if (cancelOp_.load(std::memory_order_relaxed)) {
				continue;
			}
			if (busy) {
				setStatus(ConnectionState::BusyError, startErr);
				waitInterruptibleMs(3000);
			} else {
				setStatus(ConnectionState::ReconnectWait,
					  startErr + ". Retrying in " + std::to_string(backoffMs / 1000) + "s...");
				waitInterruptibleMs(backoffMs);
				backoffMs = std::min(backoffMs * 2, kMaxBackoffMs);
			}
			continue;
		}

		// Streaming established! Reset backoff and run live stall watchdog until terminated or settings changed.
		backoffMs = kInitialBackoffMs;
		activeFps_.store(streamCfg.fps > 0 ? streamCfg.fps : 60, std::memory_order_relaxed);
		if (!streamingDiscoveryNotified_) {
			HostDiscovery::instance().setStreamingActive(true);
			streamingDiscoveryNotified_ = true;
		}
		setStatus(ConnectionState::Streaming, "Connected to " + host.name);
		log("Streaming started from " + host.name + " (" + chosen.ip + ")");

		uint64_t lastStallIdrMs = 0;
		bool refreshedInitialStats = false;
		uint64_t streamStartMs = steadyNowMs();
		while (running_.load(std::memory_order_relaxed) && !sessionTerminated_.load(std::memory_order_acquire)) {
			{
				std::unique_lock<std::mutex> lock(mutex_);
				cv_.wait_for(lock, std::chrono::milliseconds(500), [this]() {
					return !running_.load(std::memory_order_relaxed) ||
					       sessionTerminated_.load(std::memory_order_acquire) || configChanged_ ||
					       reconnectRequested_ || !shouldBeConnectedLocked();
				});
				if (!running_.load(std::memory_order_relaxed) || configChanged_ || reconnectRequested_ ||
				    !shouldBeConnectedLocked()) {
					break;
				}
			}

			// Trigger one extra UI properties refresh ~1.5s after streaming starts so live FPS/ms stats populate
			if (!refreshedInitialStats && (steadyNowMs() - streamStartMs) >= 1500) {
				refreshedInitialStats = true;
				if (callbacks_.onStatusChanged) {
					callbacks_.onStatusChanged(status());
				}
			}

			// Video stall watchdog (recovers cleanly from UAC prompts / monitor sleep / dropped IDR).
			// While real non-PLC audio packets are still arriving, extend the recycle threshold to 25s
			// with periodic IDR nudges every 5s so static screens / UAC / loading freezes do not cause
			// unnecessary reconnects, while dead links or audio-disabled hangs still recycle at 8s.
			uint64_t lastMs = session_.lastVideoFrameTimeMs();
			uint64_t nowMs = steadyNowMs();
			if (lastMs > 0 && nowMs > lastMs) {
				uint64_t silentMs = nowMs - lastMs;
				uint64_t lastAudMs = session_.lastAudioFrameTimeMs();
				bool audioFlowing = (cfg.audioMode != AudioMode::Disabled) && lastAudMs > 0 &&
						    nowMs >= lastAudMs && (nowMs - lastAudMs) < kAudioActiveWindowMs;
				uint64_t recycleThresholdMs = audioFlowing ? kStallRecycleWithAudioMs : kStallRecycleMs;
				if (silentMs >= recycleThresholdMs) {
					log("Video stalled for " + std::to_string(silentMs) +
					    "ms; recycling connection");
					{
						std::lock_guard<std::mutex> lock(mutex_);
						terminatedReason_ = "Video stream stalled (reconnecting)";
					}
					sessionTerminated_.store(true, std::memory_order_release);
					break;
				} else if (silentMs >= kStallIdrMs &&
					   (lastStallIdrMs == 0 || (nowMs - lastStallIdrMs) >= kStallIdrRepeatMs)) {
					log("No video frame for " + std::to_string(silentMs) +
					    "ms; requesting IDR keyframe");
					session_.requestIdrFrame();
					lastStallIdrMs = nowMs;
				} else if (silentMs < kStallIdrMs) {
					lastStallIdrMs = 0;
				}
			}
		}

		bool intentionalDisconnect = false;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			intentionalDisconnect = !running_.load(std::memory_order_relaxed) || !shouldBeConnectedLocked();
		}

		disconnectActiveSession(intentionalDisconnect);

		if (!running_.load(std::memory_order_relaxed)) {
			break;
		}

		if (sessionTerminated_.load(std::memory_order_acquire)) {
			std::string reason;
			{
				std::lock_guard<std::mutex> lock(mutex_);
				reason = terminatedReason_;
			}
			setStatus(ConnectionState::ReconnectWait,
				  (reason.empty() ? "Disconnected" : reason) + ". Reconnecting in " +
					  std::to_string(backoffMs / 1000) + "s...");
			waitInterruptibleMs(backoffMs);
			backoffMs = std::min(backoffMs * 2, kMaxBackoffMs);
		}
	}

	disconnectActiveSession(true);
	setStatus(ConnectionState::Disconnected, "Disconnected");
}

} // namespace moonlight_obs
