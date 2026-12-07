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

class VideoDecoder {
public:
	using FrameCallback = VideoFrameCallback;
	using GpuFrameCallback = GpuVideoFrameCallback;

	VideoDecoder();
	~VideoDecoder();

	void setFrameCallback(FrameCallback cb);
	void setGpuFrameCallback(GpuFrameCallback cb);
	void setPreferHardware(bool preferHw);
	void setZeroCopyEnabled(bool enabled);
	void setConvertCpuFallbackToBgra(bool bgra);
	void setHdrActive(bool hdrActive);
	void setPreferredAdapterIndex(int adapterIndex);
	void setReservedSlotMask(uint32_t reservedMask);
	void setObsFrameIntervalNs(uint64_t intervalNs);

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
	int decodePreparedPacket(bool isIdr, bool hdrHint, uint8_t csHint, uint64_t timestampNs, double hostEncodeMs,
				 double netReassemblyMs);
	bool deliverCpuFrame(AVFrame *srcFrame, bool hdrHint, uint8_t csHint, uint64_t timestampNs, uint32_t &outW,
			     uint32_t &outH);

	static enum AVPixelFormat getHwFormatCallback(AVCodecContext *ctx, const enum AVPixelFormat *pixFmts);

	FrameCallback frameCallback_;
	GpuFrameCallback gpuFrameCallback_;
	bool preferHardware_ = true;
	std::atomic<bool> zeroCopyEnabled_{true};
	bool convertCpuFallbackToBgra_ = true;
	int preferredAdapterIndex_ = -1;
	bool threadPriorityBoosted_ = false;
	std::atomic<bool> hdrActive_{false};
	std::atomic<uint64_t> obsFrameIntervalNs_{0};

	int videoFormat_ = 0;
	int configuredWidth_ = 0;
	int configuredHeight_ = 0;
	int streamFps_ = 60;
	uint64_t frameIntervalUs_ = 16667;
	bool usingHardware_ = false;
	bool usingZeroCopy_ = false;
	bool hwFormatDroppedToSoftware_ = false;
	AVPixelFormat hwPixFmt_ = AV_PIX_FMT_NONE;
	std::string hwDeviceName_;
	std::string hwDeviceNameZeroCopy_;
	uint64_t lastGpuBltNs_ = 0;
	int lastBltW_ = 0;
	int lastBltH_ = 0;
	bool lastBltHdrHint_ = false;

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

	int consecutiveErrors_ = 0;
	int consecutiveEmptyPackets_ = 0;
	bool hasDecodedAnyFrame_ = false;
	bool fellBackToSoftware_ = false;
	bool statsDeviceNameInitialized_ = false;
	bool lastStatsHardware_ = false;
	bool lastStatsZeroCopy_ = false;
	bool lastStatsFellBack_ = false;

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
