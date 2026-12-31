/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 moonlight-obs contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "moonlight-session.hpp"
#include "config/identity-manager.hpp"
#include "d3d11-zerocopy.hpp"

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace moonlight_obs {

namespace {

uint64_t steadyNowSec()
{
	return static_cast<uint64_t>(
		std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch())
			.count());
}

uint64_t steadyNowMs()
{
	return static_cast<uint64_t>(
		std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
			.count());
}

} // namespace

std::mutex MoonlightSession::s_globalMutex;
MoonlightSession *MoonlightSession::s_activeInstance = nullptr;

MoonlightSession::MoonlightSession() = default;

MoonlightSession::~MoonlightSession()
{
	stop();
}

STREAM_CONFIGURATION MoonlightSession::buildStreamConfig(const StreamSettings &settings, const ServerInfo &serverInfo)
{
	STREAM_CONFIGURATION cfg;
	LiInitializeStreamConfiguration(&cfg);

	cfg.width = settings.width > 0 ? settings.width : 1920;
	cfg.height = settings.height > 0 ? settings.height : 1080;
	cfg.fps = settings.fps > 0 ? settings.fps : 60;
	cfg.bitrate = settings.bitrateKbps > 0 ? settings.bitrateKbps : 100000;
	cfg.clientRefreshRateX100 = settings.fpsX100 > 0 ? settings.fpsX100 : (cfg.fps * 100);

	// Local gigabit/2.5GbE dual-PC LAN optimization
	cfg.packetSize = 1392;
	cfg.streamingRemotely = STREAM_CFG_LOCAL;

	// Encrypt audio/control (skipping heavy video encryption on private LAN minimizes CPU/latency)
	cfg.encryptionFlags = ENCFLG_AUDIO;

	// Random 16-byte AES key & IV for /launch + RTSP control
	auto keyBytes = IdentityManager::randomBytes(16);
	auto ivBytes = IdentityManager::randomBytes(16);
	if (keyBytes.size() != 16 || ivBytes.size() != 16) {
		// Fail closed: never stream with an all-zero/predictable remote input AES key or IV.
		throw std::runtime_error("Secure random number generator unavailable");
	}
	std::memcpy(cfg.remoteInputAesKey, keyBytes.data(), 16);
	std::memcpy(cfg.remoteInputAesIv, ivBytes.data(), 16);

	switch (settings.audioMode) {
	case AudioMode::Surround51:
		cfg.audioConfiguration = AUDIO_CONFIGURATION_51_SURROUND;
		break;
	case AudioMode::Surround71:
		cfg.audioConfiguration = AUDIO_CONFIGURATION_71_SURROUND;
		break;
	case AudioMode::Stereo:
	case AudioMode::Disabled:
	default:
		cfg.audioConfiguration = AUDIO_CONFIGURATION_STEREO;
		break;
	}

	// Negotiate video format strictly against what the host advertises in ServerCodecModeSupport
	int scm = serverInfo.serverCodecModeSupport ? serverInfo.serverCodecModeSupport : SCM_H264;
	int formats = 0;

	auto addIfSupported = [&](int vf, int scmBit) {
		if (scm & scmBit) {
			formats |= vf;
		}
	};

	bool want10Bit = settings.enableHdr;
	bool want444 = settings.enableYuv444;

	bool allowHevc = true;
	bool allowHevc10 = true;
	bool allowAv1 = true;
	bool allowAv110 = true;
#ifdef _WIN32
	if (settings.preferHardwareDecode) {
		auto gpuCaps = D3D11ZeroCopy::probeGpuDecodeCaps(settings.preferredAdapterIndex);
		if (gpuCaps.probed) {
			allowHevc = gpuCaps.hasHevcHw;
			allowHevc10 = gpuCaps.hasHevc10Hw;
			allowAv1 = gpuCaps.hasAv1Hw;
			allowAv110 = gpuCaps.hasAv110Hw;
		}
	}
#endif

	auto addHevc = [&]() {
		if (!allowHevc && !allowHevc10) {
			return;
		}
		if (want444 && want10Bit && allowHevc10)
			addIfSupported(VIDEO_FORMAT_H265_REXT10_444, SCM_HEVC_REXT10_444);
		if (want444 && allowHevc)
			addIfSupported(VIDEO_FORMAT_H265_REXT8_444, SCM_HEVC_REXT8_444);
		if (want10Bit && allowHevc10)
			addIfSupported(VIDEO_FORMAT_H265_MAIN10, SCM_HEVC_MAIN10);
		if (allowHevc)
			addIfSupported(VIDEO_FORMAT_H265, SCM_HEVC);
	};

	auto addAv1 = [&]() {
		if (!allowAv1 && !allowAv110) {
			return;
		}
		if (want444 && want10Bit && allowAv110)
			addIfSupported(VIDEO_FORMAT_AV1_HIGH10_444, SCM_AV1_HIGH10_444);
		if (want444 && allowAv1)
			addIfSupported(VIDEO_FORMAT_AV1_HIGH8_444, SCM_AV1_HIGH8_444);
		if (want10Bit && allowAv110)
			addIfSupported(VIDEO_FORMAT_AV1_MAIN10, SCM_AV1_MAIN10);
		if (allowAv1)
			addIfSupported(VIDEO_FORMAT_AV1_MAIN8, SCM_AV1_MAIN8);
	};

	auto addH264 = [&]() {
		if (want444)
			addIfSupported(VIDEO_FORMAT_H264_HIGH8_444, SCM_H264_HIGH8_444);
		formats |= VIDEO_FORMAT_H264;
	};

	switch (settings.codec) {
	case CodecPreference::Av1: {
		if (allowAv1 || allowAv110)
			addAv1();
		if (formats == 0)
			addHevc();
		if (formats == 0)
			addH264();
		break;
	}
	case CodecPreference::Hevc:
		addHevc();
		if (formats == 0)
			addH264();
		break;
	case CodecPreference::H264:
		addH264();
		break;
	case CodecPreference::Auto:
	default:
		// Prefer HEVC on dual-PC NVENC when GPU hardware HEVC decode is supported, fallback H.264
		addHevc();
		addH264();
		break;
	}

	cfg.supportedVideoFormats = formats ? formats : VIDEO_FORMAT_H264;
	cfg.colorSpace = want10Bit ? COLORSPACE_REC_2020 : COLORSPACE_REC_709;
	cfg.colorRange = settings.fullColorRange ? COLOR_RANGE_FULL : COLOR_RANGE_LIMITED;

	return cfg;
}

std::string MoonlightSession::describeTerminationError(int errorCode)
{
	switch (errorCode) {
	case ML_ERROR_GRACEFUL_TERMINATION:
		return "Stream ended by host";
	case ML_ERROR_NO_VIDEO_TRAFFIC:
		return "No video traffic received (check UDP 47998 / Windows Firewall on host)";
	case ML_ERROR_NO_VIDEO_FRAME:
		return "No complete video frame received (network unstable or bitrate too high)";
	case ML_ERROR_UNEXPECTED_EARLY_TERMINATION:
		return "Host ended stream immediately (check Sunshine encoder / active monitor)";
	case ML_ERROR_PROTECTED_CONTENT:
		return "DRM protected content blocked capture on host";
	case ML_ERROR_FRAME_CONVERSION:
		return "Host frame conversion error (check HDR / resolution settings)";
	default:
		return "Connection terminated (error " + std::to_string(errorCode) + ")";
	}
}

bool MoonlightSession::start(const ServerInfo &serverInfo, const std::string &hostAddress,
			     const std::string &rtspSessionUrl, const STREAM_CONFIGURATION &streamConfig,
			     const StreamSettings &settings, SessionCallbacks callbacks, std::string &outError,
			     bool &outBusy)
{
	outBusy = false;
	stop();

	{
		std::lock_guard<std::mutex> lock(s_globalMutex);
		if (s_activeInstance != nullptr && s_activeInstance != this) {
			outBusy = true;
			outError = "Another Moonlight Source is already actively streaming (moonlight-common-c supports 1 active host per OBS instance)";
			return false;
		}
		s_activeInstance = this;
		ownsGlobalSlot_.store(true, std::memory_order_release);
	}

	stopping_.store(false, std::memory_order_relaxed);
	failedStage_.store(0, std::memory_order_relaxed);
	failedStageCode_.store(0, std::memory_order_relaxed);
	logWindowSec_.store(0, std::memory_order_relaxed);
	logWindowCount_.store(0, std::memory_order_relaxed);
	logSuppressedCount_.store(0, std::memory_order_relaxed);
	lastAudioFrameTimeMs_.store(0, std::memory_order_relaxed);

	callbacks_ = std::move(callbacks);
	if (settings.enableYuv444 && callbacks_.onLog) {
		callbacks_.onLog(
			"Sharp Text Mode (4:4:4) enabled: if GPU D3D11VA lacks 4:4:4 hardware decode, multi-threaded software decode will be used.");
	}
	videoDecoder_.setPreferHardware(settings.preferHardwareDecode);
	videoDecoder_.setZeroCopyEnabled(settings.preferHardwareDecode && static_cast<bool>(callbacks_.onGpuVideoFrame));
	videoDecoder_.setConvertCpuFallbackToBgra(true);
	videoDecoder_.setHdrActive(settings.enableHdr);
	videoDecoder_.setPreferredAdapterIndex(settings.preferredAdapterIndex);
	videoDecoder_.setObsFrameIntervalNs(settings.bltThrottleIntervalNs());
	videoDecoder_.setFrameCallback(callbacks_.onVideoFrame);
	videoDecoder_.setGpuFrameCallback(callbacks_.onGpuVideoFrame);

	audioDecoder_.setEnabled(settings.audioMode != AudioMode::Disabled);
	audioDecoder_.setAudioCallback(callbacks_.onAudioFrame);

	SERVER_INFORMATION hostInfo;
	LiInitializeServerInformation(&hostInfo);
	hostInfo.address = hostAddress.c_str();
	hostInfo.serverInfoAppVersion = serverInfo.appVersion.c_str();
	hostInfo.serverInfoGfeVersion = serverInfo.gfeVersion.empty() ? nullptr : serverInfo.gfeVersion.c_str();
	hostInfo.rtspSessionUrl = rtspSessionUrl.empty() ? nullptr : rtspSessionUrl.c_str();
	hostInfo.serverCodecModeSupport = serverInfo.serverCodecModeSupport;

	STREAM_CONFIGURATION cfgCopy = streamConfig;

	DECODER_RENDERER_CALLBACKS dr;
	LiInitializeVideoCallbacks(&dr);
	dr.setup = &MoonlightSession::cbDrSetup;
	dr.start = &MoonlightSession::cbDrStart;
	dr.stop = &MoonlightSession::cbDrStop;
	dr.cleanup = &MoonlightSession::cbDrCleanup;
	dr.submitDecodeUnit = &MoonlightSession::cbDrSubmitDecodeUnit;
	// Keep CAPABILITY_DIRECT_SUBMIT off for video so moonlight-common-c's dedicated network receive
	// thread never stalls while GPU frame decoding/transfer runs.
	// Enable Reference Frame Invalidation for HEVC & AV1 so single lost packets recover smoothly
	// without stalling OBS video for a full IDR keyframe!
	dr.capabilities = CAPABILITY_REFERENCE_FRAME_INVALIDATION_HEVC | CAPABILITY_REFERENCE_FRAME_INVALIDATION_AV1;

	AUDIO_RENDERER_CALLBACKS ar;
	LiInitializeAudioCallbacks(&ar);
	ar.init = &MoonlightSession::cbArInit;
	ar.start = &MoonlightSession::cbArStart;
	ar.stop = &MoonlightSession::cbArStop;
	ar.cleanup = &MoonlightSession::cbArCleanup;
	ar.decodeAndPlaySample = &MoonlightSession::cbArDecodeAndPlaySample;
	ar.capabilities = CAPABILITY_DIRECT_SUBMIT | CAPABILITY_SUPPORTS_ARBITRARY_AUDIO_DURATION;

	CONNECTION_LISTENER_CALLBACKS cl;
	LiInitializeConnectionCallbacks(&cl);
	cl.stageStarting = &MoonlightSession::cbClStageStarting;
	cl.stageComplete = &MoonlightSession::cbClStageComplete;
	cl.stageFailed = &MoonlightSession::cbClStageFailed;
	cl.connectionStarted = &MoonlightSession::cbClConnectionStarted;
	cl.connectionTerminated = &MoonlightSession::cbClConnectionTerminated;
	cl.logMessage = &MoonlightSession::cbClLogMessage;
	cl.connectionStatusUpdate = &MoonlightSession::cbClConnectionStatusUpdate;
	cl.setHdrMode = &MoonlightSession::cbClSetHdrMode;

	int err = LiStartConnection(&hostInfo, &cfgCopy, &cl, &dr, &ar, nullptr, 0, nullptr, 0);
	if (err != 0) {
		int st = failedStage_.load(std::memory_order_relaxed);
		int stCode = failedStageCode_.load(std::memory_order_relaxed);
		const char *stageName = st > 0 ? LiGetStageName(st) : "handshake";
		outError = std::string("RTSP/Stream ") + (stageName ? stageName : "stage") + " failed (code " +
			   std::to_string(stCode ? stCode : err) + ")";
		LiStopConnection();
		videoDecoder_.cleanup();
		audioDecoder_.cleanup();
		releaseGlobalSlot();
		return false;
	}

	running_.store(true, std::memory_order_release);
	return true;
}

void MoonlightSession::interrupt()
{
	stopping_.store(true, std::memory_order_relaxed);
	if (ownsGlobalSlot_.load(std::memory_order_acquire)) {
		LiInterruptConnection();
	}
}

void MoonlightSession::stop()
{
	stopping_.store(true, std::memory_order_relaxed);
	bool wasRunning = running_.exchange(false, std::memory_order_acq_rel);
	if (ownsGlobalSlot_.load(std::memory_order_acquire)) {
		if (wasRunning) {
			LiStopConnection();
		}
		videoDecoder_.cleanup();
		audioDecoder_.cleanup();
		releaseGlobalSlot();
	}
}

void MoonlightSession::releaseGlobalSlot()
{
	std::lock_guard<std::mutex> lock(s_globalMutex);
	if (s_activeInstance == this) {
		s_activeInstance = nullptr;
	}
	ownsGlobalSlot_.store(false, std::memory_order_release);
}

void MoonlightSession::requestIdrFrame()
{
	if (running_.load(std::memory_order_acquire)) {
		LiRequestIdrFrame();
	}
}

void MoonlightSession::setReservedSlotMask(uint32_t reservedMask)
{
	videoDecoder_.setReservedSlotMask(reservedMask);
}

void MoonlightSession::setZeroCopyEnabled(bool enabled)
{
	videoDecoder_.setZeroCopyEnabled(enabled);
}

void MoonlightSession::setObsFrameIntervalNs(uint64_t intervalNs)
{
	videoDecoder_.setObsFrameIntervalNs(intervalNs);
}

VideoDecoderStats MoonlightSession::videoStats() const
{
	VideoDecoderStats st = videoDecoder_.stats();
	if (running_.load(std::memory_order_acquire)) {
		uint32_t rtt = 0, rttVar = 0;
		if (LiGetEstimatedRttInfo(&rtt, &rttVar)) {
			st.rttMs = rtt;
			st.rttVarianceMs = rttVar;
		}
	}
	return st;
}

uint64_t MoonlightSession::lastVideoFrameTimeMs() const
{
	return videoDecoder_.lastFrameTimeMs();
}

uint64_t MoonlightSession::lastAudioFrameTimeMs() const
{
	return lastAudioFrameTimeMs_.load(std::memory_order_relaxed);
}

// --- Static moonlight-common-c callbacks ---

int MoonlightSession::cbDrSetup(int videoFormat, int width, int height, int redrawRate, void * /*context*/,
				int /*drFlags*/)
{
	MoonlightSession *self = s_activeInstance;
	if (!self) {
		return -1;
	}
	return self->videoDecoder_.init(videoFormat, width, height, redrawRate);
}

void MoonlightSession::cbDrStart() {}
void MoonlightSession::cbDrStop() {}

void MoonlightSession::cbDrCleanup()
{
	MoonlightSession *self = s_activeInstance;
	if (self) {
		self->videoDecoder_.cleanup();
	}
}

int MoonlightSession::cbDrSubmitDecodeUnit(PDECODE_UNIT decodeUnit)
{
	MoonlightSession *self = s_activeInstance;
	if (!self || self->stopping_.load(std::memory_order_relaxed)) {
		return DR_OK;
	}
	return self->videoDecoder_.submitDecodeUnit(decodeUnit);
}

int MoonlightSession::cbArInit(int audioConfiguration, const POPUS_MULTISTREAM_CONFIGURATION opusConfig,
			       void * /*context*/, int /*arFlags*/)
{
	MoonlightSession *self = s_activeInstance;
	if (!self) {
		return -1;
	}
	return self->audioDecoder_.init(audioConfiguration, opusConfig);
}

void MoonlightSession::cbArStart() {}
void MoonlightSession::cbArStop() {}

void MoonlightSession::cbArCleanup()
{
	MoonlightSession *self = s_activeInstance;
	if (self) {
		self->audioDecoder_.cleanup();
	}
}

void MoonlightSession::cbArDecodeAndPlaySample(char *sampleData, int sampleLength)
{
	MoonlightSession *self = s_activeInstance;
	if (!self || self->stopping_.load(std::memory_order_relaxed)) {
		return;
	}
	if (sampleData != nullptr && sampleLength > 0) {
		self->lastAudioFrameTimeMs_.store(steadyNowMs(), std::memory_order_relaxed);
	}
	self->audioDecoder_.decodeAndPlaySample(sampleData, sampleLength);
}

void MoonlightSession::cbClStageStarting(int /*stage*/) {}
void MoonlightSession::cbClStageComplete(int /*stage*/) {}

void MoonlightSession::cbClStageFailed(int stage, int errorCode)
{
	MoonlightSession *self = s_activeInstance;
	if (self) {
		self->failedStage_.store(stage, std::memory_order_relaxed);
		self->failedStageCode_.store(errorCode, std::memory_order_relaxed);
	}
}

void MoonlightSession::cbClConnectionStarted() {}

void MoonlightSession::cbClConnectionTerminated(int errorCode)
{
	MoonlightSession *self = s_activeInstance;
	if (!self || self->stopping_.load(std::memory_order_relaxed)) {
		return;
	}
	if (self->callbacks_.onTerminated) {
		self->callbacks_.onTerminated(errorCode, describeTerminationError(errorCode));
	}
}

void MoonlightSession::cbClLogMessage(const char *format, ...)
{
	MoonlightSession *self = s_activeInstance;
	if (!self || !self->callbacks_.onLog || !format) {
		return;
	}

	// Rate-limit Limelog output (~20 lines/sec) so noisy network logs never stall receive threads.
	constexpr uint32_t kMaxLogsPerSecond = 20;
	uint64_t nowSec = steadyNowSec();
	uint64_t prevSec = self->logWindowSec_.load(std::memory_order_relaxed);
	if (nowSec != prevSec) {
		if (self->logWindowSec_.compare_exchange_strong(prevSec, nowSec, std::memory_order_relaxed)) {
			uint32_t suppressed = self->logSuppressedCount_.exchange(0, std::memory_order_relaxed);
			self->logWindowCount_.store(0, std::memory_order_relaxed);
			if (suppressed > 0) {
				self->callbacks_.onLog("Limelog rate-limited: suppressed " +
						       std::to_string(suppressed) + " messages in previous second");
			}
		}
	}
	uint32_t count = self->logWindowCount_.fetch_add(1, std::memory_order_relaxed);
	if (count >= kMaxLogsPerSecond) {
		self->logSuppressedCount_.fetch_add(1, std::memory_order_relaxed);
		return;
	}

	char buf[1024] = {};
	va_list args;
	va_start(args, format);
	std::vsnprintf(buf, sizeof(buf) - 1, format, args);
	va_end(args);
	// Trim trailing newline for clean OBS logging
	size_t len = std::strlen(buf);
	while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) {
		buf[--len] = '\0';
	}
	if (len > 0) {
		self->callbacks_.onLog(std::string(buf, len));
	}
}

void MoonlightSession::cbClConnectionStatusUpdate(int connectionStatus)
{
	MoonlightSession *self = s_activeInstance;
	if (self && self->callbacks_.onConnectionQuality) {
		self->callbacks_.onConnectionQuality(connectionStatus == CONN_STATUS_POOR);
	}
}

void MoonlightSession::cbClSetHdrMode(bool hdrEnabled)
{
	MoonlightSession *self = s_activeInstance;
	if (self) {
		self->videoDecoder_.setHdrActive(hdrEnabled);
	}
}

} // namespace moonlight_obs
