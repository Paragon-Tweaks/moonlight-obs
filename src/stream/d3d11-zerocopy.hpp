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

#include <Limelight.h>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
}

#include <cstdint>
#include <functional>

#ifdef _WIN32
struct ID3D11Device;
struct ID3D11DeviceContext;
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

struct GpuSharedFrame {
	// Legacy DXGI shared texture handle (for OBS gs_texture_open_shared)
	uint32_t sharedHandle = 0;
	uint32_t slotIndex = 0;     // 0 or 1 (double-buffered ping-pong)
	uint64_t generation = 0;    // Increments whenever shared textures are recreated (resize / SDR<->HDR)
	uint32_t width = 0;
	uint32_t height = 0;
	bool hdrScrgb = false;      // false = BGRA8 sRGB, true = RGBA16F linear scRGB (HDR10)
	uint64_t timestampNs = 0;
};

#ifdef _WIN32

// Converts FFmpeg D3D11VA decoded NV12/P010 surfaces directly in GPU VRAM using
// ID3D11VideoProcessor into double-buffered shared BGRA8 (SDR) or RGBA16F (HDR scRGB)
// textures readable by OBS via gs_texture_open_shared() with zero CPU/PCIe readback.
class D3D11ZeroCopy {
public:
	D3D11ZeroCopy();
	~D3D11ZeroCopy();

	void reset();

	// Processes a D3D11VA hardware AVFrame (frame->format == AV_PIX_FMT_D3D11).
	// Returns true and populates outFrame on success; false triggers automatic CPU fallback.
	bool processFrame(AVBufferRef *hwDeviceCtxRef, AVFrame *hwFrame, bool hdrHint, uint8_t csHint,
			  uint64_t timestampNs, GpuSharedFrame &outFrame);

	// Direct texture helper exposed for unit testing cross-device shared handle interop.
	bool processRawTexture(ID3D11Device *device, ID3D11DeviceContext *devCtx, ID3D11VideoDevice *videoDev,
			       ID3D11VideoContext *videoCtx, ID3D11Texture2D *srcTex, uint32_t srcSlice,
			       uint32_t contentWidth, uint32_t contentHeight, bool hdr, bool fullRange, int colorspace,
			       uint64_t timestampNs, GpuSharedFrame &outFrame);

private:
	bool ensurePipeline(ID3D11Device *device, ID3D11VideoDevice *videoDev, uint32_t inW, uint32_t inH,
			    uint32_t outW, uint32_t outH, bool wantHdr);
	void releasePipeline();

	ID3D11Device *cachedDevice_ = nullptr;
	ID3D11VideoProcessorEnumerator *vpEnum_ = nullptr;
	ID3D11VideoProcessor *vp_ = nullptr;
	ID3D11Texture2D *sharedTex_[2] = {nullptr, nullptr};
	ID3D11VideoProcessorOutputView *outView_[2] = {nullptr, nullptr};
	uint32_t sharedHandles_[2] = {0, 0};

	uint32_t inW_ = 0;
	uint32_t inH_ = 0;
	uint32_t outW_ = 0;
	uint32_t outH_ = 0;
	bool outputHdrScrgb_ = false;
	uint64_t generation_ = 0;
	uint32_t nextSlot_ = 0;
};

#endif // _WIN32

} // namespace moonlight_obs
