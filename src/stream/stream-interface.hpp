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

#include "codec-types.hpp"

#include <cstdint>
#include <functional>
#include <string>

namespace moonlight_obs {

enum class CodecPreference {
	Auto = 0,
	Hevc = 1,
	Av1 = 2,
	H264 = 3,
};

enum class AudioMode {
	Stereo = 0,
	Surround51 = 1,
	Surround71 = 2,
	Disabled = 3,
};

enum class HiddenBehavior {
	KeepActive = 0,
	DisconnectBlank = 1,
	DisconnectKeepLast = 2,
};

enum class DisconnectPolicy {
	KeepHostAppRunning = 0,
	QuitHostSession = 1,
};

enum class ResumePolicy {
	ResumeExisting = 0,
	QuitAndLaunchSelected = 1,
};

struct StreamSettings {
	std::string hostUuid;
	int appId = 0; // 0 = auto-pick "Desktop" or first app in /applist
	std::string appName;

	int width = 1920;
	int height = 1080;
	int fps = 60;
	int fpsX100 = 0; // Exact fractional refresh rate x100 (e.g. 5994 for 59.94 fps); 0 = fps * 100
	uint64_t obsFrameIntervalNs = 0; // Target OBS video tick interval in nanoseconds (0 = unspecified)
	int bitrateKbps = 100000; // 100 Mbps default for crisp dual-PC LAN streaming

	CodecPreference codec = CodecPreference::Auto;
	bool enableHdr = false;
	bool enableYuv444 = false;
	bool fullColorRange = false;
	bool preferHardwareDecode = true;
	int preferredAdapterIndex = -1; // -1 = auto; set to OBS's active D3D11 DXGI adapter index for true zero-copy

	AudioMode audioMode = AudioMode::Stereo;
	bool localAudioPlayMode = true; // Keep game audio playing on gaming PC by default!

	bool lowestLatencyUnbuffered = false;
	HiddenBehavior hiddenBehavior = HiddenBehavior::KeepActive;
	DisconnectPolicy disconnectPolicy = DisconnectPolicy::KeepHostAppRunning;
	ResumePolicy resumePolicy = ResumePolicy::ResumeExisting;

	// Only latest-frame mode can discard closely spaced blits. Buffered playback
	// needs every frame in a burst, including when the input rate exceeds OBS FPS.
	uint64_t bltThrottleIntervalNs() const { return lowestLatencyUnbuffered ? obsFrameIntervalNs : 0; }

	bool streamConfigEquals(const StreamSettings &o) const
	{
		return hostUuid == o.hostUuid && appId == o.appId && width == o.width && height == o.height &&
		       fps == o.fps && fpsX100 == o.fpsX100 && bitrateKbps == o.bitrateKbps && codec == o.codec &&
		       enableHdr == o.enableHdr && enableYuv444 == o.enableYuv444 &&
		       fullColorRange == o.fullColorRange && preferHardwareDecode == o.preferHardwareDecode &&
		       audioMode == o.audioMode && localAudioPlayMode == o.localAudioPlayMode;
	}
};

enum class ConnectionState {
	Disconnected = 0,
	Discovering,
	Probing,
	Launching,
	Connecting,
	Streaming,
	ReconnectWait,
	AuthError,
	BusyError,
};

struct StatusSnapshot {
	ConnectionState state = ConnectionState::Disconnected;
	std::string message = "Disconnected";
	VideoDecoderStats videoStats;
	bool connectionPoor = false;
};

struct SessionCallbacks {
	VideoFrameCallback onVideoFrame;
	GpuVideoFrameCallback onGpuVideoFrame;
	AudioFrameCallback onAudioFrame;
	std::function<void(int errorCode, const std::string &reason)> onTerminated;
	std::function<void(bool poor)> onConnectionQuality;
	std::function<void(const std::string &logMsg)> onLog;
};

} // namespace moonlight_obs
