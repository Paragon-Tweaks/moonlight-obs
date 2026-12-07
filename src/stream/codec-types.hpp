/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 Tulantro LLC (Paragon Tweaks)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#pragma once

#include <Limelight.h>

#include <cstdint>
#include <functional>
#include <string>

namespace moonlight_obs {

struct GpuDecodeCaps {
	bool probed = false;
	bool hasH264Hw = false;
	bool hasHevcHw = false;
	bool hasHevc10Hw = false;
	bool hasAv1Hw = false;
	bool hasAv110Hw = false;
	std::string gpuName;
};

struct GpuSharedFrame {
	// Legacy DXGI shared texture handle (for OBS gs_texture_open_shared)
	uint32_t sharedHandle = 0;
	uint32_t slotIndex = 0;  // 0..(kSharedSlotCount - 1) ring buffer slot
	uint64_t generation = 0; // Increments whenever shared textures are recreated (resize / SDR<->HDR)
	uint32_t width = 0;
	uint32_t height = 0;
	bool hdrScrgb = false; // false = BGRA8 sRGB, true = RGBA16F linear scRGB (HDR10)
	uint64_t timestampNs = 0;
};

enum class DecodedPixelFormat : uint32_t {
	NV12 = 0,
	P010 = 1,
	I420 = 2,
	I444 = 3,
	I422 = 4,
	BGRA = 5,
};

struct DecodedVideoFrame {
	uint32_t width = 0;
	uint32_t height = 0;
	DecodedPixelFormat format = DecodedPixelFormat::BGRA;
	const uint8_t *data[4] = {};
	uint32_t linesize[4] = {};
	bool fullRange = false;
	bool hdr = false;
	int colorspace = COLORSPACE_REC_709;
	uint64_t timestampNs = 0;
};

struct VideoDecoderStats {
	uint64_t framesReceived = 0;
	uint64_t framesDecoded = 0;
	uint64_t idrRequests = 0;
	uint32_t width = 0;
	uint32_t height = 0;
	double fps = 0.0;
	double avgDecodeMs = 0.0;
	double avgHostEncodeMs = 0.0;
	double avgNetReassemblyMs = 0.0;
	uint32_t rttMs = 0;
	uint32_t rttVarianceMs = 0;
	bool hardwareAccelerated = false;
	bool zeroCopyActive = false;
	std::string codecName;
	std::string hwDeviceName;
};

struct DecodedAudioFrame {
	const uint8_t *planes[8] = {};
	uint32_t frames = 0;
	uint32_t sampleRate = 48000;
	int channelCount = 2;
	uint64_t timestampNs = 0;
};

using VideoFrameCallback = std::function<void(const DecodedVideoFrame &)>;
using GpuVideoFrameCallback = std::function<void(const GpuSharedFrame &)>;
using AudioFrameCallback = std::function<void(const DecodedAudioFrame &)>;

} // namespace moonlight_obs
