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

#include "codec-backend-abi.hpp"
#include "codec-types.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>

namespace moonlight_obs {

// Runtime loader that selects the matching FFmpeg sidecar decoder DLL for the running OBS version:
// - OBS 33.x (FFmpeg 8 / avcodec-62.dll) -> moonlight-dec-ff8.dll
// - OBS 31.x & 32.x (FFmpeg 7 / avcodec-61.dll) -> moonlight-dec-ff7.dll
class CodecBackendLoader {
public:
	static const MoonlightCodecBackendApi *getApi(std::string *outError = nullptr);
	static std::string activeBackendName();
};

class VideoDecoderProxy {
public:
	VideoDecoderProxy();
	~VideoDecoderProxy();

	VideoDecoderProxy(const VideoDecoderProxy &) = delete;
	VideoDecoderProxy &operator=(const VideoDecoderProxy &) = delete;

	void setFrameCallback(VideoFrameCallback cb);
	void setGpuFrameCallback(GpuVideoFrameCallback cb);
	void setPreferHardware(bool preferHw);
	void setZeroCopyEnabled(bool enabled);
	void setConvertCpuFallbackToBgra(bool bgra);
	void setHdrActive(bool hdrActive);
	void setPreferredAdapterIndex(int adapterIndex);
	void setReservedSlotMask(uint32_t reservedMask);
	void setObsFrameIntervalNs(uint64_t intervalNs);

	int init(int videoFormat, int width, int height, int redrawRate);
	void cleanup();
	int submitDecodeUnit(PDECODE_UNIT decodeUnit);
	int decodeRawPacket(const uint8_t *data, size_t size, bool isIdr, bool hdrActive, uint8_t colorspace,
			    uint64_t timestampNs, double hostEncodeMs = 0.0, double netReassemblyMs = 0.0);

	VideoDecoderStats stats() const;
	uint64_t lastFrameTimeMs() const;

private:
	bool ensureHandle();
	void pushCallbacks();

	static void onCpuFrameTrampoline(void *userData, const MlDecodedVideoFrame *frame);
	static void onGpuFrameTrampoline(void *userData, const MlGpuSharedFrame *frame);

	std::mutex initMutex_;
	std::atomic<const MoonlightCodecBackendApi *> api_{nullptr};
	std::atomic<MlVideoDecoder *> handle_{nullptr};

	VideoFrameCallback cpuCb_;
	GpuVideoFrameCallback gpuCb_;
	bool preferHw_ = true;
	std::atomic<bool> zeroCopy_{true};
	bool convertBgra_ = true;
	bool hdrActive_ = false;
	int preferredAdapterIndex_ = -1;
	std::atomic<uint32_t> reservedSlotMask_{0};
	std::atomic<uint64_t> obsFrameIntervalNs_{0};
};

class AudioDecoderProxy {
public:
	AudioDecoderProxy();
	~AudioDecoderProxy();

	AudioDecoderProxy(const AudioDecoderProxy &) = delete;
	AudioDecoderProxy &operator=(const AudioDecoderProxy &) = delete;

	void setAudioCallback(AudioFrameCallback cb);
	void setEnabled(bool enabled);

	int init(int audioConfiguration, const OPUS_MULTISTREAM_CONFIGURATION *opusConfig);
	void cleanup();
	void decodeAndPlaySample(const char *sampleData, int sampleLength);

private:
	bool ensureHandle();
	void pushCallback();

	static void onAudioFrameTrampoline(void *userData, const MlDecodedAudioFrame *frame);

	const MoonlightCodecBackendApi *api_ = nullptr;
	MlAudioDecoder *handle_ = nullptr;
	AudioFrameCallback audioCb_;
	bool enabled_ = true;
};

} // namespace moonlight_obs
