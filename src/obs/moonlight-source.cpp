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
	static constexpr uint32_t kGpuSlots = D3D11ZeroCopy::kSharedSlotCount;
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

	uint32_t width() const { return frameWidth_.load(std::memory_order_relaxed); }
	uint32_t height() const { return frameHeight_.load(std::memory_order_relaxed); }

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
			uint64_t targetDelayNs = unbuffered
							 ? std::min<uint64_t>(p95JitterNs, kMaxUnbufferedDelayNs)
							 : std::clamp<uint64_t>(p95JitterNs, kMinSmoothDelayNs,
										kMaxSmoothDelayNs);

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
					// Latch newest eligible frame and drop older superseded FIFO frames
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
				gs_draw_sprite(texToDraw, 0, 0, 0);
			}
		} else {
			// Gamma-encoded SDR BGRA_UNORM texture drawn straight into GS_CS_SRGB
			gs_enable_framebuffer_srgb(false);
			gs_effect_set_texture(imageParam, texToDraw);
			while (gs_effect_loop(opaqueEffect, "Draw")) {
				gs_draw_sprite(texToDraw, 0, 0, 0);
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
		cfg.enableHdr = obs_data_get_bool(settings, kPropHdr);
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
	}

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
		}
		resetZeroCopyFallback_.store(true, std::memory_order_relaxed);
		publishReservedSlotMask(0);
	}

	void handleGpuVideoFrame(const GpuSharedFrame &gf)
	{
		const uint64_t arrivalNs = os_gettime_ns();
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
			lastGpuArrivalNs_ = arrivalNs;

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

	// Owned exclusively by OBS graphics thread
	gs_texture_t *obsSharedTex_[kGpuSlots] = {};
	uint32_t openedGpuHandles_[kGpuSlots] = {};
	uint64_t openedGpuGen_ = 0;
	int sharedOpenFailures_ = 0;
	bool zeroCopyFallbackTriggered_ = false;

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
		auto hosts = PluginConfig::instance().hosts();
		if (!hosts.empty()) {
			const std::string &newUuid = hosts.front().uuid;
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
		auto hosts = PluginConfig::instance().hosts();
		if (!hosts.empty()) {
			targetUuid = hosts.front().uuid;
		}
	}
	if (!targetUuid.empty()) {
		ctx->refreshAppsForHost(targetUuid);
		if (obs_property_t *appProp = obs_properties_get(props, kPropAppId)) {
			populateAppList(appProp, ctx, targetUuid);
		}
	}
	return true;
}

bool onRefreshStatsClicked(obs_properties_t *props, obs_property_t * /*prop*/, void *data)
{
	auto *ctx = static_cast<MoonlightSourceContext *>(data);
	if (ctx) {
		if (obs_property_t *stProp = obs_properties_get(props, kPropStatus)) {
			obs_property_set_description(stProp, ctx->status().message.c_str());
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
			obs_property_set_description(stProp, ctx->status().message.c_str());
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
	auto hosts = PluginConfig::instance().hosts();
	obs_data_set_default_string(settings, kPropHostUuid, hosts.empty() ? "" : hosts.front().uuid.c_str());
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

	std::string statusText = ctx ? ctx->status().message : "Not connected";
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
		auto hosts = PluginConfig::instance().hosts();
		if (!hosts.empty()) {
			activeUuid = hosts.front().uuid;
		}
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
	obs_property_set_modified_callback(resProp, onResolutionChanged);

	obs_properties_add_int(vidGroup, kPropCustomWidth, obs_module_text("Prop.CustomWidth"), 640, 7680, 2);
	obs_properties_add_int(vidGroup, kPropCustomHeight, obs_module_text("Prop.CustomHeight"), 360, 4320, 2);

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
		obs_property_set_long_description(
			codecProp,
			"AV1 is hidden because this Streaming PC's GPU does not have a hardware AV1 decoder. Use Auto or HEVC instead.");
	}
#endif
	if (showAv1) {
		obs_property_list_add_int(codecProp, obs_module_text("Prop.CodecAv1"),
					  static_cast<int>(CodecPreference::Av1));
	}
	obs_property_list_add_int(codecProp, obs_module_text("Prop.CodecH264"), static_cast<int>(CodecPreference::H264));

	obs_properties_add_bool(vidGroup, kPropHdr, obs_module_text("Prop.Hdr"));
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
