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

#include <cstddef>
#include <cstdint>

#ifdef __cplusplus
extern "C" {
#endif

#define MOONLIGHT_CODEC_BACKEND_ABI_VERSION 3u

struct MlVideoDecoder;
struct MlAudioDecoder;

struct MlDecodedVideoFrame {
	uint32_t width;
	uint32_t height;
	uint32_t format; // matches DecodedPixelFormat
	const uint8_t *data[4];
	uint32_t linesize[4];
	uint8_t fullRange;
	uint8_t hdr;
	int32_t colorspace;
	uint64_t timestampNs;
};

struct MlGpuSharedFrame {
	uint32_t sharedHandle;
	uint32_t width;
	uint32_t height;
	uint32_t slotIndex;
	uint64_t generation;
	uint8_t hdrScrgb;
	uint64_t timestampNs;
};

struct MlVideoDecoderStats {
	uint64_t framesReceived;
	uint64_t framesDecoded;
	uint64_t idrRequests;
	uint32_t width;
	uint32_t height;
	double fps;
	double avgDecodeMs;
	double avgHostEncodeMs;
	double avgNetReassemblyMs;
	uint32_t rttMs;
	uint32_t rttVarianceMs;
	uint8_t hardwareAccelerated;
	uint8_t zeroCopyActive;
	char codecName[64];
	char hwDeviceName[64];
};

struct MlDecodedAudioFrame {
	const uint8_t *planes[8];
	uint32_t frames;
	uint32_t sampleRate;
	int32_t channelCount;
	uint64_t timestampNs;
};

typedef void (*MlVideoFrameFn)(void *userData, const struct MlDecodedVideoFrame *frame);
typedef void (*MlGpuFrameFn)(void *userData, const struct MlGpuSharedFrame *frame);
typedef void (*MlAudioFrameFn)(void *userData, const struct MlDecodedAudioFrame *frame);

struct MoonlightCodecBackendApi {
	uint32_t abiVersion;
	const char *backendName; // e.g. "FFmpeg 7" or "FFmpeg 8"

	// Video decoder API
	struct MlVideoDecoder *(*videoCreate)(void);
	void (*videoDestroy)(struct MlVideoDecoder *dec);
	void (*videoSetCallbacks)(struct MlVideoDecoder *dec, MlVideoFrameFn cpuCb, MlGpuFrameFn gpuCb, void *userData);
	void (*videoSetPreferHardware)(struct MlVideoDecoder *dec, uint8_t preferHw);
	void (*videoSetZeroCopyEnabled)(struct MlVideoDecoder *dec, uint8_t enabled);
	void (*videoSetConvertCpuFallbackToBgra)(struct MlVideoDecoder *dec, uint8_t bgra);
	void (*videoSetHdrActive)(struct MlVideoDecoder *dec, uint8_t hdrActive);
	void (*videoSetPreferredAdapterIndex)(struct MlVideoDecoder *dec, int adapterIndex);
	void (*videoSetReservedSlotMask)(struct MlVideoDecoder *dec, uint32_t reservedMask);
	void (*videoSetObsFrameIntervalNs)(struct MlVideoDecoder *dec, uint64_t intervalNs);
	int (*videoInit)(struct MlVideoDecoder *dec, int videoFormat, int width, int height, int redrawRate);
	void (*videoCleanup)(struct MlVideoDecoder *dec);
	int (*videoSubmitDecodeUnit)(struct MlVideoDecoder *dec, PDECODE_UNIT decodeUnit);
	int (*videoDecodeRawPacket)(struct MlVideoDecoder *dec, const uint8_t *data, size_t size, uint8_t isIdr,
				    uint8_t hdrActive, uint8_t colorspace, uint64_t timestampNs, double hostEncodeMs,
				    double netReassemblyMs);
	void (*videoGetStats)(const struct MlVideoDecoder *dec, struct MlVideoDecoderStats *outStats);
	uint64_t (*videoLastFrameTimeMs)(const struct MlVideoDecoder *dec);

	// Audio decoder API
	struct MlAudioDecoder *(*audioCreate)(void);
	void (*audioDestroy)(struct MlAudioDecoder *dec);
	void (*audioSetCallback)(struct MlAudioDecoder *dec, MlAudioFrameFn cb, void *userData);
	void (*audioSetEnabled)(struct MlAudioDecoder *dec, uint8_t enabled);
	int (*audioInit)(struct MlAudioDecoder *dec, int audioConfiguration,
			 const OPUS_MULTISTREAM_CONFIGURATION *opusConfig);
	void (*audioCleanup)(struct MlAudioDecoder *dec);
	void (*audioDecodeAndPlaySample)(struct MlAudioDecoder *dec, const char *sampleData, int sampleLength);
};

typedef const struct MoonlightCodecBackendApi *(*MoonlightCodecBackendGetApiFn)(uint32_t expectedAbiVersion);

#ifdef __cplusplus
}
#endif
