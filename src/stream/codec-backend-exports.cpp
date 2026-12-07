/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 Tulantro LLC (Paragon Tweaks)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "audio-decoder.hpp"
#include "codec-backend-abi.hpp"
#include "video-decoder.hpp"

#include <cstdio>
#include <cstring>

#ifndef MOONLIGHT_BACKEND_LABEL
#define MOONLIGHT_BACKEND_LABEL "FFmpeg"
#endif

#ifdef _WIN32
#define ML_CODEC_EXPORT __declspec(dllexport)
#else
#define ML_CODEC_EXPORT __attribute__((visibility("default")))
#endif

struct MlVideoDecoder {
	moonlight_obs::VideoDecoder impl;
};

struct MlAudioDecoder {
	moonlight_obs::AudioDecoder impl;
};

namespace {

MlVideoDecoder *apiVideoCreate()
{
	return new MlVideoDecoder();
}

void apiVideoDestroy(MlVideoDecoder *dec)
{
	delete dec;
}

void apiVideoSetCallbacks(MlVideoDecoder *dec, MlVideoFrameFn cpuCb, MlGpuFrameFn gpuCb, void *userData)
{
	if (!dec) {
		return;
	}
	if (cpuCb) {
		dec->impl.setFrameCallback([cpuCb, userData](const moonlight_obs::DecodedVideoFrame &f) {
			MlDecodedVideoFrame c = {};
			c.width = f.width;
			c.height = f.height;
			c.format = static_cast<uint32_t>(f.format);
			for (int i = 0; i < 4; ++i) {
				c.data[i] = f.data[i];
				c.linesize[i] = f.linesize[i];
			}
			c.fullRange = f.fullRange ? 1 : 0;
			c.hdr = f.hdr ? 1 : 0;
			c.colorspace = f.colorspace;
			c.timestampNs = f.timestampNs;
			cpuCb(userData, &c);
		});
	} else {
		dec->impl.setFrameCallback(nullptr);
	}

	if (gpuCb) {
		dec->impl.setGpuFrameCallback([gpuCb, userData](const moonlight_obs::GpuSharedFrame &g) {
			MlGpuSharedFrame c = {};
			c.sharedHandle = g.sharedHandle;
			c.width = g.width;
			c.height = g.height;
			c.slotIndex = g.slotIndex;
			c.generation = g.generation;
			c.hdrScrgb = g.hdrScrgb ? 1 : 0;
			c.timestampNs = g.timestampNs;
			gpuCb(userData, &c);
		});
	} else {
		dec->impl.setGpuFrameCallback(nullptr);
	}
}

void apiVideoSetPreferHardware(MlVideoDecoder *dec, uint8_t preferHw)
{
	if (dec) {
		dec->impl.setPreferHardware(preferHw != 0);
	}
}

void apiVideoSetZeroCopyEnabled(MlVideoDecoder *dec, uint8_t enabled)
{
	if (dec) {
		dec->impl.setZeroCopyEnabled(enabled != 0);
	}
}

void apiVideoSetConvertCpuFallbackToBgra(MlVideoDecoder *dec, uint8_t bgra)
{
	if (dec) {
		dec->impl.setConvertCpuFallbackToBgra(bgra != 0);
	}
}

void apiVideoSetHdrActive(MlVideoDecoder *dec, uint8_t hdrActive)
{
	if (dec) {
		dec->impl.setHdrActive(hdrActive != 0);
	}
}

void apiVideoSetPreferredAdapterIndex(MlVideoDecoder *dec, int adapterIndex)
{
	if (dec) {
		dec->impl.setPreferredAdapterIndex(adapterIndex);
	}
}

void apiVideoSetReservedSlotMask(MlVideoDecoder *dec, uint32_t reservedMask)
{
	if (dec) {
		dec->impl.setReservedSlotMask(reservedMask);
	}
}

void apiVideoSetObsFrameIntervalNs(MlVideoDecoder *dec, uint64_t intervalNs)
{
	if (dec) {
		dec->impl.setObsFrameIntervalNs(intervalNs);
	}
}

int apiVideoInit(MlVideoDecoder *dec, int videoFormat, int width, int height, int redrawRate)
{
	return dec ? dec->impl.init(videoFormat, width, height, redrawRate) : -1;
}

void apiVideoCleanup(MlVideoDecoder *dec)
{
	if (dec) {
		dec->impl.cleanup();
	}
}

int apiVideoSubmitDecodeUnit(MlVideoDecoder *dec, PDECODE_UNIT decodeUnit)
{
	return dec ? dec->impl.submitDecodeUnit(decodeUnit) : DR_NEED_IDR;
}

int apiVideoDecodeRawPacket(MlVideoDecoder *dec, const uint8_t *data, size_t size, uint8_t isIdr, uint8_t hdrActive,
			    uint8_t colorspace, uint64_t timestampNs, double hostEncodeMs, double netReassemblyMs)
{
	return dec ? dec->impl.decodeRawPacket(data, size, isIdr != 0, hdrActive != 0, colorspace, timestampNs,
					       hostEncodeMs, netReassemblyMs)
		   : DR_NEED_IDR;
}

void apiVideoGetStats(const MlVideoDecoder *dec, MlVideoDecoderStats *outStats)
{
	if (!dec || !outStats) {
		return;
	}
	std::memset(outStats, 0, sizeof(*outStats));
	auto s = dec->impl.stats();
	outStats->framesReceived = s.framesReceived;
	outStats->framesDecoded = s.framesDecoded;
	outStats->idrRequests = s.idrRequests;
	outStats->width = s.width;
	outStats->height = s.height;
	outStats->fps = s.fps;
	outStats->avgDecodeMs = s.avgDecodeMs;
	outStats->avgHostEncodeMs = s.avgHostEncodeMs;
	outStats->avgNetReassemblyMs = s.avgNetReassemblyMs;
	outStats->rttMs = s.rttMs;
	outStats->rttVarianceMs = s.rttVarianceMs;
	outStats->hardwareAccelerated = s.hardwareAccelerated ? 1 : 0;
	outStats->zeroCopyActive = s.zeroCopyActive ? 1 : 0;
	std::snprintf(outStats->codecName, sizeof(outStats->codecName), "%s", s.codecName.c_str());
	std::snprintf(outStats->hwDeviceName, sizeof(outStats->hwDeviceName), "%s", s.hwDeviceName.c_str());
}

uint64_t apiVideoLastFrameTimeMs(const MlVideoDecoder *dec)
{
	return dec ? dec->impl.lastFrameTimeMs() : 0;
}

MlAudioDecoder *apiAudioCreate()
{
	return new MlAudioDecoder();
}

void apiAudioDestroy(MlAudioDecoder *dec)
{
	delete dec;
}

void apiAudioSetCallback(MlAudioDecoder *dec, MlAudioFrameFn cb, void *userData)
{
	if (!dec) {
		return;
	}
	if (cb) {
		dec->impl.setAudioCallback([cb, userData](const moonlight_obs::DecodedAudioFrame &f) {
			MlDecodedAudioFrame c = {};
			for (int i = 0; i < 8; ++i) {
				c.planes[i] = f.planes[i];
			}
			c.frames = f.frames;
			c.sampleRate = f.sampleRate;
			c.channelCount = f.channelCount;
			c.timestampNs = f.timestampNs;
			cb(userData, &c);
		});
	} else {
		dec->impl.setAudioCallback(nullptr);
	}
}

void apiAudioSetEnabled(MlAudioDecoder *dec, uint8_t enabled)
{
	if (dec) {
		dec->impl.setEnabled(enabled != 0);
	}
}

int apiAudioInit(MlAudioDecoder *dec, int audioConfiguration, const OPUS_MULTISTREAM_CONFIGURATION *opusConfig)
{
	return dec ? dec->impl.init(audioConfiguration, opusConfig) : -1;
}

void apiAudioCleanup(MlAudioDecoder *dec)
{
	if (dec) {
		dec->impl.cleanup();
	}
}

void apiAudioDecodeAndPlaySample(MlAudioDecoder *dec, const char *sampleData, int sampleLength)
{
	if (dec) {
		dec->impl.decodeAndPlaySample(sampleData, sampleLength);
	}
}

const MoonlightCodecBackendApi kApi = {
	MOONLIGHT_CODEC_BACKEND_ABI_VERSION,
	MOONLIGHT_BACKEND_LABEL,
	&apiVideoCreate,
	&apiVideoDestroy,
	&apiVideoSetCallbacks,
	&apiVideoSetPreferHardware,
	&apiVideoSetZeroCopyEnabled,
	&apiVideoSetConvertCpuFallbackToBgra,
	&apiVideoSetHdrActive,
	&apiVideoSetPreferredAdapterIndex,
	&apiVideoSetReservedSlotMask,
	&apiVideoSetObsFrameIntervalNs,
	&apiVideoInit,
	&apiVideoCleanup,
	&apiVideoSubmitDecodeUnit,
	&apiVideoDecodeRawPacket,
	&apiVideoGetStats,
	&apiVideoLastFrameTimeMs,
	&apiAudioCreate,
	&apiAudioDestroy,
	&apiAudioSetCallback,
	&apiAudioSetEnabled,
	&apiAudioInit,
	&apiAudioCleanup,
	&apiAudioDecodeAndPlaySample,
};

} // namespace

extern "C" ML_CODEC_EXPORT const MoonlightCodecBackendApi *moonlight_codec_backend_get_api(uint32_t expectedAbiVersion)
{
	if (expectedAbiVersion != MOONLIGHT_CODEC_BACKEND_ABI_VERSION) {
		return nullptr;
	}
	return &kApi;
}
