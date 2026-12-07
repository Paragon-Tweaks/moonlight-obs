/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 moonlight-obs contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "d3d11-zerocopy.hpp"

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <d3d11.h>
#include <d3d11_1.h>
#include <dxgi.h>
#include <dxgi1_2.h>

extern "C" {
#include <libavutil/hwcontext_d3d11va.h>
}

namespace moonlight_obs {

namespace {

template <typename T> void safeRelease(T *&ptr)
{
	if (ptr) {
		ptr->Release();
		ptr = nullptr;
	}
}

DXGI_COLOR_SPACE_TYPE selectInputColorSpace(bool hdr, bool fullRange, int colorspace)
{
	if (hdr) {
		return DXGI_COLOR_SPACE_YCBCR_STUDIO_G2084_LEFT_P2020;
	}
	if (colorspace == COLORSPACE_REC_601) {
		return fullRange ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P601
				 : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P601;
	}
	return fullRange ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P709 : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709;
}

} // namespace

D3D11ZeroCopy::D3D11ZeroCopy() = default;

D3D11ZeroCopy::~D3D11ZeroCopy()
{
	reset();
}

void D3D11ZeroCopy::reset()
{
	releasePipeline();
}

void D3D11ZeroCopy::releasePipeline()
{
	for (int i = 0; i < 2; ++i) {
		safeRelease(outView_[i]);
		safeRelease(sharedTex_[i]);
		sharedHandles_[i] = 0;
	}
	safeRelease(vp_);
	safeRelease(vpEnum_);
	cachedDevice_ = nullptr;
	inW_ = 0;
	inH_ = 0;
	outW_ = 0;
	outH_ = 0;
	outputHdrScrgb_ = false;
	nextSlot_ = 0;
}

bool D3D11ZeroCopy::ensurePipeline(ID3D11Device *device, ID3D11VideoDevice *videoDev, uint32_t inW, uint32_t inH,
				   uint32_t outW, uint32_t outH, bool wantHdr)
{
	if (cachedDevice_ == device && vp_ && inW_ == inW && inH_ == inH && outW_ == outW && outH_ == outH &&
	    outputHdrScrgb_ == wantHdr) {
		return true;
	}

	releasePipeline();

	D3D11_VIDEO_PROCESSOR_CONTENT_DESC contentDesc = {};
	contentDesc.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
	contentDesc.InputWidth = inW;
	contentDesc.InputHeight = inH;
	contentDesc.OutputWidth = outW;
	contentDesc.OutputHeight = outH;
	contentDesc.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;

	HRESULT hr = videoDev->CreateVideoProcessorEnumerator(&contentDesc, &vpEnum_);
	if (FAILED(hr) || !vpEnum_) {
		releasePipeline();
		return false;
	}

	hr = videoDev->CreateVideoProcessor(vpEnum_, 0, &vp_);
	if (FAILED(hr) || !vp_) {
		releasePipeline();
		return false;
	}

	// For HDR10 P010 streams, prefer linear scRGB RGBA16F (matches OBS win-capture HDR pipeline).
	// If driver rejects RGBA16F VideoProcessor output, fall back cleanly to BGRA8 SDR.
	DXGI_FORMAT outFormat = wantHdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
	bool actualHdrScrgb = wantHdr;

	auto createSharedPair = [&](DXGI_FORMAT fmt) -> bool {
		for (int i = 0; i < 2; ++i) {
			safeRelease(outView_[i]);
			safeRelease(sharedTex_[i]);
			sharedHandles_[i] = 0;
		}

		D3D11_TEXTURE2D_DESC td = {};
		td.Width = outW;
		td.Height = outH;
		td.MipLevels = 1;
		td.ArraySize = 1;
		td.Format = fmt;
		td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		td.MiscFlags = D3D11_RESOURCE_MISC_SHARED;

		D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ovDesc = {};
		ovDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
		ovDesc.Texture2D.MipSlice = 0;

		for (int i = 0; i < 2; ++i) {
			hr = device->CreateTexture2D(&td, nullptr, &sharedTex_[i]);
			if (FAILED(hr) || !sharedTex_[i]) {
				return false;
			}
			hr = videoDev->CreateVideoProcessorOutputView(sharedTex_[i], vpEnum_, &ovDesc, &outView_[i]);
			if (FAILED(hr) || !outView_[i]) {
				return false;
			}
			IDXGIResource *dxgiRes = nullptr;
			hr = sharedTex_[i]->QueryInterface(__uuidof(IDXGIResource),
							   reinterpret_cast<void **>(&dxgiRes));
			if (FAILED(hr) || !dxgiRes) {
				return false;
			}
			HANDLE h = nullptr;
			hr = dxgiRes->GetSharedHandle(&h);
			dxgiRes->Release();
			if (FAILED(hr) || !h) {
				return false;
			}
			sharedHandles_[i] = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(h));
		}
		return true;
	};

	if (!createSharedPair(outFormat)) {
		if (wantHdr) {
			// Fallback to BGRA8 if GPU video processor cannot output RGBA16F
			actualHdrScrgb = false;
			if (!createSharedPair(DXGI_FORMAT_B8G8R8A8_UNORM)) {
				releasePipeline();
				return false;
			}
		} else {
			releasePipeline();
			return false;
		}
	}

	cachedDevice_ = device;
	inW_ = inW;
	inH_ = inH;
	outW_ = outW;
	outH_ = outH;
	outputHdrScrgb_ = actualHdrScrgb;
	generation_++;
	nextSlot_ = 0;
	return true;
}

bool D3D11ZeroCopy::processRawTexture(ID3D11Device *device, ID3D11DeviceContext *devCtx, ID3D11VideoDevice *videoDev,
				      ID3D11VideoContext *videoCtx, ID3D11Texture2D *srcTex, uint32_t srcSlice,
				      uint32_t contentWidth, uint32_t contentHeight, bool hdr, bool fullRange,
				      int colorspace, uint64_t timestampNs, GpuSharedFrame &outFrame)
{
	if (!device || !devCtx || !videoDev || !videoCtx || !srcTex || contentWidth == 0 || contentHeight == 0) {
		return false;
	}

	D3D11_TEXTURE2D_DESC srcDesc = {};
	srcTex->GetDesc(&srcDesc);

	// Only NV12 / P010 hardware surfaces are supported by VideoProcessor; exotic formats fall back cleanly.
	if (srcDesc.Format != DXGI_FORMAT_NV12 && srcDesc.Format != DXGI_FORMAT_P010) {
		return false;
	}

	bool wantHdr = hdr && (srcDesc.Format == DXGI_FORMAT_P010);
	if (!ensurePipeline(device, videoDev, srcDesc.Width, srcDesc.Height, contentWidth, contentHeight, wantHdr)) {
		return false;
	}

	// Configure input & output color spaces accurately (supports Rec.709/601 Full/Limited + HDR10 PQ -> scRGB)
	ID3D11VideoContext1 *videoCtx1 = nullptr;
	if (SUCCEEDED(videoCtx->QueryInterface(__uuidof(ID3D11VideoContext1),
					       reinterpret_cast<void **>(&videoCtx1))) &&
	    videoCtx1) {
		videoCtx1->VideoProcessorSetStreamColorSpace1(vp_, 0, selectInputColorSpace(wantHdr, fullRange, colorspace));
		videoCtx1->VideoProcessorSetOutputColorSpace1(
			vp_, outputHdrScrgb_ ? DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709
					     : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
		videoCtx1->Release();
	} else {
		D3D11_VIDEO_PROCESSOR_COLOR_SPACE cs = {};
		cs.Usage = 0;
		cs.RGB_Range = 0; // Full RGB output
		cs.YCbCr_Matrix = (colorspace == COLORSPACE_REC_601) ? 0 : 1; // 1 = BT.709
		cs.YCbCr_xvYCC = 0;
		cs.Nominal_Range = fullRange ? D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255
					     : D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
		videoCtx->VideoProcessorSetStreamColorSpace(vp_, 0, &cs);

		D3D11_VIDEO_PROCESSOR_COLOR_SPACE outCs = {};
		outCs.RGB_Range = 0; // Full 0-255 RGB
		videoCtx->VideoProcessorSetOutputColorSpace(vp_, &outCs);
	}

	// Disable automatic driver post-processing (sharpening/denoise) for exact pixel fidelity & minimal latency
	videoCtx->VideoProcessorSetStreamAutoProcessingMode(vp_, 0, FALSE);

	// Crop macroblock-aligned decode surfaces (e.g., 1920x1088 -> 1920x1080) cleanly
	RECT srcRect = {0, 0, static_cast<LONG>(contentWidth), static_cast<LONG>(contentHeight)};
	RECT dstRect = {0, 0, static_cast<LONG>(contentWidth), static_cast<LONG>(contentHeight)};
	videoCtx->VideoProcessorSetStreamSourceRect(vp_, 0, TRUE, &srcRect);
	videoCtx->VideoProcessorSetStreamDestRect(vp_, 0, TRUE, &dstRect);
	videoCtx->VideoProcessorSetOutputTargetRect(vp_, TRUE, &dstRect);

	D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC ivDesc = {};
	ivDesc.FourCC = 0;
	ivDesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
	ivDesc.Texture2D.MipSlice = 0;
	ivDesc.Texture2D.ArraySlice = srcSlice;

	ID3D11VideoProcessorInputView *inView = nullptr;
	HRESULT hr = videoDev->CreateVideoProcessorInputView(srcTex, vpEnum_, &ivDesc, &inView);
	if (FAILED(hr) || !inView) {
		return false;
	}

	D3D11_VIDEO_PROCESSOR_STREAM stream = {};
	stream.Enable = TRUE;
	stream.pInputSurface = inView;

	uint32_t slot = nextSlot_;
	hr = videoCtx->VideoProcessorBlt(vp_, outView_[slot], 0, 1, &stream);
	inView->Release();

	if (FAILED(hr)) {
		return false;
	}

	// Flush GPU command queue immediately so OBS's D3D11 device sees the completed frame
	devCtx->Flush();

	outFrame.sharedHandle = sharedHandles_[slot];
	outFrame.slotIndex = slot;
	outFrame.generation = generation_;
	outFrame.width = contentWidth;
	outFrame.height = contentHeight;
	outFrame.hdrScrgb = outputHdrScrgb_;
	outFrame.timestampNs = timestampNs;

	nextSlot_ = (slot + 1) & 1u;
	return true;
}

bool D3D11ZeroCopy::processFrame(AVBufferRef *hwDeviceCtxRef, AVFrame *hwFrame, bool hdrHint, uint8_t csHint,
				 uint64_t timestampNs, GpuSharedFrame &outFrame)
{
	if (!hwDeviceCtxRef || !hwFrame || hwFrame->format != AV_PIX_FMT_D3D11 || !hwFrame->data[0]) {
		return false;
	}

	auto *avHwDev = reinterpret_cast<AVHWDeviceContext *>(hwDeviceCtxRef->data);
	if (!avHwDev || avHwDev->type != AV_HWDEVICE_TYPE_D3D11VA || !avHwDev->hwctx) {
		return false;
	}

	auto *d3d11Ctx = static_cast<AVD3D11VADeviceContext *>(avHwDev->hwctx);
	if (!d3d11Ctx->device || !d3d11Ctx->device_context || !d3d11Ctx->video_device || !d3d11Ctx->video_context) {
		return false;
	}

	auto *srcTex = reinterpret_cast<ID3D11Texture2D *>(hwFrame->data[0]);
	uint32_t srcSlice = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(hwFrame->data[1]));

	bool fullRange = (hwFrame->color_range == AVCOL_RANGE_JPEG);
	bool isHdr = (hwFrame->color_trc == AVCOL_TRC_SMPTE2084) || hdrHint;
	int cs = csHint;
	if (hwFrame->colorspace == AVCOL_SPC_BT2020_NCL || hwFrame->colorspace == AVCOL_SPC_BT2020_CL) {
		cs = COLORSPACE_REC_2020;
	} else if (hwFrame->colorspace == AVCOL_SPC_BT709) {
		cs = COLORSPACE_REC_709;
	} else if (hwFrame->colorspace == AVCOL_SPC_SMPTE170M || hwFrame->colorspace == AVCOL_SPC_BT470BG) {
		cs = COLORSPACE_REC_601;
	}

	if (d3d11Ctx->lock) {
		d3d11Ctx->lock(d3d11Ctx->lock_ctx);
	}
	bool ok = processRawTexture(d3d11Ctx->device, d3d11Ctx->device_context, d3d11Ctx->video_device,
				    d3d11Ctx->video_context, srcTex, srcSlice,
				    static_cast<uint32_t>(hwFrame->width), static_cast<uint32_t>(hwFrame->height),
				    isHdr, fullRange, cs, timestampNs, outFrame);
	if (d3d11Ctx->unlock) {
		d3d11Ctx->unlock(d3d11Ctx->lock_ctx);
	}
	return ok;
}

} // namespace moonlight_obs

#endif // _WIN32
