/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 moonlight-obs contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "moonlight-source.hpp"
#include "config/plugin-config.hpp"
#include "network/host-discovery.hpp"
#include "network/nv-http.hpp"
#include "plugin-support.h"
#include "stream/d3d11-zerocopy.hpp"
#include "stream/session-supervisor.hpp"
#include "ui/settings-dialog.hpp"

#include <graphics/graphics.h>
#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/platform.h>

#include <QMainWindow>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <d3d11.h>
#include <dxgi.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace moonlight_obs {

namespace {

// Property keys
constexpr const char *kPropHostUuid = "host_uuid";
constexpr const char *kPropManageHosts = "manage_hosts_btn";
constexpr const char *kPropAppId = "app_id";
constexpr const char *kPropRefreshApps = "refresh_apps_btn";

constexpr const char *kPropVideoGroup = "video_group";
constexpr const char *kPropResolution = "resolution_preset";
constexpr const char *kPropCustomWidth = "custom_width";
constexpr const char *kPropCustomHeight = "custom_height";
constexpr const char *kPropFps = "fps_preset";
constexpr const char *kPropBitrateMbps = "bitrate_mbps";
constexpr const char *kPropCodec = "video_codec";
constexpr const char *kPropHdr = "enable_hdr";
constexpr const char *kPropYuv444 = "enable_yuv444";
constexpr const char *kPropColorRange = "color_range";
constexpr const char *kPropHwDecode = "hw_decode";
constexpr const char *kPropBlackBarMode = "black_bar_mode";

enum class BlackBarMode {
	Off = 0,
	AutoCrop = 1,        // Auto-detect symmetric black bars, crop & report active dimensions (matches OBS Stretch to Screen)
	AutoCropStretch = 2, // Auto-detect symmetric black bars, crop & stretch edge-to-edge automatically
	Crop4x3 = 3,         // Deterministic 4:3 pillarbox crop & report active 4:3 dimensions
	Stretch4x3 = 4,      // Deterministic 4:3 pillarbox crop & stretch to full frame
	Stretch5x4 = 5,      // Deterministic 5:4 pillarbox crop & stretch to full frame
	Stretch16x10 = 6,    // Deterministic 16:10 pillarbox crop & stretch to full frame
};

constexpr const char *kPropAudioGroup = "audio_group";
constexpr const char *kPropAudioChannels = "audio_channels";
constexpr const char *kPropLocalAudio = "local_audio_play_mode";

constexpr const char *kPropConnGroup = "connection_group";
constexpr const char *kPropLatencyMode = "latency_mode";
constexpr const char *kPropHiddenBehavior = "hidden_behavior";
constexpr const char *kPropDisconnectPolicy = "disconnect_policy";
constexpr const char *kPropResumePolicy = "resume_policy";
constexpr const char *kPropStatus = "connection_status";
constexpr const char *kPropRefreshStats = "refresh_stats_btn";
constexpr const char *kPropReconnect = "reconnect_btn";
constexpr const char *kPropWakeHost = "wake_host_btn";

// Resolution presets
constexpr const char *kResMatchObs = "match_obs";
constexpr const char *kRes1080p = "1920x1080";
constexpr const char *kRes1440p = "2560x1440";
constexpr const char *kRes4k = "3840x2160";
constexpr const char *kResCustom = "custom";

uint64_t steadyNowNs()
{
	return static_cast<uint64_t>(
		std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
			.count());
}

std::string pickDefaultPairedHostUuid()
{
	auto hosts = PluginConfig::instance().hosts();
	if (hosts.empty()) {
		return {};
	}
	// Prefer a host that is not known to have been unpaired on the Gaming PC
	for (const auto &h : hosts) {
		auto live = HostDiscovery::instance().findByUuid(h.uuid);
		std::string displayIp = !h.manualAddress.empty() ? h.manualAddress : h.address;
		if (live && !live->paired && live->address == displayIp) {
			continue;
		}
		return h.uuid;
	}
	return hosts.front().uuid;
}

speaker_layout toObsSpeakerLayout(int channelCount)
{
	switch (channelCount) {
	case 1:
		return SPEAKERS_MONO;
	case 6:
		return SPEAKERS_5POINT1;
	case 8:
		return SPEAKERS_7POINT1;
	case 2:
	default:
		return SPEAKERS_STEREO;
	}
}

void resolveObsCanvasDefaults(int &outW, int &outH, int &outFps, int &outFpsX100, uint64_t &outIntervalNs)
{
	obs_video_info ovi = {};
	if (obs_get_video_info(&ovi)) {
		outW = ovi.base_width > 0 ? static_cast<int>(ovi.base_width) : 1920;
		outH = ovi.base_height > 0 ? static_cast<int>(ovi.base_height) : 1080;
		if (ovi.fps_den > 0 && ovi.fps_num > 0) {
			outFps = static_cast<int>((ovi.fps_num + ovi.fps_den / 2) / ovi.fps_den);
			outFpsX100 = static_cast<int>((static_cast<uint64_t>(ovi.fps_num) * 100ULL + ovi.fps_den / 2) /
						      ovi.fps_den);
			outIntervalNs = (1000000000ULL * static_cast<uint64_t>(ovi.fps_den)) /
					static_cast<uint64_t>(ovi.fps_num);
		} else {
			outFps = 60;
			outFpsX100 = 6000;
			outIntervalNs = 16666667ULL;
		}
	} else {
		outW = 1920;
		outH = 1080;
		outFps = 60;
		outFpsX100 = 6000;
		outIntervalNs = 16666667ULL;
	}
}

#ifdef _WIN32
// Finds the exact DXGI adapter index matching OBS Studio's active D3D11 device so FFmpeg D3D11VA
// decodes on the exact same GPU as OBS (fixes silent zero-copy failures on dual-GPU laptops/desktops!).
int detectObsD3D11AdapterIndex()
{
	auto *obsDev = static_cast<ID3D11Device *>(gs_get_device_obj());
	if (!obsDev) {
		return -1;
	}
	IDXGIDevice *dxgiDev = nullptr;
	if (FAILED(obsDev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void **>(&dxgiDev))) || !dxgiDev) {
		return -1;
	}
	IDXGIAdapter *obsAdapter = nullptr;
	HRESULT hr = dxgiDev->GetAdapter(&obsAdapter);
	dxgiDev->Release();
	if (FAILED(hr) || !obsAdapter) {
		return -1;
	}
	DXGI_ADAPTER_DESC obsDesc = {};
	hr = obsAdapter->GetDesc(&obsDesc);
	obsAdapter->Release();
	if (FAILED(hr)) {
		return -1;
	}

	int foundIdx = -1;
	IDXGIFactory1 *factory = nullptr;
	if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&factory))) && factory) {
		IDXGIAdapter1 *ad = nullptr;
		for (UINT i = 0; factory->EnumAdapters1(i, &ad) != DXGI_ERROR_NOT_FOUND; ++i) {
			DXGI_ADAPTER_DESC1 desc = {};
			if (SUCCEEDED(ad->GetDesc1(&desc))) {
				if (desc.AdapterLuid.LowPart == obsDesc.AdapterLuid.LowPart &&
				    desc.AdapterLuid.HighPart == obsDesc.AdapterLuid.HighPart) {
					foundIdx = static_cast<int>(i);
					ad->Release();
					break;
				}
			}
			ad->Release();
		}
		factory->Release();
	}
	return foundIdx;
}
#endif

class MoonlightSourceContext {
public:
#ifdef _WIN32
	static constexpr uint32_t kGpuSlots = D3D11ZeroCopy::kSharedSlotCount;
#else
	static constexpr uint32_t kGpuSlots = 8;
#endif
	static constexpr size_t kGpuFifoCapacity = 4;
	static constexpr size_t kJitterWindowSize = 60;

	MoonlightSourceContext(obs_data_t *settings, obs_source_t *source) : source_(source)
	{
#ifdef _WIN32
		obs_enter_graphics();
		canUseD3D11ZeroCopy_ = (gs_get_device_type() == GS_DEVICE_DIRECT3D_11);
		if (canUseD3D11ZeroCopy_) {
			obsAdapterIndex_ = detectObsD3D11AdapterIndex();
		}
		obs_leave_graphics();
#endif

		SessionSupervisor::Callbacks cbs;
		cbs.onVideoFrame = [this](const DecodedVideoFrame &dvf) { handleCpuVideoFrame(dvf); };
		if (canUseD3D11ZeroCopy_) {
			cbs.onGpuVideoFrame = [this](const GpuSharedFrame &gf) { handleGpuVideoFrame(gf); };
		}
		cbs.onAudioFrame = [this](const DecodedAudioFrame &daf) { handleAudioFrame(daf); };
		cbs.onClearVideoFrame = [this]() { clearVideoFrame(); };
		cbs.onFlushVideoQueue = [this]() { flushVideoQueue(); };
		cbs.onStatusChanged = [this](const StatusSnapshot &snap) {
			if (snap.state == ConnectionState::Streaming) {
				maybeAutoRefreshAppsAsync();
			}
			if (source_) {
				obs_source_update_properties(source_);
			}
		};
		cbs.onLog = [](const std::string &msg) { obs_log(LOG_INFO, "%s", msg.c_str()); };

		supervisor_ = std::make_unique<SessionSupervisor>(std::move(cbs));
		update(settings);
		supervisor_->start();
	}

	~MoonlightSourceContext()
	{
		alive_->store(false);
		if (supervisor_) {
			supervisor_->stop();
		}
		obs_enter_graphics();
		destroyGpuResources();
		obs_leave_graphics();
	}

	obs_source_t *source() const { return source_; }
	int obsAdapterIndex() const { return obsAdapterIndex_; }

	void update(obs_data_t *settings)
	{
		StreamSettings cfg = parseSettings(settings);
		cfg.preferredAdapterIndex = obsAdapterIndex_;
		lowestLatencyUnbuffered_.store(cfg.lowestLatencyUnbuffered, std::memory_order_relaxed);
		if (cfg.obsFrameIntervalNs > 0) {
			obsFrameIntervalNs_.store(cfg.obsFrameIntervalNs, std::memory_order_relaxed);
		}
		int bbMode = static_cast<int>(obs_data_get_int(settings, kPropBlackBarMode));
		if (bbMode < 0 || bbMode > static_cast<int>(BlackBarMode::Stretch16x10)) {
			bbMode = 0;
		}
		int prevBb = blackBarMode_.exchange(bbMode, std::memory_order_relaxed);
		if (prevBb != bbMode) {
			detectedCropX_.store(0, std::memory_order_relaxed);
			detectedCropY_.store(0, std::memory_order_relaxed);
			resetBlackBarProbe_.store(true, std::memory_order_relaxed);
		}
		{
			std::lock_guard<std::mutex> lock(appsMutex_);
			selectedHostUuid_ = cfg.hostUuid;
		}
		supervisor_->updateSettings(cfg);
	}

	void setVisible(bool visible)
	{
		if (supervisor_) {
			supervisor_->setSourceVisible(visible);
		}
	}

	void reconnect()
	{
		if (supervisor_) {
			supervisor_->requestReconnect();
		}
	}

	uint32_t width() const
	{
		uint32_t w = frameWidth_.load(std::memory_order_relaxed);
		uint32_t h = frameHeight_.load(std::memory_order_relaxed);
		if (w == 0 || h == 0) {
			return w;
		}
		uint32_t cx = 0, cy = 0;
		bool stretch = false;
		computeEffectiveCrop(w, h, cx, cy, stretch);
		if (!stretch && cx * 2 < w) {
			return w - cx * 2;
		}
		return w;
	}

	uint32_t height() const
	{
		uint32_t w = frameWidth_.load(std::memory_order_relaxed);
		uint32_t h = frameHeight_.load(std::memory_order_relaxed);
		if (w == 0 || h == 0) {
			return h;
		}
		uint32_t cx = 0, cy = 0;
		bool stretch = false;
		computeEffectiveCrop(w, h, cx, cy, stretch);
		if (!stretch && cy * 2 < h) {
			return h - cy * 2;
		}
		return h;
	}

	enum gs_color_space getColorSpace(size_t count, const enum gs_color_space *preferredSpaces) const
	{
		bool isHdr = isHdrScrgb_.load(std::memory_order_relaxed);
		enum gs_color_space sourceSpace = isHdr ? GS_CS_709_EXTENDED : GS_CS_SRGB;
		if (!isHdr) {
			// SDR BGRA_UNORM textures render directly into GS_CS_SRGB with exact pixel fidelity
			return GS_CS_SRGB;
		}
		enum gs_color_space space = sourceSpace;
		for (size_t i = 0; i < count; ++i) {
			space = preferredSpaces[i];
			if (preferredSpaces[i] == sourceSpace || preferredSpaces[i] == GS_CS_709_SCRGB) {
				break;
			}
		}
		return space;
	}

	void videoTick(float /*seconds*/)
	{
		const uint64_t tickNs = os_gettime_ns();
		const bool unbuffered = lowestLatencyUnbuffered_.load(std::memory_order_relaxed);
		uint32_t maskToPublish = 0;
		bool shouldPublishMask = false;

		{
			std::lock_guard<std::mutex> lock(frameMutex_);

			// Estimate p95 inter-arrival jitter from rolling 60-sample circular window
			uint64_t p95JitterNs = 0;
			if (jitterCount_ > 0) {
				uint64_t tmp[kJitterWindowSize];
				std::memcpy(tmp, jitterSamplesNs_, jitterCount_ * sizeof(uint64_t));
				size_t p95Idx = (jitterCount_ * 95) / 100;
				if (p95Idx >= jitterCount_) {
					p95Idx = jitterCount_ - 1;
				}
				std::nth_element(tmp, tmp + p95Idx, tmp + jitterCount_);
				p95JitterNs = tmp[p95Idx];
			}

			constexpr uint64_t kMinSmoothDelayNs = 2000000ULL;  // 2 ms
			constexpr uint64_t kMaxSmoothDelayNs = 20000000ULL; // 20 ms
			constexpr uint64_t kMaxUnbufferedDelayNs = 2000000ULL;
			uint64_t targetDelayNs = 0;
			if (renderMode_ != RenderMode::CpuBgra) {
				targetDelayNs = unbuffered ? std::min<uint64_t>(p95JitterNs, kMaxUnbufferedDelayNs)
							   : std::clamp<uint64_t>(p95JitterNs, kMinSmoothDelayNs,
										  kMaxSmoothDelayNs);
			}

			// Slew smoothly so audio presentation timestamps remain monotonic and glitch-free
			constexpr uint64_t kMaxStepUpNs = 500000ULL;   // +0.5 ms/tick
			constexpr uint64_t kMaxStepDownNs = 200000ULL; // -0.2 ms/tick
			if (targetDelayNs > currentAdaptiveDelayNs_) {
				currentAdaptiveDelayNs_ +=
					std::min<uint64_t>(targetDelayNs - currentAdaptiveDelayNs_, kMaxStepUpNs);
			} else if (targetDelayNs < currentAdaptiveDelayNs_) {
				currentAdaptiveDelayNs_ -=
					std::min<uint64_t>(currentAdaptiveDelayNs_ - targetDelayNs, kMaxStepDownNs);
			}
			adaptiveDelayNs_.store(currentAdaptiveDelayNs_, std::memory_order_relaxed);

			if (renderMode_ == RenderMode::GpuZeroCopy && gpuFifoCount_ > 0) {
				uint64_t cutoffNs =
					(tickNs > currentAdaptiveDelayNs_) ? (tickNs - currentAdaptiveDelayNs_) : 0;
				size_t bestOffset = kGpuFifoCapacity;
				for (size_t i = 0; i < gpuFifoCount_; ++i) {
					const auto &entry = gpuFifo_[(gpuFifoHead_ + i) % kGpuFifoCapacity];
					if (entry.arrivalNs <= cutoffNs) {
						bestOffset = i;
					}
				}

				if (bestOffset < gpuFifoCount_) {
					// When host FPS matches OBS FPS (within ~18%) in buffered mode, avoid
					// duplicate+drop micro-judder at the cutoff boundary by advancing one frame
					// when the second eligible frame barely crossed cutoffNs.
					const uint64_t obsIntervalNs =
						obsFrameIntervalNs_.load(std::memory_order_relaxed);
					if (!unbuffered && obsIntervalNs > 0 && emaIntervalNs_ > 0 &&
					    emaIntervalNs_ >= (obsIntervalNs * 85ULL) / 100ULL && gpuFifoCount_ <= 2 &&
					    bestOffset == 1) {
						const auto &newestEligible =
							gpuFifo_[(gpuFifoHead_ + bestOffset) % kGpuFifoCapacity];
						if (cutoffNs >= newestEligible.arrivalNs &&
						    (cutoffNs - newestEligible.arrivalNs) < (obsIntervalNs / 2ULL)) {
							bestOffset = 0;
						}
					}
					// Latch chosen eligible frame and drop any older superseded FIFO frames
					latchedGpuFrame_ = gpuFifo_[(gpuFifoHead_ + bestOffset) % kGpuFifoCapacity];
					hasLatchedGpuFrame_ = true;
					gpuFifoHead_ = (gpuFifoHead_ + bestOffset + 1) % kGpuFifoCapacity;
					gpuFifoCount_ -= (bestOffset + 1);
				} else if (!hasLatchedGpuFrame_) {
					// Initial frame startup: latch newest immediately so video never blanks
					size_t newestIdx = (gpuFifoHead_ + gpuFifoCount_ - 1) % kGpuFifoCapacity;
					latchedGpuFrame_ = gpuFifo_[newestIdx];
					hasLatchedGpuFrame_ = true;
					gpuFifoHead_ = 0;
					gpuFifoCount_ = 0;
				} else if (gpuFifoCount_ >= kGpuFifoCapacity) {
					// FIFO full: advance oldest frame so the queue never stalls or backs up
					latchedGpuFrame_ = gpuFifo_[gpuFifoHead_];
					hasLatchedGpuFrame_ = true;
					gpuFifoHead_ = (gpuFifoHead_ + 1) % kGpuFifoCapacity;
					gpuFifoCount_--;
				}
				maskToPublish = computeReservedSlotMaskLocked();
				shouldPublishMask = true;
			} else if (renderMode_ == RenderMode::CpuBgra && cpuFrameSeq_ != latchedCpuSeq_ &&
				   !cpuBgraBuf_.empty()) {
				latchedCpuBuf_.swap(cpuBgraBuf_);
				latchedCpuW_ = cpuWidth_;
				latchedCpuH_ = cpuHeight_;
				latchedCpuSeq_ = cpuFrameSeq_;
				hasLatchedCpuFrame_ = true;
			}
		}

		if (shouldPublishMask) {
			publishReservedSlotMask(maskToPublish);
		}
	}

	void render()
	{
		if (resetZeroCopyFallback_.exchange(false, std::memory_order_relaxed)) {
			sharedOpenFailures_ = 0;
			zeroCopyFallbackTriggered_ = false;
		}

		RenderMode mode = RenderMode::None;
		uint32_t gpuSlot = 0;
		uint32_t gpuHandle = 0;
		uint64_t gpuGen = 0;
		bool gpuHdr = false;

		uint32_t cpuW = 0;
		uint32_t cpuH = 0;
		uint64_t cpuSeq = 0;
		bool needCpuUpload = false;

		{
			std::lock_guard<std::mutex> lock(frameMutex_);
			if (!hasFrame_) {
				return;
			}
			mode = renderMode_;
			if (mode == RenderMode::GpuZeroCopy) {
				if (!hasLatchedGpuFrame_) {
					return;
				}
				gpuSlot = latchedGpuFrame_.slot;
				gpuHandle = latchedGpuFrame_.handle;
				gpuGen = latchedGpuFrame_.gen;
				gpuHdr = latchedGpuFrame_.hdr;
			} else if (mode == RenderMode::CpuBgra) {
				if (!hasLatchedCpuFrame_) {
					return;
				}
				cpuW = latchedCpuW_;
				cpuH = latchedCpuH_;
				cpuSeq = latchedCpuSeq_;
				if (cpuSeq != uploadedCpuSeq_ && !latchedCpuBuf_.empty()) {
					renderStagingBuf_.swap(latchedCpuBuf_);
					needCpuUpload = true;
				}
			}
		}

		gs_texture_t *texToDraw = nullptr;
		bool drawAsHdrScrgb = false;

		if (mode == RenderMode::GpuZeroCopy && gpuHandle != 0) {
#ifdef _WIN32
			if (openedGpuGen_ != gpuGen) {
				for (uint32_t i = 0; i < kGpuSlots; ++i) {
					if (obsSharedTex_[i]) {
						gs_texture_destroy(obsSharedTex_[i]);
						obsSharedTex_[i] = nullptr;
					}
					openedGpuHandles_[i] = 0;
				}
				openedGpuGen_ = gpuGen;
			}

			if (!obsSharedTex_[gpuSlot] || openedGpuHandles_[gpuSlot] != gpuHandle) {
				if (obsSharedTex_[gpuSlot]) {
					gs_texture_destroy(obsSharedTex_[gpuSlot]);
					obsSharedTex_[gpuSlot] = nullptr;
				}
				obsSharedTex_[gpuSlot] = gs_texture_open_shared(gpuHandle);
				if (obsSharedTex_[gpuSlot]) {
					openedGpuHandles_[gpuSlot] = gpuHandle;
					sharedOpenFailures_ = 0;
				} else {
					openedGpuHandles_[gpuSlot] = 0;
					sharedOpenFailures_++;
					if (sharedOpenFailures_ >= 3 && !zeroCopyFallbackTriggered_) {
						zeroCopyFallbackTriggered_ = true;
						obs_log(LOG_WARNING,
							"D3D11 zero-copy gs_texture_open_shared failed %d consecutive times "
							"(handle=0x%08X); disabling zero-copy and falling back to CPU frames.",
							sharedOpenFailures_, gpuHandle);
						if (supervisor_) {
							supervisor_->setZeroCopyEnabled(false);
						}
					}
				}
			}

			texToDraw = obsSharedTex_[gpuSlot];
			drawAsHdrScrgb = gpuHdr;
#endif
		} else if (mode == RenderMode::CpuBgra && cpuW > 0 && cpuH > 0) {
			if (needCpuUpload) {
				if (!cpuTex_ || cpuTexW_ != cpuW || cpuTexH_ != cpuH) {
					if (cpuTex_) {
						gs_texture_destroy(cpuTex_);
						cpuTex_ = nullptr;
					}
					cpuTex_ = gs_texture_create(cpuW, cpuH, GS_BGRA_UNORM, 1, nullptr, GS_DYNAMIC);
					cpuTexW_ = cpuW;
					cpuTexH_ = cpuH;
				}
				if (cpuTex_) {
					gs_texture_set_image(cpuTex_, renderStagingBuf_.data(), cpuW * 4, false);
					uploadedCpuSeq_ = cpuSeq;
				}
			}
			texToDraw = cpuTex_;
			drawAsHdrScrgb = false;
		}

		if (!texToDraw) {
			return;
		}

		const uint32_t texW = gs_texture_get_width(texToDraw);
		const uint32_t texH = gs_texture_get_height(texToDraw);
		if (texW == 0 || texH == 0) {
			return;
		}

		const auto bbMode = static_cast<BlackBarMode>(blackBarMode_.load(std::memory_order_relaxed));
		if (bbMode == BlackBarMode::AutoCrop || bbMode == BlackBarMode::AutoCropStretch) {
			if (mode == RenderMode::GpuZeroCopy) {
#ifdef _WIN32
				updateBlackBarProbeD3D11(texToDraw, texW, texH, drawAsHdrScrgb);
#endif
			} else if (mode == RenderMode::CpuBgra && !renderStagingBuf_.empty() && cpuW == texW &&
				   cpuH == texH) {
				updateBlackBarProbeCpu(renderStagingBuf_.data(), texW, texH);
			}
		}

		uint32_t cropX = 0, cropY = 0;
		bool stretchToFull = false;
		computeEffectiveCrop(texW, texH, cropX, cropY, stretchToFull);
		const bool useSubregion = (cropX > 0 || cropY > 0) && (cropX * 2 < texW) && (cropY * 2 < texH);
		const uint32_t activeW = useSubregion ? (texW - cropX * 2) : texW;
		const uint32_t activeH = useSubregion ? (texH - cropY * 2) : texH;

		auto drawSprite = [&]() {
			if (!useSubregion) {
				gs_draw_sprite(texToDraw, 0, 0, 0);
				return;
			}
			if (stretchToFull) {
				gs_matrix_push();
				gs_matrix_scale3f(static_cast<float>(texW) / static_cast<float>(activeW),
						  static_cast<float>(texH) / static_cast<float>(activeH), 1.0f);
				gs_draw_sprite_subregion(texToDraw, 0, cropX, cropY, activeW, activeH);
				gs_matrix_pop();
			} else {
				gs_draw_sprite_subregion(texToDraw, 0, cropX, cropY, activeW, activeH);
			}
		};

		const bool prevSrgb = gs_framebuffer_srgb_enabled();
		gs_enable_blending(false);

		gs_effect_t *const opaqueEffect = obs_get_base_effect(OBS_EFFECT_OPAQUE);
		gs_eparam_t *const imageParam = gs_effect_get_param_by_name(opaqueEffect, "image");

		if (drawAsHdrScrgb) {
			// Linear scRGB RGBA16F HDR10 texture: matches OBS win-capture HDR rendering and auto tone-mapping
			gs_enable_framebuffer_srgb(true);
			const char *techName = "Draw";
			float multiplier = 1.0f;
			const enum gs_color_space currentSpace = gs_get_color_space();
			switch (currentSpace) {
			case GS_CS_SRGB:
			case GS_CS_SRGB_16F:
				techName = "DrawMultiplyTonemap";
				multiplier = 80.0f / obs_get_video_sdr_white_level();
				break;
			case GS_CS_709_EXTENDED:
				techName = "DrawMultiply";
				multiplier = 80.0f / obs_get_video_sdr_white_level();
				break;
			case GS_CS_709_SCRGB:
			default:
				techName = "Draw";
				multiplier = 1.0f;
				break;
			}
			gs_effect_set_float(gs_effect_get_param_by_name(opaqueEffect, "multiplier"), multiplier);
			gs_effect_set_texture_srgb(imageParam, texToDraw);
			while (gs_effect_loop(opaqueEffect, techName)) {
				drawSprite();
			}
		} else {
			// Gamma-encoded SDR BGRA_UNORM texture drawn straight into GS_CS_SRGB
			gs_enable_framebuffer_srgb(false);
			gs_effect_set_texture(imageParam, texToDraw);
			while (gs_effect_loop(opaqueEffect, "Draw")) {
				drawSprite();
			}
		}

		gs_enable_blending(true);
		gs_enable_framebuffer_srgb(prevSrgb);
	}

	StatusSnapshot status() const { return supervisor_ ? supervisor_->status() : StatusSnapshot{}; }

	std::string selectedHostUuid() const
	{
		std::lock_guard<std::mutex> lock(appsMutex_);
		return selectedHostUuid_;
	}

	void setSelectedHostUuid(const std::string &uuid)
	{
		std::lock_guard<std::mutex> lock(appsMutex_);
		selectedHostUuid_ = uuid;
	}

	std::vector<NvApp> cachedApps(const std::string &hostUuid) const
	{
		std::lock_guard<std::mutex> lock(appsMutex_);
		if (cachedAppsHostUuid_ == hostUuid) {
			return cachedApps_;
		}
		return {};
	}

	void refreshAppsForHost(const std::string &hostUuid)
	{
		auto hostOpt = PluginConfig::instance().findHostByUuid(hostUuid);
		if (!hostOpt || !hostOpt->isPaired()) {
			return;
		}
		std::string addr = !hostOpt->manualAddress.empty() ? hostOpt->manualAddress : hostOpt->address;
		if (auto live = HostDiscovery::instance().findByUuid(hostUuid)) {
			if (addr.empty()) {
				addr = live->address;
			}
		}
		if (addr.empty()) {
			return;
		}

		NvHttp http(addr, hostOpt->httpPort, hostOpt->httpsPort, hostOpt->serverCertPem,
			    !hostOpt->isNvidiaServerSoftware);
		std::vector<NvApp> apps;
		std::atomic<bool> cancel{false};
		if (http.getAppList(apps, &cancel).ok()) {
			std::lock_guard<std::mutex> lock(appsMutex_);
			cachedAppsHostUuid_ = hostUuid;
			cachedApps_ = std::move(apps);
		}
	}

	void maybeAutoRefreshAppsAsync()
	{
		std::string targetUuid;
		{
			std::lock_guard<std::mutex> lock(appsMutex_);
			targetUuid = selectedHostUuid_;
			if (targetUuid.empty() || (cachedAppsHostUuid_ == targetUuid && !cachedApps_.empty())) {
				return;
			}
		}
		if (appsFetchInFlight_.exchange(true)) {
			return;
		}
		auto alive = alive_;
		std::thread([this, alive, targetUuid]() {
			if (alive->load()) {
				refreshAppsForHost(targetUuid);
				if (alive->load() && source_) {
					obs_source_update_properties(source_);
				}
			}
			if (alive->load()) {
				appsFetchInFlight_.store(false);
			}
		}).detach();
	}

	static StreamSettings parseSettings(obs_data_t *settings)
	{
		StreamSettings cfg;
		const char *hostUuid = obs_data_get_string(settings, kPropHostUuid);
		cfg.hostUuid = hostUuid ? hostUuid : "";
		cfg.appId = static_cast<int>(obs_data_get_int(settings, kPropAppId));

		int obsW = 1920, obsH = 1080, obsFps = 60, obsFpsX100 = 6000;
		uint64_t obsIntervalNs = 16666667ULL;
		resolveObsCanvasDefaults(obsW, obsH, obsFps, obsFpsX100, obsIntervalNs);

		const char *resStr = obs_data_get_string(settings, kPropResolution);
		std::string res = resStr ? resStr : kResMatchObs;
		if (res == kRes1080p) {
			cfg.width = 1920;
			cfg.height = 1080;
		} else if (res == kRes1440p) {
			cfg.width = 2560;
			cfg.height = 1440;
		} else if (res == kRes4k) {
			cfg.width = 3840;
			cfg.height = 2160;
		} else if (res == kResCustom) {
			cfg.width = std::clamp(static_cast<int>(obs_data_get_int(settings, kPropCustomWidth)), 640, 7680);
			cfg.height = std::clamp(static_cast<int>(obs_data_get_int(settings, kPropCustomHeight)), 360, 4320);
		} else {
			cfg.width = obsW;
			cfg.height = obsH;
		}
		cfg.width &= ~1;
		cfg.height &= ~1;

		int fpsVal = static_cast<int>(obs_data_get_int(settings, kPropFps));
		if (fpsVal > 0) {
			cfg.fps = fpsVal;
			cfg.fpsX100 = fpsVal * 100;
		} else {
			cfg.fps = obsFps;
			cfg.fpsX100 = obsFpsX100;
		}
		cfg.obsFrameIntervalNs = obsIntervalNs;

		int mbps = static_cast<int>(obs_data_get_int(settings, kPropBitrateMbps));
		cfg.bitrateKbps = std::clamp(mbps, 5, 500) * 1000;

		cfg.codec = static_cast<CodecPreference>(obs_data_get_int(settings, kPropCodec));
#ifdef _WIN32
		cfg.enableHdr = obs_data_get_bool(settings, kPropHdr);
#else
		cfg.enableHdr = false;
#endif
		cfg.enableYuv444 = obs_data_get_bool(settings, kPropYuv444);
		cfg.fullColorRange = (obs_data_get_int(settings, kPropColorRange) == 1);
		cfg.preferHardwareDecode = obs_data_get_bool(settings, kPropHwDecode);

		cfg.audioMode = static_cast<AudioMode>(obs_data_get_int(settings, kPropAudioChannels));
		cfg.localAudioPlayMode = obs_data_get_bool(settings, kPropLocalAudio);

		cfg.lowestLatencyUnbuffered = (obs_data_get_int(settings, kPropLatencyMode) == 0);
		cfg.hiddenBehavior = static_cast<HiddenBehavior>(obs_data_get_int(settings, kPropHiddenBehavior));
		cfg.disconnectPolicy = static_cast<DisconnectPolicy>(obs_data_get_int(settings, kPropDisconnectPolicy));
		cfg.resumePolicy = static_cast<ResumePolicy>(obs_data_get_int(settings, kPropResumePolicy));
		return cfg;
	}

private:
	enum class RenderMode {
		None = 0,
		GpuZeroCopy,
		CpuBgra,
	};

	void destroyGpuResources()
	{
		for (uint32_t i = 0; i < kGpuSlots; ++i) {
			if (obsSharedTex_[i]) {
				gs_texture_destroy(obsSharedTex_[i]);
				obsSharedTex_[i] = nullptr;
			}
			openedGpuHandles_[i] = 0;
		}
		if (cpuTex_) {
			gs_texture_destroy(cpuTex_);
			cpuTex_ = nullptr;
		}
		cpuTexW_ = 0;
		cpuTexH_ = 0;
#ifdef _WIN32
		releaseBlackBarStaging();
#endif
	}

	void computeEffectiveCrop(uint32_t w, uint32_t h, uint32_t &outCropX, uint32_t &outCropY,
				  bool &outStretch) const
	{
		outCropX = 0;
		outCropY = 0;
		outStretch = false;
		if (w < 64 || h < 64) {
			return;
		}
		auto mode = static_cast<BlackBarMode>(blackBarMode_.load(std::memory_order_relaxed));
		auto aspectCropX = [&](uint32_t num, uint32_t den) {
			uint32_t targetW = static_cast<uint32_t>((static_cast<uint64_t>(h) * num) / den) & ~1u;
			if (targetW >= 64 && targetW + 4 <= w) {
				outCropX = ((w - targetW) / 2) & ~1u;
			}
		};
		switch (mode) {
		case BlackBarMode::AutoCrop:
			outCropX = detectedCropX_.load(std::memory_order_relaxed);
			outCropY = detectedCropY_.load(std::memory_order_relaxed);
			outStretch = false;
			break;
		case BlackBarMode::AutoCropStretch:
			outCropX = detectedCropX_.load(std::memory_order_relaxed);
			outCropY = detectedCropY_.load(std::memory_order_relaxed);
			outStretch = true;
			break;
		case BlackBarMode::Crop4x3:
			aspectCropX(4, 3);
			outStretch = false;
			break;
		case BlackBarMode::Stretch4x3:
			aspectCropX(4, 3);
			outStretch = true;
			break;
		case BlackBarMode::Stretch5x4:
			aspectCropX(5, 4);
			outStretch = true;
			break;
		case BlackBarMode::Stretch16x10:
			aspectCropX(16, 10);
			outStretch = true;
			break;
		case BlackBarMode::Off:
		default:
			break;
		}
		// Clamp defensively against frame dimension changes
		if (outCropX * 2 >= w - 64) {
			outCropX = 0;
		}
		if (outCropY * 2 >= h - 64) {
			outCropY = 0;
		}
	}

	void applyBlackBarSample(uint32_t w, uint32_t h, uint32_t leftBar, uint32_t rightBar, uint32_t topBar,
				 uint32_t bottomBar)
	{
		// Reject all-black frames (loading screens / fades) so active crop stays rock-solid
		if (leftBar >= w / 3 || rightBar >= w / 3 || topBar >= h / 3 || bottomBar >= h / 3) {
			return;
		}

		uint32_t candX = 0;
		uint32_t candY = 0;
		uint32_t diffX = (leftBar > rightBar) ? (leftBar - rightBar) : (rightBar - leftBar);
		uint32_t minX = std::min(leftBar, rightBar);
		if (minX >= 16 && diffX <= 8 && (w - minX * 2) >= w / 2) {
			candX = minX & ~1u;
		}
		uint32_t diffY = (topBar > bottomBar) ? (topBar - bottomBar) : (bottomBar - topBar);
		uint32_t minY = std::min(topBar, bottomBar);
		if (minY >= 16 && diffY <= 8 && (h - minY * 2) >= h / 2) {
			candY = minY & ~1u;
		}

		auto nearVal = [](uint32_t a, uint32_t b) { return (a > b ? a - b : b - a) <= 4; };
		if (nearVal(candX, pendingCropX_) && nearVal(candY, pendingCropY_)) {
			pendingCropStreak_++;
		} else {
			pendingCropX_ = candX;
			pendingCropY_ = candY;
			pendingCropStreak_ = 1;
		}

		// Snap back to full frame quickly (2 probes = ~0.5s); require 3 stable probes (~0.75s) to engage crop
		const int requiredStreak = (candX == 0 && candY == 0) ? 2 : 3;
		if (pendingCropStreak_ >= requiredStreak) {
			detectedCropX_.store(candX, std::memory_order_relaxed);
			detectedCropY_.store(candY, std::memory_order_relaxed);
		}
	}

	static bool isPixelBlackBgra8(const uint8_t *px)
	{
		return px[0] <= 8 && px[1] <= 8 && px[2] <= 8;
	}

	static bool isPixelBlackRgba16f(const uint16_t *px)
	{
		// IEEE 754 half-float magnitude < ~0.01 (0x211E) across R, G, B
		return (px[0] & 0x7FFFu) < 0x211Eu && (px[1] & 0x7FFFu) < 0x211Eu && (px[2] & 0x7FFFu) < 0x211Eu;
	}

	void updateBlackBarProbeCpu(const uint8_t *bgra, uint32_t w, uint32_t h)
	{
		if (resetBlackBarProbe_.exchange(false, std::memory_order_relaxed)) {
			pendingCropX_ = 0;
			pendingCropY_ = 0;
			pendingCropStreak_ = 0;
			lastProbeNs_ = 0;
		}
		const uint64_t nowNs = os_gettime_ns();
		if (lastProbeNs_ != 0 && (nowNs - lastProbeNs_) < 250000000ULL) {
			return;
		}
		lastProbeNs_ = nowNs;

		const uint32_t rows[4] = {h * 20 / 100, h * 40 / 100, h * 60 / 100, h * 80 / 100};
		const uint32_t cols[4] = {w * 20 / 100, w * 40 / 100, w * 60 / 100, w * 80 / 100};
		const size_t stride = static_cast<size_t>(w) * 4;

		uint32_t leftBar = w / 3;
		for (uint32_t x = 0; x < w / 3; ++x) {
			bool anyLit = false;
			for (int r = 0; r < 4; ++r) {
				if (!isPixelBlackBgra8(bgra + static_cast<size_t>(rows[r]) * stride +
						       static_cast<size_t>(x) * 4)) {
					anyLit = true;
					break;
				}
			}
			if (anyLit) {
				leftBar = x;
				break;
			}
		}

		uint32_t rightBar = w / 3;
		for (uint32_t d = 0; d < w / 3; ++d) {
			uint32_t x = w - 1 - d;
			bool anyLit = false;
			for (int r = 0; r < 4; ++r) {
				if (!isPixelBlackBgra8(bgra + static_cast<size_t>(rows[r]) * stride +
						       static_cast<size_t>(x) * 4)) {
					anyLit = true;
					break;
				}
			}
			if (anyLit) {
				rightBar = d;
				break;
			}
		}

		uint32_t topBar = h / 3;
		for (uint32_t y = 0; y < h / 3; ++y) {
			bool anyLit = false;
			for (int c = 0; c < 4; ++c) {
				if (!isPixelBlackBgra8(bgra + static_cast<size_t>(y) * stride +
						       static_cast<size_t>(cols[c]) * 4)) {
					anyLit = true;
					break;
				}
			}
			if (anyLit) {
				topBar = y;
				break;
			}
		}

		uint32_t bottomBar = h / 3;
		for (uint32_t d = 0; d < h / 3; ++d) {
			uint32_t y = h - 1 - d;
			bool anyLit = false;
			for (int c = 0; c < 4; ++c) {
				if (!isPixelBlackBgra8(bgra + static_cast<size_t>(y) * stride +
						       static_cast<size_t>(cols[c]) * 4)) {
					anyLit = true;
					break;
				}
			}
			if (anyLit) {
				bottomBar = d;
				break;
			}
		}

		applyBlackBarSample(w, h, leftBar, rightBar, topBar, bottomBar);
	}

#ifdef _WIN32
	void releaseBlackBarStaging()
	{
		if (probeRowTex_) {
			probeRowTex_->Release();
			probeRowTex_ = nullptr;
		}
		if (probeColTex_) {
			probeColTex_->Release();
			probeColTex_ = nullptr;
		}
		probeW_ = 0;
		probeH_ = 0;
		probeHdr_ = false;
		probeInFlight_ = false;
	}

	void updateBlackBarProbeD3D11(gs_texture_t *tex, uint32_t w, uint32_t h, bool isHdr)
	{
		if (resetBlackBarProbe_.exchange(false, std::memory_order_relaxed)) {
			pendingCropX_ = 0;
			pendingCropY_ = 0;
			pendingCropStreak_ = 0;
			lastProbeNs_ = 0;
			probeInFlight_ = false;
		}

		auto *obsDev = static_cast<ID3D11Device *>(gs_get_device_obj());
		auto *srcTex = static_cast<ID3D11Texture2D *>(gs_texture_get_obj(tex));
		if (!obsDev || !srcTex || w < 64 || h < 64) {
			return;
		}

		ID3D11DeviceContext *ctx = nullptr;
		obsDev->GetImmediateContext(&ctx);
		if (!ctx) {
			return;
		}

		// 1. Harvest previous tiny staging copy non-blocking (D3D11_MAP_FLAG_DO_NOT_WAIT -> zero stall!)
		if (probeInFlight_ && probeRowTex_ && probeColTex_ && probeW_ == w && probeH_ == h &&
		    probeHdr_ == isHdr) {
			D3D11_MAPPED_SUBRESOURCE mapRow = {};
			D3D11_MAPPED_SUBRESOURCE mapCol = {};
			HRESULT hrRow = ctx->Map(probeRowTex_, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapRow);
			if (SUCCEEDED(hrRow)) {
				HRESULT hrCol =
					ctx->Map(probeColTex_, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapCol);
				if (SUCCEEDED(hrCol)) {
					const auto *rowBytes = static_cast<const uint8_t *>(mapRow.pData);
					const auto *colBytes = static_cast<const uint8_t *>(mapCol.pData);
					auto isBlackAt = [&](const uint8_t *base, UINT pitch, uint32_t x, uint32_t y) {
						if (isHdr) {
							return isPixelBlackRgba16f(reinterpret_cast<const uint16_t *>(
								base + static_cast<size_t>(y) * pitch +
								static_cast<size_t>(x) * 8));
						}
						return isPixelBlackBgra8(base + static_cast<size_t>(y) * pitch +
									 static_cast<size_t>(x) * 4);
					};

					uint32_t leftBar = w / 3;
					for (uint32_t x = 0; x < w / 3; ++x) {
						bool lit = false;
						for (uint32_t r = 0; r < 4; ++r) {
							if (!isBlackAt(rowBytes, mapRow.RowPitch, x, r)) {
								lit = true;
								break;
							}
						}
						if (lit) {
							leftBar = x;
							break;
						}
					}

					uint32_t rightBar = w / 3;
					for (uint32_t d = 0; d < w / 3; ++d) {
						uint32_t x = w - 1 - d;
						bool lit = false;
						for (uint32_t r = 0; r < 4; ++r) {
							if (!isBlackAt(rowBytes, mapRow.RowPitch, x, r)) {
								lit = true;
								break;
							}
						}
						if (lit) {
							rightBar = d;
							break;
						}
					}

					uint32_t topBar = h / 3;
					for (uint32_t y = 0; y < h / 3; ++y) {
						bool lit = false;
						for (uint32_t c = 0; c < 4; ++c) {
							if (!isBlackAt(colBytes, mapCol.RowPitch, c, y)) {
								lit = true;
								break;
							}
						}
						if (lit) {
							topBar = y;
							break;
						}
					}

					uint32_t bottomBar = h / 3;
					for (uint32_t d = 0; d < h / 3; ++d) {
						uint32_t y = h - 1 - d;
						bool lit = false;
						for (uint32_t c = 0; c < 4; ++c) {
							if (!isBlackAt(colBytes, mapCol.RowPitch, c, y)) {
								lit = true;
								break;
							}
						}
						if (lit) {
							bottomBar = d;
							break;
						}
					}

					ctx->Unmap(probeColTex_, 0);
					ctx->Unmap(probeRowTex_, 0);
					probeInFlight_ = false;
					applyBlackBarSample(w, h, leftBar, rightBar, topBar, bottomBar);
				} else {
					ctx->Unmap(probeRowTex_, 0);
				}
			}
		}

		// 2. Schedule next tiny 4-strip copy at most every 250ms (47 KB total, never full frame!)
		const uint64_t nowNs = os_gettime_ns();
		if (probeInFlight_ || (lastProbeNs_ != 0 && (nowNs - lastProbeNs_) < 250000000ULL)) {
			ctx->Release();
			return;
		}

		if (!probeRowTex_ || !probeColTex_ || probeW_ != w || probeH_ != h || probeHdr_ != isHdr) {
			releaseBlackBarStaging();
			DXGI_FORMAT fmt = isHdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
			D3D11_TEXTURE2D_DESC td = {};
			td.MipLevels = 1;
			td.ArraySize = 1;
			td.Format = fmt;
			td.SampleDesc.Count = 1;
			td.Usage = D3D11_USAGE_STAGING;
			td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

			td.Width = w;
			td.Height = 4;
			if (FAILED(obsDev->CreateTexture2D(&td, nullptr, &probeRowTex_)) || !probeRowTex_) {
				releaseBlackBarStaging();
				ctx->Release();
				return;
			}

			td.Width = 4;
			td.Height = h;
			if (FAILED(obsDev->CreateTexture2D(&td, nullptr, &probeColTex_)) || !probeColTex_) {
				releaseBlackBarStaging();
				ctx->Release();
				return;
			}
			probeW_ = w;
			probeH_ = h;
			probeHdr_ = isHdr;
		}

		const uint32_t rows[4] = {h * 20 / 100, h * 40 / 100, h * 60 / 100, h * 80 / 100};
		const uint32_t cols[4] = {w * 20 / 100, w * 40 / 100, w * 60 / 100, w * 80 / 100};
		for (uint32_t i = 0; i < 4; ++i) {
			D3D11_BOX rowBox = {0, rows[i], 0, w, rows[i] + 1, 1};
			ctx->CopySubresourceRegion(probeRowTex_, 0, 0, i, 0, srcTex, 0, &rowBox);
			D3D11_BOX colBox = {cols[i], 0, 0, cols[i] + 1, h, 1};
			ctx->CopySubresourceRegion(probeColTex_, 0, i, 0, 0, srcTex, 0, &colBox);
		}
		probeInFlight_ = true;
		lastProbeNs_ = nowNs;
		ctx->Release();
	}
#endif

	struct QueuedGpuFrame {
		uint32_t slot = 0;
		uint32_t handle = 0;
		uint64_t gen = 0;
		bool hdr = false;
		uint64_t arrivalNs = 0;
	};

	uint32_t computeReservedSlotMaskLocked() const
	{
		uint32_t mask = 0;
		if (hasLatchedGpuFrame_ && renderMode_ == RenderMode::GpuZeroCopy) {
			mask |= (1u << (latchedGpuFrame_.slot % kGpuSlots));
		}
		for (size_t i = 0; i < gpuFifoCount_; ++i) {
			const auto &entry = gpuFifo_[(gpuFifoHead_ + i) % kGpuFifoCapacity];
			mask |= (1u << (entry.slot % kGpuSlots));
		}
		return mask;
	}

	void publishReservedSlotMask(uint32_t mask)
	{
		uint32_t prev = lastPublishedSlotMask_.exchange(mask, std::memory_order_acq_rel);
		if (prev != mask && supervisor_) {
			supervisor_->setReservedSlotMask(mask);
		}
	}

	void clearVideoFrame()
	{
		const uint64_t baseDelayNs =
			lowestLatencyUnbuffered_.load(std::memory_order_relaxed) ? 0ULL : 2000000ULL;
		{
			std::lock_guard<std::mutex> lock(frameMutex_);
			hasFrame_ = false;
			gpuFifoHead_ = 0;
			gpuFifoCount_ = 0;
			hasLatchedGpuFrame_ = false;
			lastGpuGen_ = 0;
			hasLatchedCpuFrame_ = false;
			lastGpuArrivalNs_ = 0;
			emaIntervalNs_ = 0;
			jitterWriteIdx_ = 0;
			jitterCount_ = 0;
			currentAdaptiveDelayNs_ = baseDelayNs;
		}
		adaptiveDelayNs_.store(baseDelayNs, std::memory_order_relaxed);
		resetZeroCopyFallback_.store(true, std::memory_order_relaxed);
		publishReservedSlotMask(0);
	}

	void flushVideoQueue()
	{
		const uint64_t baseDelayNs =
			lowestLatencyUnbuffered_.load(std::memory_order_relaxed) ? 0ULL : 2000000ULL;
		uint32_t maskToPublish = 0;
		{
			std::lock_guard<std::mutex> lock(frameMutex_);
			gpuFifoHead_ = 0;
			gpuFifoCount_ = 0;
			lastGpuArrivalNs_ = 0;
			emaIntervalNs_ = 0;
			jitterWriteIdx_ = 0;
			jitterCount_ = 0;
			currentAdaptiveDelayNs_ = baseDelayNs;
			maskToPublish = computeReservedSlotMaskLocked();
		}
		adaptiveDelayNs_.store(baseDelayNs, std::memory_order_relaxed);
		publishReservedSlotMask(maskToPublish);
	}

	void handleGpuVideoFrame(const GpuSharedFrame &gf)
	{
		// Map the decoder's steady_clock blt-submit timestamp onto OBS's clock via bounded age subtraction
		// so deferred D3D11 zero-copy frames preserve their true arrival time instead of getting stamped
		// back-to-back with the next frame.
		const uint64_t nowObsNs = os_gettime_ns();
		uint64_t arrivalNs = nowObsNs;
		if (gf.timestampNs > 0) {
			const uint64_t nowSteadyNs = steadyNowNs();
			if (nowSteadyNs >= gf.timestampNs) {
				const uint64_t ageNs = nowSteadyNs - gf.timestampNs;
				constexpr uint64_t kMaxFrameAgeNs = 200000000ULL; // 200 ms safety clamp
				if (ageNs <= kMaxFrameAgeNs && nowObsNs > ageNs) {
					arrivalNs = nowObsNs - ageNs;
				}
			}
		}
		bool firstGpuFrame = false;
		uint32_t maskToPublish = 0;
		{
			std::lock_guard<std::mutex> lock(frameMutex_);
			firstGpuFrame = !loggedActivePipeline_;
			loggedActivePipeline_ = true;

			if (lastGpuGen_ != 0 && gf.generation != lastGpuGen_) {
				gpuFifoHead_ = 0;
				gpuFifoCount_ = 0;
				hasLatchedGpuFrame_ = false;
			}
			lastGpuGen_ = gf.generation;

			if (lastGpuArrivalNs_ > 0 && arrivalNs > lastGpuArrivalNs_) {
				uint64_t deltaNs = arrivalNs - lastGpuArrivalNs_;
				// Ignore idle desktop pauses (>100ms) and burst duplicates (<0.5ms)
				if (deltaNs >= 500000ULL && deltaNs <= 100000000ULL) {
					if (emaIntervalNs_ == 0) {
						emaIntervalNs_ = deltaNs;
					} else {
						emaIntervalNs_ = (emaIntervalNs_ * 15ULL + deltaNs) / 16ULL;
					}
					uint64_t jitterNs = (deltaNs > emaIntervalNs_) ? (deltaNs - emaIntervalNs_)
										       : (emaIntervalNs_ - deltaNs);
					jitterSamplesNs_[jitterWriteIdx_] = jitterNs;
					jitterWriteIdx_ = (jitterWriteIdx_ + 1) % kJitterWindowSize;
					if (jitterCount_ < kJitterWindowSize) {
						jitterCount_++;
					}
				}
			}
			if (arrivalNs > lastGpuArrivalNs_) {
				lastGpuArrivalNs_ = arrivalNs;
			}

			QueuedGpuFrame qf;
			qf.slot = gf.slotIndex % kGpuSlots;
			qf.handle = gf.sharedHandle;
			qf.gen = gf.generation;
			qf.hdr = gf.hdrScrgb;
			qf.arrivalNs = arrivalNs;

			if (gpuFifoCount_ == kGpuFifoCapacity) {
				gpuFifoHead_ = (gpuFifoHead_ + 1) % kGpuFifoCapacity;
				gpuFifoCount_--;
			}
			gpuFifo_[(gpuFifoHead_ + gpuFifoCount_) % kGpuFifoCapacity] = qf;
			gpuFifoCount_++;

			renderMode_ = RenderMode::GpuZeroCopy;
			hasFrame_ = true;
			maskToPublish = computeReservedSlotMaskLocked();
		}
		publishReservedSlotMask(maskToPublish);
		frameWidth_.store(gf.width, std::memory_order_relaxed);
		frameHeight_.store(gf.height, std::memory_order_relaxed);
		isHdrScrgb_.store(gf.hdrScrgb, std::memory_order_relaxed);
		if (firstGpuFrame) {
			obs_log(LOG_INFO, "Video pipeline active: %ux%u [D3D11VA Zero-Copy%s]", gf.width, gf.height,
				gf.hdrScrgb ? " HDR scRGB" : "");
		}
	}

	void handleCpuVideoFrame(const DecodedVideoFrame &dvf)
	{
		if (dvf.format != DecodedPixelFormat::BGRA || !dvf.data[0] || dvf.width == 0 || dvf.height == 0) {
			return;
		}

		// Copy into dedicated decode-side back buffer OUTSIDE frameMutex_ so OBS graphics thread never blocks!
		const size_t rowBytes = static_cast<size_t>(dvf.width) * 4;
		const size_t totalBytes = rowBytes * dvf.height;
		if (cpuBackBuf_.size() != totalBytes) {
			cpuBackBuf_.resize(totalBytes);
		}
		const uint32_t srcStride = dvf.linesize[0];
		if (srcStride == rowBytes) {
			std::memcpy(cpuBackBuf_.data(), dvf.data[0], totalBytes);
		} else {
			for (uint32_t y = 0; y < dvf.height; ++y) {
				std::memcpy(cpuBackBuf_.data() + y * rowBytes,
					    dvf.data[0] + static_cast<size_t>(y) * srcStride, rowBytes);
			}
		}

		bool firstCpuFrame = false;
		bool clearGpuMask = false;
		{
			std::lock_guard<std::mutex> lock(frameMutex_);
			firstCpuFrame = !loggedActivePipeline_;
			loggedActivePipeline_ = true;
			cpuBgraBuf_.swap(cpuBackBuf_);
			cpuWidth_ = dvf.width;
			cpuHeight_ = dvf.height;
			cpuFrameSeq_++;
			if (renderMode_ != RenderMode::CpuBgra) {
				gpuFifoHead_ = 0;
				gpuFifoCount_ = 0;
				hasLatchedGpuFrame_ = false;
				lastGpuArrivalNs_ = 0;
				emaIntervalNs_ = 0;
				jitterWriteIdx_ = 0;
				jitterCount_ = 0;
				clearGpuMask = true;
			}
			renderMode_ = RenderMode::CpuBgra;
			hasFrame_ = true;
		}
		if (clearGpuMask) {
			publishReservedSlotMask(0);
		}
		frameWidth_.store(dvf.width, std::memory_order_relaxed);
		frameHeight_.store(dvf.height, std::memory_order_relaxed);
		isHdrScrgb_.store(false, std::memory_order_relaxed);
		if (firstCpuFrame) {
			obs_log(LOG_INFO, "Video pipeline active: %ux%u [CPU BGRA Fallback]", dvf.width, dvf.height);
		}
	}

	void handleAudioFrame(const DecodedAudioFrame &daf)
	{
		obs_source_audio audio = {};
		audio.frames = daf.frames;
		audio.samples_per_sec = daf.sampleRate;
		audio.format = AUDIO_FORMAT_FLOAT_PLANAR;
		audio.speakers = toObsSpeakerLayout(daf.channelCount);
		// Delay audio presentation timestamp by the same adaptive pacing delay applied to video frames
		uint64_t ts = os_gettime_ns() + adaptiveDelayNs_.load(std::memory_order_relaxed);
		if (ts <= lastAudioTimestampNs_) {
			ts = lastAudioTimestampNs_ + 1;
		}
		lastAudioTimestampNs_ = ts;
		audio.timestamp = ts;

		int planes = std::min(daf.channelCount, MAX_AV_PLANES);
		for (int i = 0; i < planes; ++i) {
			audio.data[i] = daf.planes[i];
		}

		obs_source_output_audio(source_, &audio);
	}

	obs_source_t *source_ = nullptr;
	bool canUseD3D11ZeroCopy_ = false;
	int obsAdapterIndex_ = -1;
	std::unique_ptr<SessionSupervisor> supervisor_;

	// Shared state between decode thread and OBS video/graphics thread
	mutable std::mutex frameMutex_;
	bool hasFrame_ = false;
	bool loggedActivePipeline_ = false;
	RenderMode renderMode_ = RenderMode::None;

	QueuedGpuFrame gpuFifo_[kGpuFifoCapacity] = {};
	size_t gpuFifoHead_ = 0;
	size_t gpuFifoCount_ = 0;
	QueuedGpuFrame latchedGpuFrame_ = {};
	bool hasLatchedGpuFrame_ = false;
	uint64_t lastGpuGen_ = 0;

	uint64_t jitterSamplesNs_[kJitterWindowSize] = {};
	size_t jitterWriteIdx_ = 0;
	size_t jitterCount_ = 0;
	uint64_t lastGpuArrivalNs_ = 0;
	uint64_t emaIntervalNs_ = 0;
	uint64_t currentAdaptiveDelayNs_ = 2000000ULL;
	std::atomic<uint64_t> adaptiveDelayNs_{2000000ULL};
	std::atomic<uint64_t> obsFrameIntervalNs_{16666667ULL};
	std::atomic<bool> lowestLatencyUnbuffered_{false};
	std::atomic<uint32_t> lastPublishedSlotMask_{0};
	uint64_t lastAudioTimestampNs_ = 0;

	// Decode-thread-only staging buffer swapped O(1) into cpuBgraBuf_ under frameMutex_
	std::vector<uint8_t> cpuBackBuf_;
	std::vector<uint8_t> cpuBgraBuf_;
	uint32_t cpuWidth_ = 0;
	uint32_t cpuHeight_ = 0;
	uint64_t cpuFrameSeq_ = 0;

	std::vector<uint8_t> latchedCpuBuf_;
	uint32_t latchedCpuW_ = 0;
	uint32_t latchedCpuH_ = 0;
	uint64_t latchedCpuSeq_ = 0;
	bool hasLatchedCpuFrame_ = false;

	std::atomic<uint32_t> frameWidth_{0};
	std::atomic<uint32_t> frameHeight_{0};
	std::atomic<bool> isHdrScrgb_{false};
	std::atomic<bool> resetZeroCopyFallback_{false};
	std::atomic<int> blackBarMode_{0};
	std::atomic<uint32_t> detectedCropX_{0};
	std::atomic<uint32_t> detectedCropY_{0};
	std::atomic<bool> resetBlackBarProbe_{false};

	// Owned exclusively by OBS graphics thread
	gs_texture_t *obsSharedTex_[kGpuSlots] = {};
	uint32_t openedGpuHandles_[kGpuSlots] = {};
	uint64_t openedGpuGen_ = 0;
	int sharedOpenFailures_ = 0;
	bool zeroCopyFallbackTriggered_ = false;
#ifdef _WIN32
	ID3D11Texture2D *probeRowTex_ = nullptr;
	ID3D11Texture2D *probeColTex_ = nullptr;
	uint32_t probeW_ = 0;
	uint32_t probeH_ = 0;
	bool probeHdr_ = false;
	bool probeInFlight_ = false;
#endif
	uint64_t lastProbeNs_ = 0;
	uint32_t pendingCropX_ = 0;
	uint32_t pendingCropY_ = 0;
	int pendingCropStreak_ = 0;

	gs_texture_t *cpuTex_ = nullptr;
	uint32_t cpuTexW_ = 0;
	uint32_t cpuTexH_ = 0;
	uint64_t uploadedCpuSeq_ = 0;
	std::vector<uint8_t> renderStagingBuf_;

	std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
	std::atomic<bool> appsFetchInFlight_{false};

	mutable std::mutex appsMutex_;
	std::string selectedHostUuid_;
	std::string cachedAppsHostUuid_;
	std::vector<NvApp> cachedApps_;
};

// --- OBS property callbacks ---

void populateHostList(obs_property_t *hostProp)
{
	obs_property_list_clear(hostProp);
	obs_property_list_add_string(hostProp, obs_module_text("Prop.HostNone"), "");
	for (const auto &h : PluginConfig::instance().hosts()) {
		std::string label = h.name.empty() ? h.address : (h.name + " (" + h.address + ")");
		obs_property_list_add_string(hostProp, label.c_str(), h.uuid.c_str());
	}
}

void populateAppList(obs_property_t *appProp, MoonlightSourceContext *ctx, const std::string &hostUuid)
{
	obs_property_list_clear(appProp);
	obs_property_list_add_int(appProp, obs_module_text("Prop.AppDesktop"), 0);
	if (ctx && !hostUuid.empty()) {
		for (const auto &a : ctx->cachedApps(hostUuid)) {
			obs_property_list_add_int(appProp, a.name.c_str(), a.id);
		}
	}
}

bool onHostSelectionChanged(void *data, obs_properties_t *props, obs_property_t * /*prop*/, obs_data_t *settings)
{
	auto *ctx = static_cast<MoonlightSourceContext *>(data);
	const char *uuid = obs_data_get_string(settings, kPropHostUuid);
	std::string hostUuid = uuid ? uuid : "";
	if (ctx) {
		ctx->setSelectedHostUuid(hostUuid);
	}
	if (obs_property_t *appProp = obs_properties_get(props, kPropAppId)) {
		populateAppList(appProp, ctx, hostUuid);
	}
	return true;
}

bool onResolutionChanged(obs_properties_t *props, obs_property_t * /*prop*/, obs_data_t *settings)
{
	const char *res = obs_data_get_string(settings, kPropResolution);
	bool custom = (res && std::strcmp(res, kResCustom) == 0);
	if (auto *p = obs_properties_get(props, kPropCustomWidth)) {
		obs_property_set_visible(p, custom);
	}
	if (auto *p = obs_properties_get(props, kPropCustomHeight)) {
		obs_property_set_visible(p, custom);
	}
	return true;
}

bool onManageHostsClicked(obs_properties_t *props, obs_property_t * /*prop*/, void *data)
{
	openSettingsDialog();
	auto *ctx = static_cast<MoonlightSourceContext *>(data);
	if (obs_property_t *hostProp = obs_properties_get(props, kPropHostUuid)) {
		populateHostList(hostProp);
	}
	// If no host was selected yet and the user just paired one, auto-select it immediately!
	if (ctx && ctx->selectedHostUuid().empty() && ctx->source()) {
		const std::string newUuid = pickDefaultPairedHostUuid();
		if (!newUuid.empty()) {
			obs_data_t *s = obs_source_get_settings(ctx->source());
			if (s) {
				obs_data_set_string(s, kPropHostUuid, newUuid.c_str());
				obs_source_update(ctx->source(), s);
				obs_data_release(s);
			}
			ctx->setSelectedHostUuid(newUuid);
			if (obs_property_t *appProp = obs_properties_get(props, kPropAppId)) {
				populateAppList(appProp, ctx, newUuid);
			}
		}
	}
	return true;
}

bool onRefreshAppsClicked(obs_properties_t *props, obs_property_t * /*prop*/, void *data)
{
	auto *ctx = static_cast<MoonlightSourceContext *>(data);
	if (!ctx) {
		return false;
	}
	if (obs_property_t *hostProp = obs_properties_get(props, kPropHostUuid)) {
		populateHostList(hostProp);
	}
	std::string targetUuid = ctx->selectedHostUuid();
	if (targetUuid.empty()) {
		targetUuid = pickDefaultPairedHostUuid();
	}
	if (!targetUuid.empty()) {
		ctx->refreshAppsForHost(targetUuid);
		if (obs_property_t *appProp = obs_properties_get(props, kPropAppId)) {
			populateAppList(appProp, ctx, targetUuid);
		}
	}
	return true;
}

// OBS renders OBS_TEXT_INFO descriptions through a Qt label that auto-detects rich text. Status messages can
// embed host-supplied strings (hostname, error text), so strip anything that could form HTML markup.
std::string plainStatusText(const std::string &msg)
{
	std::string out;
	out.reserve(msg.size());
	for (unsigned char c : msg) {
		if (c == '<' || c == '>' || c == '&' || c < 0x20 || c == 0x7F) {
			continue;
		}
		out.push_back(static_cast<char>(c));
	}
	return out;
}

bool onRefreshStatsClicked(obs_properties_t *props, obs_property_t * /*prop*/, void *data)
{
	auto *ctx = static_cast<MoonlightSourceContext *>(data);
	if (ctx) {
		if (obs_property_t *stProp = obs_properties_get(props, kPropStatus)) {
			obs_property_set_description(stProp, plainStatusText(ctx->status().message).c_str());
		}
	}
	return true;
}

bool onReconnectClicked(obs_properties_t *props, obs_property_t * /*prop*/, void *data)
{
	auto *ctx = static_cast<MoonlightSourceContext *>(data);
	if (ctx) {
		ctx->reconnect();
		if (obs_property_t *stProp = obs_properties_get(props, kPropStatus)) {
			obs_property_set_description(stProp, plainStatusText(ctx->status().message).c_str());
		}
	}
	return true;
}

bool onWakeHostClicked(obs_properties_t * /*props*/, obs_property_t * /*prop*/, void *data)
{
	auto *ctx = static_cast<MoonlightSourceContext *>(data);
	std::string targetUuid = ctx ? ctx->selectedHostUuid() : "";
	if (!targetUuid.empty()) {
		if (auto h = PluginConfig::instance().findHostByUuid(targetUuid)) {
			if (!h->macAddress.empty()) {
				HostDiscovery::sendWakeOnLan(h->macAddress, h->address, h->httpPort);
				return false;
			}
		}
	}
	for (const auto &h : PluginConfig::instance().hosts()) {
		if (!h.macAddress.empty()) {
			HostDiscovery::sendWakeOnLan(h.macAddress, h.address, h.httpPort);
		}
	}
	return false;
}

// --- obs_source_info callbacks ---

const char *moonlight_source_get_name(void * /*type_data*/)
{
	return obs_module_text("SourceName");
}

void *moonlight_source_create(obs_data_t *settings, obs_source_t *source)
{
	return new MoonlightSourceContext(settings, source);
}

void moonlight_source_destroy(void *data)
{
	delete static_cast<MoonlightSourceContext *>(data);
}

void moonlight_source_update(void *data, obs_data_t *settings)
{
	auto *ctx = static_cast<MoonlightSourceContext *>(data);
	if (ctx) {
		ctx->update(settings);
	}
}

void moonlight_source_show(void *data)
{
	auto *ctx = static_cast<MoonlightSourceContext *>(data);
	if (ctx) {
		ctx->setVisible(true);
	}
}

void moonlight_source_hide(void *data)
{
	auto *ctx = static_cast<MoonlightSourceContext *>(data);
	if (ctx) {
		ctx->setVisible(false);
	}
}

uint32_t moonlight_source_width(void *data)
{
	auto *ctx = static_cast<MoonlightSourceContext *>(data);
	return ctx ? ctx->width() : 0;
}

uint32_t moonlight_source_height(void *data)
{
	auto *ctx = static_cast<MoonlightSourceContext *>(data);
	return ctx ? ctx->height() : 0;
}

void moonlight_source_video_tick(void *data, float seconds)
{
	auto *ctx = static_cast<MoonlightSourceContext *>(data);
	if (ctx) {
		ctx->videoTick(seconds);
	}
}

void moonlight_source_render(void *data, gs_effect_t * /*effect*/)
{
	auto *ctx = static_cast<MoonlightSourceContext *>(data);
	if (ctx) {
		ctx->render();
	}
}

enum gs_color_space moonlight_source_get_color_space(void *data, size_t count,
						     const enum gs_color_space *preferredSpaces)
{
	auto *ctx = static_cast<MoonlightSourceContext *>(data);
	return ctx ? ctx->getColorSpace(count, preferredSpaces) : GS_CS_SRGB;
}

void moonlight_source_defaults(obs_data_t *settings)
{
	const std::string defaultUuid = pickDefaultPairedHostUuid();
	obs_data_set_default_string(settings, kPropHostUuid, defaultUuid.c_str());
	obs_data_set_default_int(settings, kPropAppId, 0);

	obs_data_set_default_string(settings, kPropResolution, kResMatchObs);
	obs_data_set_default_int(settings, kPropCustomWidth, 1920);
	obs_data_set_default_int(settings, kPropCustomHeight, 1080);
	obs_data_set_default_int(settings, kPropFps, 0);
	obs_data_set_default_int(settings, kPropBitrateMbps, 100);
	obs_data_set_default_int(settings, kPropCodec, static_cast<int>(CodecPreference::Auto));
	obs_data_set_default_bool(settings, kPropHdr, false);
	obs_data_set_default_bool(settings, kPropYuv444, false);
	obs_data_set_default_int(settings, kPropColorRange, 0);
	obs_data_set_default_bool(settings, kPropHwDecode, true);
	obs_data_set_default_int(settings, kPropBlackBarMode, static_cast<int>(BlackBarMode::Off));

	obs_data_set_default_int(settings, kPropAudioChannels, static_cast<int>(AudioMode::Stereo));
	obs_data_set_default_bool(settings, kPropLocalAudio, true);

	obs_data_set_default_int(settings, kPropLatencyMode, 1);
	obs_data_set_default_int(settings, kPropHiddenBehavior, static_cast<int>(HiddenBehavior::KeepActive));
	obs_data_set_default_int(settings, kPropDisconnectPolicy,
				 static_cast<int>(DisconnectPolicy::KeepHostAppRunning));
	obs_data_set_default_int(settings, kPropResumePolicy, static_cast<int>(ResumePolicy::ResumeExisting));
}

obs_properties_t *moonlight_source_properties(void *data)
{
	auto *ctx = static_cast<MoonlightSourceContext *>(data);
	obs_properties_t *props = obs_properties_create();

	std::string statusText = plainStatusText(ctx ? ctx->status().message : obs_module_text("Status.NotConnected"));
	obs_properties_add_text(props, kPropStatus, statusText.c_str(), OBS_TEXT_INFO);
	obs_properties_add_button2(props, kPropRefreshStats, obs_module_text("Prop.RefreshStats"),
				   onRefreshStatsClicked, data);

	obs_property_t *hostProp =
		obs_properties_add_list(props, kPropHostUuid, obs_module_text("Prop.Host"), OBS_COMBO_TYPE_LIST,
					OBS_COMBO_FORMAT_STRING);
	populateHostList(hostProp);
	obs_property_set_modified_callback2(hostProp, onHostSelectionChanged, data);

	obs_properties_add_button2(props, kPropManageHosts, obs_module_text("Prop.ManageHosts"), onManageHostsClicked,
				   data);

	obs_property_t *appProp =
		obs_properties_add_list(props, kPropAppId, obs_module_text("Prop.App"), OBS_COMBO_TYPE_LIST,
					OBS_COMBO_FORMAT_INT);
	std::string activeUuid = ctx ? ctx->selectedHostUuid() : "";
	if (activeUuid.empty()) {
		activeUuid = pickDefaultPairedHostUuid();
	}
	populateAppList(appProp, ctx, activeUuid);
	obs_properties_add_button2(props, kPropRefreshApps, obs_module_text("Prop.RefreshApps"), onRefreshAppsClicked,
				   data);

	// Video Settings Group
	obs_properties_t *vidGroup = obs_properties_create();
	obs_property_t *resProp =
		obs_properties_add_list(vidGroup, kPropResolution, obs_module_text("Prop.Resolution"),
					OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(resProp, obs_module_text("Prop.ResMatchObs"), kResMatchObs);
	obs_property_list_add_string(resProp, "1920x1080 (1080p)", kRes1080p);
	obs_property_list_add_string(resProp, "2560x1440 (1440p)", kRes1440p);
	obs_property_list_add_string(resProp, "3840x2160 (4K)", kRes4k);
	obs_property_list_add_string(resProp, obs_module_text("Prop.ResCustom"), kResCustom);
	obs_property_set_long_description(resProp, obs_module_text("Prop.ResolutionDesc"));
	obs_property_set_modified_callback(resProp, onResolutionChanged);

	obs_properties_add_int(vidGroup, kPropCustomWidth, obs_module_text("Prop.CustomWidth"), 640, 7680, 2);
	obs_properties_add_int(vidGroup, kPropCustomHeight, obs_module_text("Prop.CustomHeight"), 360, 4320, 2);

	obs_property_t *bbProp =
		obs_properties_add_list(vidGroup, kPropBlackBarMode, obs_module_text("Prop.BlackBarMode"),
					OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(bbProp, obs_module_text("Prop.BlackBarOff"), static_cast<int>(BlackBarMode::Off));
	obs_property_list_add_int(bbProp, obs_module_text("Prop.BlackBarAutoCrop"),
				  static_cast<int>(BlackBarMode::AutoCrop));
	obs_property_list_add_int(bbProp, obs_module_text("Prop.BlackBarAutoStretch"),
				  static_cast<int>(BlackBarMode::AutoCropStretch));
	obs_property_list_add_int(bbProp, obs_module_text("Prop.BlackBarCrop4x3"),
				  static_cast<int>(BlackBarMode::Crop4x3));
	obs_property_list_add_int(bbProp, obs_module_text("Prop.BlackBarStretch4x3"),
				  static_cast<int>(BlackBarMode::Stretch4x3));
	obs_property_list_add_int(bbProp, obs_module_text("Prop.BlackBarStretch5x4"),
				  static_cast<int>(BlackBarMode::Stretch5x4));
	obs_property_list_add_int(bbProp, obs_module_text("Prop.BlackBarStretch16x10"),
				  static_cast<int>(BlackBarMode::Stretch16x10));
	obs_property_set_long_description(bbProp, obs_module_text("Prop.BlackBarDesc"));

	obs_property_t *fpsProp =
		obs_properties_add_list(vidGroup, kPropFps, obs_module_text("Prop.Fps"), OBS_COMBO_TYPE_LIST,
					OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(fpsProp, obs_module_text("Prop.FpsMatchObs"), 0);
	obs_property_list_add_int(fpsProp, "30 FPS", 30);
	obs_property_list_add_int(fpsProp, "60 FPS", 60);
	obs_property_list_add_int(fpsProp, "120 FPS", 120);
	obs_property_list_add_int(fpsProp, "144 FPS", 144);
	obs_property_list_add_int(fpsProp, "240 FPS", 240);

	obs_properties_add_int_slider(vidGroup, kPropBitrateMbps, obs_module_text("Prop.Bitrate"), 5, 500, 5);

	obs_property_t *codecProp =
		obs_properties_add_list(vidGroup, kPropCodec, obs_module_text("Prop.Codec"), OBS_COMBO_TYPE_LIST,
					OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(codecProp, obs_module_text("Prop.CodecAuto"), static_cast<int>(CodecPreference::Auto));
	obs_property_list_add_int(codecProp, obs_module_text("Prop.CodecHevc"), static_cast<int>(CodecPreference::Hevc));
	bool showAv1 = true;
#ifdef _WIN32
	int adapterIdx = ctx ? ctx->obsAdapterIndex() : -1;
	auto gpuCaps = D3D11ZeroCopy::probeGpuDecodeCaps(adapterIdx);
	if (gpuCaps.probed && !gpuCaps.hasAv1Hw) {
		showAv1 = false;
		obs_property_set_long_description(codecProp, obs_module_text("Prop.CodecAv1HiddenDesc"));
	}
#endif
	if (showAv1) {
		obs_property_list_add_int(codecProp, obs_module_text("Prop.CodecAv1"),
					  static_cast<int>(CodecPreference::Av1));
	}
	obs_property_list_add_int(codecProp, obs_module_text("Prop.CodecH264"), static_cast<int>(CodecPreference::H264));

#ifdef _WIN32
	obs_properties_add_bool(vidGroup, kPropHdr, obs_module_text("Prop.Hdr"));
#endif
	obs_properties_add_bool(vidGroup, kPropYuv444, obs_module_text("Prop.Yuv444"));

	obs_property_t *rangeProp =
		obs_properties_add_list(vidGroup, kPropColorRange, obs_module_text("Prop.ColorRange"),
					OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(rangeProp, obs_module_text("Prop.RangeLimited"), 0);
	obs_property_list_add_int(rangeProp, obs_module_text("Prop.RangeFull"), 1);

	obs_properties_add_bool(vidGroup, kPropHwDecode, obs_module_text("Prop.HwDecode"));
	obs_properties_add_group(props, kPropVideoGroup, obs_module_text("Prop.VideoGroup"), OBS_GROUP_NORMAL,
				 vidGroup);

	// Audio Settings Group
	obs_properties_t *audGroup = obs_properties_create();
	obs_property_t *chProp =
		obs_properties_add_list(audGroup, kPropAudioChannels, obs_module_text("Prop.AudioChannels"),
					OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(chProp, obs_module_text("Prop.AudioStereo"), static_cast<int>(AudioMode::Stereo));
	obs_property_list_add_int(chProp, obs_module_text("Prop.Audio51"), static_cast<int>(AudioMode::Surround51));
	obs_property_list_add_int(chProp, obs_module_text("Prop.Audio71"), static_cast<int>(AudioMode::Surround71));
	obs_property_list_add_int(chProp, obs_module_text("Prop.AudioDisabled"), static_cast<int>(AudioMode::Disabled));

	obs_property_t *localAudProp =
		obs_properties_add_bool(audGroup, kPropLocalAudio, obs_module_text("Prop.LocalAudio"));
	obs_property_set_long_description(localAudProp, obs_module_text("Prop.LocalAudioDesc"));
	obs_properties_add_group(props, kPropAudioGroup, obs_module_text("Prop.AudioGroup"), OBS_GROUP_NORMAL,
				 audGroup);

	// Connection & Reliability Group
	obs_properties_t *connGroup = obs_properties_create();
	obs_property_t *latProp =
		obs_properties_add_list(connGroup, kPropLatencyMode, obs_module_text("Prop.LatencyMode"),
					OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(latProp, obs_module_text("Prop.LatencySmooth"), 1);
	obs_property_list_add_int(latProp, obs_module_text("Prop.LatencyLowest"), 0);

	obs_property_t *hidProp =
		obs_properties_add_list(connGroup, kPropHiddenBehavior, obs_module_text("Prop.HiddenBehavior"),
					OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(hidProp, obs_module_text("Prop.HiddenKeepActive"),
				  static_cast<int>(HiddenBehavior::KeepActive));
	obs_property_list_add_int(hidProp, obs_module_text("Prop.HiddenStopBlank"),
				  static_cast<int>(HiddenBehavior::DisconnectBlank));
	obs_property_list_add_int(hidProp, obs_module_text("Prop.HiddenStopLast"),
				  static_cast<int>(HiddenBehavior::DisconnectKeepLast));

	obs_property_t *discProp =
		obs_properties_add_list(connGroup, kPropDisconnectPolicy, obs_module_text("Prop.DisconnectPolicy"),
					OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(discProp, obs_module_text("Prop.DisconnectKeepApp"),
				  static_cast<int>(DisconnectPolicy::KeepHostAppRunning));
	obs_property_list_add_int(discProp, obs_module_text("Prop.DisconnectQuitApp"),
				  static_cast<int>(DisconnectPolicy::QuitHostSession));

	obs_property_t *resPolProp =
		obs_properties_add_list(connGroup, kPropResumePolicy, obs_module_text("Prop.ResumePolicy"),
					OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(resPolProp, obs_module_text("Prop.ResumeExisting"),
				  static_cast<int>(ResumePolicy::ResumeExisting));
	obs_property_list_add_int(resPolProp, obs_module_text("Prop.QuitAndLaunch"),
				  static_cast<int>(ResumePolicy::QuitAndLaunchSelected));

	obs_properties_add_button2(connGroup, kPropReconnect, obs_module_text("Prop.Reconnect"), onReconnectClicked,
				   data);
	obs_properties_add_button2(connGroup, kPropWakeHost, obs_module_text("Prop.WakeHost"), onWakeHostClicked, data);
	obs_properties_add_group(props, kPropConnGroup, obs_module_text("Prop.ConnectionGroup"), OBS_GROUP_NORMAL,
				 connGroup);

	return props;
}

} // namespace

void openSettingsDialog()
{
	auto *mainWindow = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	SettingsDialog dlg(mainWindow);
	dlg.exec();
}

void registerMoonlightSource()
{
	obs_source_info info = {};
	info.id = "moonlight_source";
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_AUDIO | OBS_SOURCE_DO_NOT_DUPLICATE |
			    OBS_SOURCE_SRGB;
	info.get_name = moonlight_source_get_name;
	info.create = moonlight_source_create;
	info.destroy = moonlight_source_destroy;
	info.update = moonlight_source_update;
	info.get_width = moonlight_source_width;
	info.get_height = moonlight_source_height;
	info.video_tick = moonlight_source_video_tick;
	info.video_render = moonlight_source_render;
	info.video_get_color_space = moonlight_source_get_color_space;
	info.get_defaults = moonlight_source_defaults;
	info.get_properties = moonlight_source_properties;
	info.show = moonlight_source_show;
	info.hide = moonlight_source_hide;
	info.icon_type = OBS_ICON_TYPE_DESKTOP_CAPTURE;

	obs_register_source(&info);
}

} // namespace moonlight_obs
