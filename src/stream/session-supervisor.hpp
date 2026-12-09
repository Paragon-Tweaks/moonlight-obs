/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 moonlight-obs contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#pragma once

#include "moonlight-session.hpp"
#include "stream-interface.hpp"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace moonlight_obs {

// Non-blocking background supervisor implementing the resilient auto-reconnect
// state machine, mDNS UUID DHCP-recovery, smart /launch vs /resume, and stall watchdog.
class SessionSupervisor {
public:
	struct Callbacks {
		VideoFrameCallback onVideoFrame;
		GpuVideoFrameCallback onGpuVideoFrame;
		AudioFrameCallback onAudioFrame;
		std::function<void()> onClearVideoFrame;
		std::function<void()> onFlushVideoQueue;
		std::function<void(const StatusSnapshot &)> onStatusChanged;
		std::function<void(const std::string &)> onLog;
	};

	explicit SessionSupervisor(Callbacks callbacks);
	~SessionSupervisor();

	void start();
	void stop();

	void updateSettings(const StreamSettings &settings);
	void setSourceVisible(bool visible);
	void requestReconnect();
	void setReservedSlotMask(uint32_t reservedMask);
	void setZeroCopyEnabled(bool enabled);

	StatusSnapshot status() const;

private:
	void runLoop();
	void runLoopBody();
	void setStatus(ConnectionState state, const std::string &message, bool poor = false);
	bool shouldBeConnectedLocked() const;
	void disconnectActiveSession(bool sendCancelIfConfigured);
	void waitInterruptibleMs(int ms);
	void log(const std::string &msg);

	Callbacks callbacks_;
	MoonlightSession session_;

	mutable std::mutex mutex_;
	std::condition_variable cv_;
	std::thread thread_;

	std::atomic<bool> running_{false};
	std::atomic<bool> cancelOp_{false};
	std::atomic<bool> sessionTerminated_{false};
	std::atomic<bool> connectionPoor_{false};
	std::atomic<int> activeFps_{60};
	bool streamingDiscoveryNotified_ = false;

	StreamSettings settings_;
	bool sourceVisible_ = true;
	bool reconnectRequested_ = false;
	bool configChanged_ = false;
	std::string terminatedReason_;

	// Cached active connection endpoint for optional /cancel on teardown
	std::string activeAddress_;
	uint16_t activeHttpPort_ = 47989;
	uint16_t activeHttpsPort_ = 47984;
	std::string activeServerCertPem_;
	bool activeUseTrueUid_ = true;

	mutable std::mutex statusMutex_;
	StatusSnapshot status_;

	uint64_t discoveryListenerId_ = 0;
	uint64_t hostConfigListenerId_ = 0;
};

} // namespace moonlight_obs
