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

#include <Limelight.h>

#ifdef MOONLIGHT_WITH_FFMPEG
extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
}
#endif

#include <atomic>
#include <cstdint>
#include <functional>
#include <unordered_map>

#ifdef _WIN32
struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Query;
struct ID3D11VideoDevice;
struct ID3D11VideoContext;
struct ID3D11VideoContext1;
struct ID3D11VideoProcessorEnumerator;
struct ID3D11VideoProcessor;
struct ID3D11Texture2D;
struct ID3D11VideoProcessorOutputView;
struct ID3D11VideoProcessorInputView;
#endif

namespace moonlight_obs {

#ifdef _WIN32

// Converts FFmpeg D3D11VA decoded NV12/P010 surfaces directly in GPU VRAM using
// ID3D11VideoProcessor into an 8-slot reader-aware ring buffer of shared BGRA8 (SDR) or RGBA16F (HDR scRGB)
// textures readable by OBS via gs_texture_open_shared() with zero CPU/PCIe readback and
// per-frame D3D11 event synchronization to eliminate cross-device tearing.
enum class ZeroCopyStatus {
	Failed = 0,   // Zero-copy unsupported or errored; caller may fall back to CPU readback
	Ready = 1,    // outFrame is complete and safe for OBS to read
	Deferred = 2, // GPU blt still in flight; kept pending without triggering CPU fallback
};

class D3D11ZeroCopy {
public:
	static constexpr uint32_t kSharedSlotCount = 8;

	D3D11ZeroCopy();
	~D3D11ZeroCopy();

	// Probes the active Streaming PC D3D11 GPU for hardware H.264 / HEVC / 10-bit / AV1 decode profiles (cached).
	static GpuDecodeCaps probeGpuDecodeCaps(int preferredAdapterIndex = -1);

	void reset();

	// Bitmask of ring slots currently held by the reader (OBS latched slot + FIFO slots).
	void setReservedSlotMask(uint32_t mask) { reservedSlotMask_.store(mask, std::memory_order_release); }
	uint32_t reservedSlotMask() const { return reservedSlotMask_.load(std::memory_order_acquire); }

#ifdef MOONLIGHT_WITH_FFMPEG
	// Processes a D3D11VA hardware AVFrame (frame->format == AV_PIX_FMT_D3D11).
	// Returns Ready when outFrame is published, Deferred when GPU blt is still pending, or Failed to trigger CPU fallback.
	ZeroCopyStatus processFrame(AVBufferRef *hwDeviceCtxRef, AVFrame *hwFrame, bool hdrHint, uint8_t csHint,
				    uint64_t timestampNs, uint64_t frameIntervalUs, GpuSharedFrame &outFrame,
				    GpuSharedFrame *outCompletedPending = nullptr,
				    bool *outHasCompletedPending = nullptr);
#endif

	// Direct texture helper exposed for unit testing cross-device shared handle interop.
	ZeroCopyStatus processRawTexture(ID3D11Device *device, ID3D11DeviceContext *devCtx,
					 ID3D11VideoDevice *videoDev, ID3D11VideoContext *videoCtx,
					 ID3D11Texture2D *srcTex, uint32_t srcSlice, uint32_t contentWidth,
					 uint32_t contentHeight, bool hdr, bool fullRange, int colorspace,
					 uint64_t timestampNs, GpuSharedFrame &outFrame, uint64_t frameIntervalUs = 0,
					 GpuSharedFrame *outCompletedPending = nullptr,
					 bool *outHasCompletedPending = nullptr);

private:
	bool ensurePipeline(ID3D11Device *device, ID3D11VideoDevice *videoDev, uint32_t inW, uint32_t inH,
			    uint32_t outW, uint32_t outH, bool wantHdr);
	void releaseInputViewCache();
	void releasePipeline();

	ID3D11Device *cachedDevice_ = nullptr;
	ID3D11VideoProcessorEnumerator *vpEnum_ = nullptr;
	ID3D11VideoProcessor *vp_ = nullptr;
	ID3D11Texture2D *sharedTex_[kSharedSlotCount] = {};
	ID3D11VideoProcessorOutputView *outView_[kSharedSlotCount] = {};
	ID3D11Query *eventQuery_[kSharedSlotCount] = {};
	uint32_t sharedHandles_[kSharedSlotCount] = {};

	// Cached input views keyed by slice index for the active D3D11VA decode texture array
	ID3D11Texture2D *cachedSrcTex_ = nullptr;
	std::unordered_map<uint32_t, ID3D11VideoProcessorInputView *> inputViewCache_;

	// Cached VideoProcessor state to avoid redundant per-frame COM/state churn
	bool vpStateConfigured_ = false;
	bool lastWantHdr_ = false;
	bool lastFullRange_ = false;
	int lastColorspace_ = -1;
	uint32_t lastContentW_ = 0;
	uint32_t lastContentH_ = 0;

	uint32_t inW_ = 0;
	uint32_t inH_ = 0;
	uint32_t outW_ = 0;
	uint32_t outH_ = 0;
	bool outputHdrScrgb_ = false;
	uint64_t generation_ = 0;
	uint32_t nextSlot_ = 0;

	std::atomic<uint32_t> reservedSlotMask_{0};
	uint32_t pendingSlotMask_ = 0;
	uint32_t pendingOrder_[kSharedSlotCount] = {};
	uint32_t pendingOrderCount_ = 0;
	GpuSharedFrame pendingFrames_[kSharedSlotCount] = {};
};

#endif // _WIN32

} // namespace moonlight_obs
