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

#include "codec-proxy.hpp"
#include "network/nv-http.hpp"
#include "stream-interface.hpp"

#include <Limelight.h>

#include <atomic>
#include <mutex>
#include <string>

namespace moonlight_obs {

// Wraps upstream moonlight-common-c (unmodified submodule) with a process-wide
// single-session guard and clean C++ video/audio decoder bridges.
class MoonlightSession {
public:
	MoonlightSession();
	~MoonlightSession();

	// Builds a STREAM_CONFIGURATION tailored to settings and server capabilities.
	static STREAM_CONFIGURATION buildStreamConfig(const StreamSettings &settings, const ServerInfo &serverInfo);

	// Attempts to acquire the global moonlight-common-c slot and start RTSP/RTP streaming.
	// Blocks while LiStartConnection() performs handshake; call interrupt() from another thread to cancel quickly.
	bool start(const ServerInfo &serverInfo, const std::string &hostAddress, const std::string &rtspSessionUrl,
		   const STREAM_CONFIGURATION &streamConfig, const StreamSettings &settings, SessionCallbacks callbacks,
		   std::string &outError, bool &outBusy);

	void interrupt();
	void stop();
	void requestIdrFrame();
	void setReservedSlotMask(uint32_t reservedMask);
	void setZeroCopyEnabled(bool enabled);
	void setObsFrameIntervalNs(uint64_t intervalNs);

	bool isRunning() const { return running_.load(std::memory_order_relaxed); }
	VideoDecoderStats videoStats() const;
	uint64_t lastVideoFrameTimeMs() const;
	uint64_t lastAudioFrameTimeMs() const;

	static std::string describeTerminationError(int errorCode);

private:
	// Static trampolines required by moonlight-common-c C callbacks
	static int cbDrSetup(int videoFormat, int width, int height, int redrawRate, void *context, int drFlags);
	static void cbDrStart();
	static void cbDrStop();
	static void cbDrCleanup();
	static int cbDrSubmitDecodeUnit(PDECODE_UNIT decodeUnit);

	static int cbArInit(int audioConfiguration, const POPUS_MULTISTREAM_CONFIGURATION opusConfig, void *context,
			    int arFlags);
	static void cbArStart();
	static void cbArStop();
	static void cbArCleanup();
	static void cbArDecodeAndPlaySample(char *sampleData, int sampleLength);

	static void cbClStageStarting(int stage);
	static void cbClStageComplete(int stage);
	static void cbClStageFailed(int stage, int errorCode);
	static void cbClConnectionStarted();
	static void cbClConnectionTerminated(int errorCode);
	static void cbClLogMessage(const char *format, ...);
	static void cbClConnectionStatusUpdate(int connectionStatus);
	static void cbClSetHdrMode(bool hdrEnabled);

	void releaseGlobalSlot();

	static std::mutex s_globalMutex;
	static MoonlightSession *s_activeInstance;

	std::atomic<bool> ownsGlobalSlot_{false};
	std::atomic<bool> running_{false};
	std::atomic<bool> stopping_{false};
	std::atomic<int> failedStage_{0};
	std::atomic<int> failedStageCode_{0};
	std::atomic<uint64_t> logWindowSec_{0};
	std::atomic<uint32_t> logWindowCount_{0};
	std::atomic<uint32_t> logSuppressedCount_{0};
	std::atomic<uint64_t> lastAudioFrameTimeMs_{0};

	VideoDecoderProxy videoDecoder_;
	AudioDecoderProxy audioDecoder_;
	SessionCallbacks callbacks_;
};

} // namespace moonlight_obs
