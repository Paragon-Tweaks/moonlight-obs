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

#include "d3d11-zerocopy.hpp"

#include <Limelight.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libswscale/swscale.h>
}

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace moonlight_obs {

enum class DecodedPixelFormat {
	NV12,
	P010,
	I420,
	I444,
	I422,
	BGRA,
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

class VideoDecoder {
public:
	using FrameCallback = std::function<void(const DecodedVideoFrame &)>;
	using GpuFrameCallback = std::function<void(const GpuSharedFrame &)>;

	VideoDecoder();
	~VideoDecoder();

	void setFrameCallback(FrameCallback cb);
	void setGpuFrameCallback(GpuFrameCallback cb);
	void setPreferHardware(bool preferHw);
	void setZeroCopyEnabled(bool enabled);
	void setConvertCpuFallbackToBgra(bool bgra);
	void setHdrActive(bool hdrActive);

	// Called from moonlight-common-c DECODER_RENDERER_CALLBACKS
	int init(int videoFormat, int width, int height, int redrawRate);
	void cleanup();
	int submitDecodeUnit(PDECODE_UNIT decodeUnit);

	// Direct packet submission helper for unit tests
	int decodeRawPacket(const uint8_t *data, size_t size, bool isIdr, bool hdrActive, uint8_t colorspace,
			    uint64_t timestampNs, double hostEncodeMs = 0.0, double netReassemblyMs = 0.0);

	VideoDecoderStats stats() const;
	uint64_t lastFrameTimeMs() const;

	static std::string videoFormatName(int videoFormat);

private:
	bool openDecoder(int videoFormat, int width, int height, bool tryHardware);
	void closeDecoder();
	bool deliverCpuFrame(AVFrame *srcFrame, bool hdrHint, uint8_t csHint, uint64_t timestampNs);

	static enum AVPixelFormat getHwFormatCallback(AVCodecContext *ctx, const enum AVPixelFormat *pixFmts);

	FrameCallback frameCallback_;
	GpuFrameCallback gpuFrameCallback_;
	bool preferHardware_ = true;
	bool zeroCopyEnabled_ = true;
	bool convertCpuFallbackToBgra_ = true;
	std::atomic<bool> hdrActive_{false};

	int videoFormat_ = 0;
	int configuredWidth_ = 0;
	int configuredHeight_ = 0;
	bool usingHardware_ = false;
	bool usingZeroCopy_ = false;
	AVPixelFormat hwPixFmt_ = AV_PIX_FMT_NONE;
	std::string hwDeviceName_;

	AVBufferRef *hwDeviceCtx_ = nullptr;
	AVCodecContext *codecCtx_ = nullptr;
	AVPacket *pkt_ = nullptr;
	AVFrame *frame_ = nullptr;
	AVFrame *swFrame_ = nullptr;
	AVFrame *convFrame_ = nullptr;
	SwsContext *swsCtx_ = nullptr;
	int swsSrcW_ = 0;
	int swsSrcH_ = 0;
	AVPixelFormat swsSrcFmt_ = AV_PIX_FMT_NONE;
	AVPixelFormat swsDstFmt_ = AV_PIX_FMT_NONE;
	int swsCs_ = -1;
	bool swsFullRange_ = false;

#ifdef _WIN32
	D3D11ZeroCopy d3d11ZeroCopy_;
#endif

	std::vector<uint8_t> packetBuf_;
	int consecutiveErrors_ = 0;
	bool hasDecodedAnyFrame_ = false;
	bool fellBackToSoftware_ = false;

	mutable std::mutex statsMutex_;
	VideoDecoderStats stats_;
	uint64_t windowStartMs_ = 0;
	uint64_t windowFrames_ = 0;
	double windowDecodeMsSum_ = 0.0;
	double windowHostEncodeMsSum_ = 0.0;
	uint64_t windowHostEncodeCount_ = 0;
	double windowNetReassemblyMsSum_ = 0.0;
	std::atomic<uint64_t> lastFrameTimeMs_{0};
};

} // namespace moonlight_obs
