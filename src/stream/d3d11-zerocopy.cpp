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
#include <windows.h>
#include <d3d11.h>
#include <d3d11_3.h>
#include <dxgi.h>
#include <dxgi1_2.h>
#include <algorithm>
#include <chrono>
#include <mutex>

#ifdef MOONLIGHT_WITH_FFMPEG
extern "C" {
#include <libavutil/hwcontext_d3d11va.h>
}
#endif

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

void D3D11TextureReads::reset()
{
	for (auto &query : done_) {
		safeRelease(query);
	}
	safeRelease(ctx_);
	device_ = nullptr;
	mask_ = 0;
}

bool D3D11TextureReads::prepare(ID3D11Device *device, uint32_t slot)
{
	if (!device || slot >= D3D11FrameQueue::kSlotCount) {
		return false;
	}
	if (device_ != device) {
		reset();
		device->GetImmediateContext(&ctx_);
		if (!ctx_) {
			return false;
		}
		device_ = device;
	}
	if (!done_[slot]) {
		const D3D11_QUERY_DESC desc{D3D11_QUERY_EVENT, 0};
		if (FAILED(device->CreateQuery(&desc, &done_[slot]))) {
			return false;
		}
	}

	// Poll once per draw without flushing or waiting. A repeated draw of
	// the same slot extends its reservation to the most recent End().
	for (uint32_t i = 0; i < D3D11FrameQueue::kSlotCount; ++i) {
		if (i == slot || !(mask_ & (1u << i))) {
			continue;
		}
		HRESULT hr = ctx_->GetData(done_[i], nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH);
		if (FAILED(hr)) {
			return false;
		}
		if (hr == S_OK) {
			mask_ &= ~(1u << i);
		}
	}
	return true;
}

void D3D11TextureReads::finishDraw(uint32_t slot)
{
	ctx_->End(done_[slot]);
	mask_ |= 1u << slot;
}

D3D11ZeroCopy::D3D11ZeroCopy() = default;

D3D11ZeroCopy::~D3D11ZeroCopy()
{
	reset();
}

GpuDecodeCaps D3D11ZeroCopy::probeGpuDecodeCaps(int preferredAdapterIndex)
{
	static std::mutex s_capsMutex;
	static int s_cachedAdapter = -2;
	static GpuDecodeCaps s_caps;

	std::lock_guard<std::mutex> lock(s_capsMutex);
	if (s_cachedAdapter == preferredAdapterIndex && s_caps.probed) {
		return s_caps;
	}

	GpuDecodeCaps caps;
	// Standard DXVA / D3D11 video decoder profile GUIDs
	static const GUID kH264VldNoFgt = {
		0x1b81be68, 0xa0c7, 0x11d3, {0xb9, 0x84, 0x00, 0xc0, 0x4f, 0x2e, 0x73, 0xc5}};
	static const GUID kHevcVldMain = {
		0x5b11d51b, 0x2f4c, 0x4452, {0xbc, 0xc3, 0x09, 0xf2, 0xa1, 0x16, 0x0c, 0xc0}};
	static const GUID kHevcVldMain10 = {
		0x107af0e0, 0xef1a, 0x4d19, {0xab, 0xa8, 0x67, 0xa1, 0x63, 0x07, 0x3d, 0x13}};
	static const GUID kAv1VldProfile0 = {
		0xb8be4ccb, 0xcf53, 0x46ba, {0x8d, 0x59, 0xd6, 0xb8, 0xa6, 0xda, 0x5d, 0x2a}};

	IDXGIFactory1 *factory = nullptr;
	IDXGIAdapter1 *chosenAdapter = nullptr;
	if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&factory))) && factory) {
		auto extractName = [&](IDXGIAdapter1 *ad) {
			DXGI_ADAPTER_DESC1 desc = {};
			if (SUCCEEDED(ad->GetDesc1(&desc))) {
				int len = WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, nullptr, 0, nullptr,
							      nullptr);
				if (len > 1) {
					caps.gpuName.resize(static_cast<size_t>(len - 1));
					WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, caps.gpuName.data(), len,
							    nullptr, nullptr);
				}
			}
		};

		if (preferredAdapterIndex >= 0) {
			IDXGIAdapter1 *ad = nullptr;
			if (SUCCEEDED(factory->EnumAdapters1(static_cast<UINT>(preferredAdapterIndex), &ad)) && ad) {
				chosenAdapter = ad;
				extractName(ad);
			}
		}

		if (!chosenAdapter) {
			IDXGIAdapter1 *ad = nullptr;
			for (UINT idx = 0; factory->EnumAdapters1(idx, &ad) != DXGI_ERROR_NOT_FOUND; ++idx) {
				DXGI_ADAPTER_DESC1 desc = {};
				if (SUCCEEDED(ad->GetDesc1(&desc))) {
					if (!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && desc.VendorId != 0x1414) {
						chosenAdapter = ad;
						extractName(ad);
						break;
					}
				}
				ad->Release();
			}
		}
		factory->Release();
	}

	ID3D11Device *dev = nullptr;
	ID3D11DeviceContext *ctx = nullptr;
	D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
	D3D_DRIVER_TYPE drvType = chosenAdapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE;
	HRESULT hr = D3D11CreateDevice(chosenAdapter, drvType, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT, nullptr, 0,
				       D3D11_SDK_VERSION, &dev, &fl, &ctx);
	if (chosenAdapter) {
		chosenAdapter->Release();
	}
	if (FAILED(hr) || !dev) {
		safeRelease(ctx);
		safeRelease(dev);
		return caps;
	}

	ID3D11VideoDevice *videoDev = nullptr;
	if (SUCCEEDED(dev->QueryInterface(__uuidof(ID3D11VideoDevice), reinterpret_cast<void **>(&videoDev))) &&
	    videoDev) {
		caps.probed = true;
		UINT count = videoDev->GetVideoDecoderProfileCount();
		for (UINT i = 0; i < count; ++i) {
			GUID g = {};
			if (SUCCEEDED(videoDev->GetVideoDecoderProfile(i, &g))) {
				if (IsEqualGUID(g, kH264VldNoFgt))
					caps.hasH264Hw = true;
				else if (IsEqualGUID(g, kHevcVldMain))
					caps.hasHevcHw = true;
				else if (IsEqualGUID(g, kHevcVldMain10))
					caps.hasHevc10Hw = true;
				else if (IsEqualGUID(g, kAv1VldProfile0)) {
					caps.hasAv1Hw = true;
					caps.hasAv110Hw = true;
				}
			}
		}
		videoDev->Release();
	}

	safeRelease(ctx);
	safeRelease(dev);
	s_cachedAdapter = preferredAdapterIndex;
	s_caps = caps;
	return s_caps;
}

void D3D11ZeroCopy::reset()
{
	releasePipeline();
}

void D3D11ZeroCopy::releaseInputViewCache()
{
	for (auto &kv : inputViewCache_) {
		if (kv.second) {
			kv.second->Release();
		}
	}
	inputViewCache_.clear();
	cachedSrcTex_ = nullptr;
}

void D3D11ZeroCopy::releasePipeline()
{
	releaseInputViewCache();
	safeRelease(flushContext_);
	for (uint32_t i = 0; i < kSharedSlotCount; ++i) {
		if (wakeEvent_[i]) {
			CloseHandle(wakeEvent_[i]);
			wakeEvent_[i] = nullptr;
		}
		safeRelease(eventQuery_[i]);
		safeRelease(outView_[i]);
		safeRelease(sharedTex_[i]);
		sharedHandles_[i] = 0;
	}
	safeRelease(vp_);
	safeRelease(vpEnum_);
	cachedDevice_ = nullptr;
	vpStateConfigured_ = false;
	lastWantHdr_ = false;
	lastFullRange_ = false;
	lastColorspace_ = -1;
	lastContentW_ = 0;
	lastContentH_ = 0;
	inW_ = 0;
	inH_ = 0;
	outW_ = 0;
	outH_ = 0;
	outputHdrScrgb_ = false;
	nextSlot_ = 0;
	pending_.clear();
}

bool D3D11ZeroCopy::ensurePipeline(ID3D11Device *device, ID3D11DeviceContext *devCtx, ID3D11VideoDevice *videoDev,
				   uint32_t inW, uint32_t inH, uint32_t outW, uint32_t outH, bool wantHdr)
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
	contentDesc.Usage = D3D11_VIDEO_USAGE_OPTIMAL_SPEED;

	HRESULT hr = videoDev->CreateVideoProcessorEnumerator(&contentDesc, &vpEnum_);
	if (FAILED(hr) || !vpEnum_) {
		contentDesc.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
		hr = videoDev->CreateVideoProcessorEnumerator(&contentDesc, &vpEnum_);
	}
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

	auto createSharedRing = [&](DXGI_FORMAT fmt) -> bool {
		for (uint32_t i = 0; i < kSharedSlotCount; ++i) {
			safeRelease(eventQuery_[i]);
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

		D3D11_QUERY_DESC qd = {};
		qd.Query = D3D11_QUERY_EVENT;
		qd.MiscFlags = 0;

		for (uint32_t i = 0; i < kSharedSlotCount; ++i) {
			hr = device->CreateTexture2D(&td, nullptr, &sharedTex_[i]);
			if (FAILED(hr) || !sharedTex_[i]) {
				return false;
			}
			hr = videoDev->CreateVideoProcessorOutputView(sharedTex_[i], vpEnum_, &ovDesc, &outView_[i]);
			if (FAILED(hr) || !outView_[i]) {
				return false;
			}
			// Flush only submits work. Without a completion query the shared
			// image cannot be handed to the other device safely.
			hr = device->CreateQuery(&qd, &eventQuery_[i]);
			if (FAILED(hr) || !eventQuery_[i]) {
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

	if (!createSharedRing(outFormat)) {
		if (wantHdr) {
			// Fallback to BGRA8 if GPU video processor cannot output RGBA16F
			actualHdrScrgb = false;
			if (!createSharedRing(DXGI_FORMAT_B8G8R8A8_UNORM)) {
				releasePipeline();
				return false;
			}
		} else {
			releasePipeline();
			return false;
		}
	}

	// A completion signal avoids rounding every fast blit up to a Windows
	// timer tick. The event query remains authoritative, even on timeout.
	if (SUCCEEDED(devCtx->QueryInterface(IID_PPV_ARGS(&flushContext_)))) {
		for (auto &event : wakeEvent_) {
			event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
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

ZeroCopyStatus D3D11ZeroCopy::processRawTexture(ID3D11Device *device, ID3D11DeviceContext *devCtx,
						ID3D11VideoDevice *videoDev, ID3D11VideoContext *videoCtx,
						ID3D11Texture2D *srcTex, uint32_t srcSlice, uint32_t contentWidth,
						uint32_t contentHeight, bool hdr, bool fullRange, int colorspace,
						uint64_t timestampNs, D3D11FrameQueue::Batch &out,
						uint64_t frameIntervalUs)
{
	out.count = 0;
	if (!device || !devCtx || !videoDev || !videoCtx || !srcTex || contentWidth == 0 || contentHeight == 0) {
		return ZeroCopyStatus::Failed;
	}

	D3D11_TEXTURE2D_DESC srcDesc = {};
	srcTex->GetDesc(&srcDesc);

	// Only NV12 / P010 hardware surfaces are supported by VideoProcessor; exotic formats fall back cleanly.
	if (srcDesc.Format != DXGI_FORMAT_NV12 && srcDesc.Format != DXGI_FORMAT_P010) {
		return ZeroCopyStatus::Failed;
	}

	bool wantHdr = hdr && (srcDesc.Format == DXGI_FORMAT_P010);
	if (!ensurePipeline(device, devCtx, videoDev, srcDesc.Width, srcDesc.Height, contentWidth, contentHeight,
			    wantHdr)) {
		return ZeroCopyStatus::Failed;
	}

	// Configure VideoProcessor color spaces & rects ONLY when parameters change (avoids per-frame COM churn!)
	if (!vpStateConfigured_ || lastWantHdr_ != wantHdr || lastFullRange_ != fullRange ||
	    lastColorspace_ != colorspace || lastContentW_ != contentWidth || lastContentH_ != contentHeight) {
		ID3D11VideoContext1 *videoCtx1 = nullptr;
		if (SUCCEEDED(videoCtx->QueryInterface(__uuidof(ID3D11VideoContext1),
						       reinterpret_cast<void **>(&videoCtx1))) &&
		    videoCtx1) {
			videoCtx1->VideoProcessorSetStreamColorSpace1(vp_, 0,
								      selectInputColorSpace(wantHdr, fullRange,
											    colorspace));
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

		vpStateConfigured_ = true;
		lastWantHdr_ = wantHdr;
		lastFullRange_ = fullRange;
		lastColorspace_ = colorspace;
		lastContentW_ = contentWidth;
		lastContentH_ = contentHeight;
	}

	// Reuse cached input views for FFmpeg's fixed D3D11VA decode texture array (eliminates per-frame COM alloc/free)
	if (cachedSrcTex_ != srcTex) {
		releaseInputViewCache();
		cachedSrcTex_ = srcTex;
	}
	ID3D11VideoProcessorInputView *inView = nullptr;
	auto it = inputViewCache_.find(srcSlice);
	if (it != inputViewCache_.end()) {
		inView = it->second;
	} else {
		D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC ivDesc = {};
		ivDesc.FourCC = 0;
		ivDesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
		ivDesc.Texture2D.MipSlice = 0;
		ivDesc.Texture2D.ArraySlice = srcSlice;

		HRESULT hr = videoDev->CreateVideoProcessorInputView(srcTex, vpEnum_, &ivDesc, &inView);
		if (FAILED(hr) || !inView) {
			return ZeroCopyStatus::Failed;
		}
		inputViewCache_[srcSlice] = inView;
	}

	// Keep every pending slot reserved until its completion is published.
	const uint32_t busyMask = reservedSlotMask_.load(std::memory_order_acquire) | pending_.slotMask();
	auto collect = [&](uint32_t current, bool ready) {
		return pending_.collect(out, [&](uint32_t index) {
			using Query = D3D11FrameQueue::Query;
			if (index == current) {
				return ready ? Query::Complete : Query::Pending;
			}
			HRESULT status =
				devCtx->GetData(eventQuery_[index], nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH);
			if (FAILED(status)) {
				return Query::Failed;
			}
			return status == S_OK ? Query::Complete : Query::Pending;
		});
	};
	uint32_t slot = kSharedSlotCount;
	for (uint32_t offset = 0; offset < kSharedSlotCount; ++offset) {
		uint32_t cand = (nextSlot_ + offset) % kSharedSlotCount;
		if ((busyMask & (1u << cand)) == 0) {
			slot = cand;
			break;
		}
	}
	if (slot == kSharedSlotCount) {
		// Even when no new blit fits, retire ready frames so the ring can recover.
		return collect(kSharedSlotCount, false);
	}

	D3D11_VIDEO_PROCESSOR_STREAM stream = {};
	stream.Enable = TRUE;
	stream.pInputSurface = inView;

	HRESULT hr = videoCtx->VideoProcessorBlt(vp_, outView_[slot], 0, 1, &stream);
	if (FAILED(hr)) {
		return ZeroCopyStatus::Failed;
	}

	devCtx->End(eventQuery_[slot]);
	const auto event = wakeEvent_[slot];
	if (event) {
		ResetEvent(event);
		flushContext_->Flush1(D3D11_CONTEXT_TYPE_ALL, event);
	} else {
		devCtx->Flush();
	}

	bool gpuReady = true;
	{
		// Prime/arm the query fence once without DONOTFLUSH (required on NVIDIA D3D11 drivers after
		// VideoProcessorBlt so the driver submits the query fence), then poll strictly with DONOTFLUSH.
		HRESULT qhr = devCtx->GetData(eventQuery_[slot], nullptr, 0, 0);
		if (qhr == S_FALSE) {
			for (int spin = 0; spin < 64; ++spin) {
				YieldProcessor();
				qhr = devCtx->GetData(eventQuery_[slot], nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH);
				if (qhr != S_FALSE) {
					break;
				}
			}
		}
		if (qhr == S_FALSE) {
			// Missing this wait defers publication until the next input packet,
			// often a full frame later. Allow up to a quarter-frame at 60 Hz.
			const uint64_t waitCapUs =
				frameIntervalUs ? std::clamp<uint64_t>(frameIntervalUs / 4, 250, 4000) : 2000;
			auto waitStart = std::chrono::steady_clock::now();
			while (qhr == S_FALSE) {
				auto elapsedUs = static_cast<uint64_t>(
					std::chrono::duration_cast<std::chrono::microseconds>(
						std::chrono::steady_clock::now() - waitStart)
						.count());
				if (elapsedUs >= waitCapUs) {
					break;
				}
				if (event) {
					const DWORD remaining =
						static_cast<DWORD>((waitCapUs - elapsedUs + 999) / 1000);
					WaitForSingleObject(event, remaining);
				} else {
					Sleep(1);
				}
				qhr = devCtx->GetData(eventQuery_[slot], nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH);
			}
		}
		if (FAILED(qhr)) {
			return ZeroCopyStatus::Failed;
		}
		if (qhr == S_FALSE) {
			gpuReady = false;
		}
	}

	GpuSharedFrame curFrame;
	curFrame.sharedHandle = sharedHandles_[slot];
	curFrame.slotIndex = slot;
	curFrame.generation = generation_;
	curFrame.width = contentWidth;
	curFrame.height = contentHeight;
	curFrame.hdrScrgb = outputHdrScrgb_;
	curFrame.timestampNs = timestampNs;

	nextSlot_ = (slot + 1) % kSharedSlotCount;

	if (!pending_.submit(curFrame)) {
		return ZeroCopyStatus::Failed;
	}
	// Check the older queries AFTER the wait above. Checking only before
	// submission lets a later blit overtake one completed during this wait.
	return collect(slot, gpuReady);
}

#ifdef MOONLIGHT_WITH_FFMPEG
ZeroCopyStatus D3D11ZeroCopy::processFrame(AVBufferRef *hwDeviceCtxRef, AVFrame *hwFrame, bool hdrHint, uint8_t csHint,
					   uint64_t timestampNs, uint64_t frameIntervalUs, D3D11FrameQueue::Batch &out)
{
	out.count = 0;
	if (!hwDeviceCtxRef || !hwFrame || hwFrame->format != AV_PIX_FMT_D3D11 || !hwFrame->data[0]) {
		return ZeroCopyStatus::Failed;
	}

	auto *avHwDev = reinterpret_cast<AVHWDeviceContext *>(hwDeviceCtxRef->data);
	if (!avHwDev || avHwDev->type != AV_HWDEVICE_TYPE_D3D11VA || !avHwDev->hwctx) {
		return ZeroCopyStatus::Failed;
	}

	auto *d3d11Ctx = static_cast<AVD3D11VADeviceContext *>(avHwDev->hwctx);
	if (!d3d11Ctx->device || !d3d11Ctx->device_context || !d3d11Ctx->video_device || !d3d11Ctx->video_context) {
		return ZeroCopyStatus::Failed;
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
	ZeroCopyStatus status = processRawTexture(d3d11Ctx->device, d3d11Ctx->device_context, d3d11Ctx->video_device,
						  d3d11Ctx->video_context, srcTex, srcSlice,
						  static_cast<uint32_t>(hwFrame->width),
						  static_cast<uint32_t>(hwFrame->height), isHdr, fullRange, cs,
						  timestampNs, out, frameIntervalUs);
	if (d3d11Ctx->unlock) {
		d3d11Ctx->unlock(d3d11Ctx->lock_ctx);
	}
	return status;
}
#endif

} // namespace moonlight_obs

#endif // _WIN32
