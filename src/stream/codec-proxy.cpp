/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 Tulantro LLC (Paragon Tweaks)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "codec-proxy.hpp"

#include <cstdlib>
#include <mutex>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <dlfcn.h>
#include <filesystem>
#include <mach-o/dyld.h>
#endif

#ifdef MOONLIGHT_INPROCESS_CODEC_BACKEND
extern "C" const MoonlightCodecBackendApi *moonlight_codec_backend_get_api(uint32_t expectedAbiVersion);
#endif

namespace moonlight_obs {

namespace {

std::mutex g_loaderMutex;
const MoonlightCodecBackendApi *g_loadedApi = nullptr;
std::string g_loadedBackendName;
std::string g_lastLoadError;

#ifdef _WIN32
std::wstring getCurrentModuleDir()
{
	HMODULE hMod = nullptr;
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				reinterpret_cast<LPCWSTR>(&getCurrentModuleDir), &hMod) ||
	    !hMod) {
		return {};
	}
	wchar_t pathBuf[MAX_PATH * 2] = {};
	DWORD len = GetModuleFileNameW(hMod, pathBuf, static_cast<DWORD>(sizeof(pathBuf) / sizeof(wchar_t)));
	if (len == 0) {
		return {};
	}
	std::wstring full(pathBuf, len);
	size_t slash = full.find_last_of(L"\\/");
	return (slash == std::wstring::npos) ? L"" : full.substr(0, slash);
}

const MoonlightCodecBackendApi *tryLoadBackendDll(const std::wstring &dir, const wchar_t *dllName)
{
	// Fail closed: never load a bare relative DLL name (would search CWD / PATH for a planted DLL).
	if (dir.empty()) {
		return nullptr;
	}
	std::wstring fullPath = dir + L"\\" + dllName;
	// Load the sidecar from the exact plugin directory and resolve its avcodec/avutil/swscale imports ONLY from
	// the sidecar's own directory, OBS's executable directory (or OBS's already-loaded modules), System32, and
	// directories the process explicitly registered via AddDllDirectory. Never from CWD or arbitrary PATH.
	constexpr DWORD kSearchFlags = LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_APPLICATION_DIR |
				       LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_USER_DIRS;
	HMODULE mod = LoadLibraryExW(fullPath.c_str(), nullptr, kSearchFlags);
	if (!mod) {
		return nullptr;
	}
	auto getApiFn =
		reinterpret_cast<MoonlightCodecBackendGetApiFn>(GetProcAddress(mod, "moonlight_codec_backend_get_api"));
	if (!getApiFn) {
		FreeLibrary(mod);
		return nullptr;
	}
	const MoonlightCodecBackendApi *api = getApiFn(MOONLIGHT_CODEC_BACKEND_ABI_VERSION);
	if (!api || api->abiVersion != MOONLIGHT_CODEC_BACKEND_ABI_VERSION) {
		FreeLibrary(mod);
		return nullptr;
	}
	return api;
}

bool isAvcodecAvailable(const wchar_t *avcodecDllName)
{
	if (GetModuleHandleW(avcodecDllName) != nullptr) {
		return true;
	}
	// Check if OBS's executable directory contains this avcodec DLL (even if OBS hasn't loaded it yet)
	wchar_t exeBuf[MAX_PATH * 2] = {};
	DWORD exeLen = GetModuleFileNameW(nullptr, exeBuf, static_cast<DWORD>(sizeof(exeBuf) / sizeof(wchar_t)));
	if (exeLen > 0) {
		std::wstring exeDir(exeBuf, exeLen);
		size_t slash = exeDir.find_last_of(L"\\/");
		if (slash != std::wstring::npos) {
			std::wstring candidate = exeDir.substr(0, slash + 1) + avcodecDllName;
			if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES) {
				return true;
			}
		}
	}
	return false;
}
#elif defined(__APPLE__)
std::string getCurrentModuleDir()
{
	Dl_info info = {};
	if (dladdr(reinterpret_cast<const void *>(&getCurrentModuleDir), &info) == 0 || !info.dli_fname ||
	    info.dli_fname[0] == '\0') {
		return {};
	}
	std::error_code ec;
	std::filesystem::path p = std::filesystem::weakly_canonical(std::filesystem::path(info.dli_fname), ec);
	if (ec || p.empty()) {
		p = std::filesystem::path(info.dli_fname);
	}
	return p.parent_path().string();
}

const MoonlightCodecBackendApi *tryLoadBackendDylib(const std::string &modDir, const char *dylibName)
{
	// Fail closed: never dlopen a bare relative library name (would search CWD / fallback paths).
	if (modDir.empty() || !dylibName || dylibName[0] == '\0') {
		return nullptr;
	}
	std::filesystem::path base(modDir);
	if (!base.is_absolute()) {
		return nullptr;
	}

	// Check canonical macOS plugin bundle layout (Contents/Frameworks/) first, then sibling test dir.
	const std::vector<std::filesystem::path> candidates = {
		base / ".." / "Frameworks" / dylibName,
		base / dylibName,
	};

	for (const auto &rawCand : candidates) {
		std::error_code ec;
		std::filesystem::path cand = std::filesystem::weakly_canonical(rawCand, ec);
		if (ec || cand.empty() || !cand.is_absolute()) {
			continue;
		}
		if (!std::filesystem::is_regular_file(cand, ec) || ec) {
			continue;
		}
		void *mod = dlopen(cand.c_str(), RTLD_NOW | RTLD_LOCAL);
		if (!mod) {
			continue;
		}
		auto getApiFn = reinterpret_cast<MoonlightCodecBackendGetApiFn>(
			dlsym(mod, "moonlight_codec_backend_get_api"));
		if (!getApiFn) {
			dlclose(mod);
			continue;
		}
		const MoonlightCodecBackendApi *api = getApiFn(MOONLIGHT_CODEC_BACKEND_ABI_VERSION);
		if (!api || api->abiVersion != MOONLIGHT_CODEC_BACKEND_ABI_VERSION) {
			dlclose(mod);
			continue;
		}
		return api;
	}
	return nullptr;
}

unsigned detectMacAvcodecMajor()
{
	using AvcodecVersionFn = unsigned (*)();
	auto probeHandle = [](void *handle, bool shouldClose) -> unsigned {
		if (!handle) {
			return 0;
		}
		unsigned major = 0;
		auto verFn = reinterpret_cast<AvcodecVersionFn>(dlsym(handle, "avcodec_version"));
		if (verFn) {
			major = (verFn() >> 16) & 0xFFFFu;
		}
		if (shouldClose) {
			dlclose(handle);
		}
		return major;
	};

	// 1. Prefer an already-loaded libavcodec inside OBS Studio (zero extra disk search).
	// OBS on macOS ships @rpath/libavcodec.dylib with compatibility version 61 (OBS 31/32) or 62 (OBS 33).
	for (const char *name : {"@rpath/libavcodec.dylib", "@rpath/libavcodec.62.dylib", "@rpath/libavcodec.61.dylib"}) {
		if (void *existing = dlopen(name, RTLD_LAZY | RTLD_NOLOAD)) {
			unsigned major = probeHandle(existing, true);
			if (major > 0) {
				return major;
			}
		}
	}

	// 2. Check OBS.app/Contents/Frameworks/ relative to the host executable (before OBS lazy-loads FFmpeg).
	uint32_t exeBufSize = 0;
	_NSGetExecutablePath(nullptr, &exeBufSize);
	if (exeBufSize > 0) {
		std::vector<char> exeBuf(exeBufSize + 1, '\0');
		if (_NSGetExecutablePath(exeBuf.data(), &exeBufSize) == 0) {
			std::error_code ec;
			std::filesystem::path exePath =
				std::filesystem::weakly_canonical(std::filesystem::path(exeBuf.data()), ec);
			if (ec || exePath.empty()) {
				exePath = std::filesystem::path(exeBuf.data());
			}
			for (const char *name : {"libavcodec.dylib", "libavcodec.62.dylib", "libavcodec.61.dylib"}) {
				std::filesystem::path fwCand = exePath.parent_path() / ".." / "Frameworks" / name;
				if (std::filesystem::is_regular_file(fwCand, ec) && !ec) {
					if (void *h = dlopen(fwCand.c_str(), RTLD_LAZY | RTLD_LOCAL)) {
						unsigned major = probeHandle(h, true);
						if (major > 0) {
							return major;
						}
					}
				}
			}
		}
	}

	// 3. Standalone test harness (DYLD_LIBRARY_PATH / @rpath): resolve @rpath/libavcodec.dylib directly.
	if (void *h = dlopen("@rpath/libavcodec.dylib", RTLD_LAZY | RTLD_LOCAL)) {
		unsigned major = probeHandle(h, true);
		if (major > 0) {
			return major;
		}
	}
	return 0;
}
#endif

} // namespace

const MoonlightCodecBackendApi *CodecBackendLoader::getApi(std::string *outError)
{
	std::lock_guard<std::mutex> lock(g_loaderMutex);
	if (g_loadedApi) {
		return g_loadedApi;
	}

#ifdef _WIN32
	std::wstring modDir = getCurrentModuleDir();

	// Optional explicit override for automated tests (ff7 or ff8)
	const char *envOverride = std::getenv("MOONLIGHT_OBS_CODEC_BACKEND");
	std::vector<const wchar_t *> order;
	if (envOverride && std::string(envOverride) == "ff7") {
		order = {L"moonlight-dec-ff7.dll"};
	} else if (envOverride && std::string(envOverride) == "ff8") {
		order = {L"moonlight-dec-ff8.dll"};
	} else if (isAvcodecAvailable(L"avcodec-62.dll")) {
		// OBS 33.x (FFmpeg 8)
		order = {L"moonlight-dec-ff8.dll", L"moonlight-dec-ff7.dll"};
	} else if (isAvcodecAvailable(L"avcodec-61.dll")) {
		// OBS 31.x / 32.x (FFmpeg 7)
		order = {L"moonlight-dec-ff7.dll", L"moonlight-dec-ff8.dll"};
	} else {
		// Standalone test process or custom PATH: probe whichever FFmpeg DLLs exist on PATH
		order = {L"moonlight-dec-ff8.dll", L"moonlight-dec-ff7.dll"};
	}

	for (const wchar_t *dllName : order) {
		if (const MoonlightCodecBackendApi *api = tryLoadBackendDll(modDir, dllName)) {
			g_loadedApi = api;
			g_loadedBackendName = api->backendName ? api->backendName : "FFmpeg";
			g_lastLoadError.clear();
			return g_loadedApi;
		}
	}

	g_lastLoadError =
		"Could not load a matching FFmpeg decoder backend (moonlight-dec-ff7.dll for OBS 31/32 or moonlight-dec-ff8.dll for OBS 33).";
	if (outError) {
		*outError = g_lastLoadError;
	}
	return nullptr;
#elif defined(__APPLE__)
	std::string modDir = getCurrentModuleDir();

	// Optional explicit override for automated tests (ff7 or ff8).
	// Otherwise match the exact libavcodec major ABI version (61 = FFmpeg 7 / OBS 31-32, 62 = FFmpeg 8 / OBS 33)
	// so moonlight-dec-ff7.dylib is never loaded against libavcodec 62.
	const char *envOverride = std::getenv("MOONLIGHT_OBS_CODEC_BACKEND");
	std::vector<const char *> order;
	if (envOverride && std::string(envOverride) == "ff7") {
		order = {"moonlight-dec-ff7.dylib"};
	} else if (envOverride && std::string(envOverride) == "ff8") {
		order = {"moonlight-dec-ff8.dylib"};
	} else {
		const unsigned avcodecMajor = detectMacAvcodecMajor();
		if (avcodecMajor == 62) {
			// OBS 33.x (FFmpeg 8)
			order = {"moonlight-dec-ff8.dylib"};
		} else if (avcodecMajor == 61) {
			// OBS 31.x / 32.x (FFmpeg 7)
			order = {"moonlight-dec-ff7.dylib"};
		} else {
			// Fallback if libavcodec could not be probed ahead of time (try FF8 first because dyld
			// rejects FF8 on FF7 compatibility version 61, avoiding an ABI mismatch).
			order = {"moonlight-dec-ff8.dylib", "moonlight-dec-ff7.dylib"};
		}
	}

	for (const char *dylibName : order) {
		if (const MoonlightCodecBackendApi *api = tryLoadBackendDylib(modDir, dylibName)) {
			g_loadedApi = api;
			g_loadedBackendName = api->backendName ? api->backendName : "FFmpeg";
			g_lastLoadError.clear();
			return g_loadedApi;
		}
	}

	g_lastLoadError =
		"Could not load a matching FFmpeg decoder backend (moonlight-dec-ff7.dylib for OBS 31/32 or moonlight-dec-ff8.dylib for OBS 33).";
	if (outError) {
		*outError = g_lastLoadError;
	}
	return nullptr;
#elif defined(MOONLIGHT_INPROCESS_CODEC_BACKEND)
	const MoonlightCodecBackendApi *api = moonlight_codec_backend_get_api(MOONLIGHT_CODEC_BACKEND_ABI_VERSION);
	if (api && api->abiVersion == MOONLIGHT_CODEC_BACKEND_ABI_VERSION) {
		g_loadedApi = api;
		g_loadedBackendName = api->backendName ? api->backendName : "System FFmpeg";
		g_lastLoadError.clear();
		return g_loadedApi;
	}
	g_lastLoadError = "In-process FFmpeg codec backend ABI mismatch.";
	if (outError) {
		*outError = g_lastLoadError;
	}
	return nullptr;
#else
	g_lastLoadError = "Dynamic codec backend loader is currently implemented for Windows.";
	if (outError) {
		*outError = g_lastLoadError;
	}
	return nullptr;
#endif
}

std::string CodecBackendLoader::activeBackendName()
{
	std::lock_guard<std::mutex> lock(g_loaderMutex);
	return g_loadedBackendName;
}

// --- VideoDecoderProxy ---

VideoDecoderProxy::VideoDecoderProxy() = default;

VideoDecoderProxy::~VideoDecoderProxy()
{
	const auto *api = api_.load(std::memory_order_acquire);
	auto *h = handle_.exchange(nullptr, std::memory_order_acq_rel);
	if (api && h) {
		api->videoDestroy(h);
	}
}

bool VideoDecoderProxy::ensureHandle()
{
	if (handle_.load(std::memory_order_acquire) != nullptr) {
		return true;
	}
	std::lock_guard<std::mutex> lock(initMutex_);
	if (handle_.load(std::memory_order_relaxed) != nullptr) {
		return true;
	}
	const MoonlightCodecBackendApi *api = CodecBackendLoader::getApi();
	if (!api || !api->videoCreate) {
		return false;
	}
	MlVideoDecoder *h = api->videoCreate();
	if (!h) {
		return false;
	}
	api->videoSetPreferHardware(h, preferHw_ ? 1 : 0);
	api->videoSetZeroCopyEnabled(h, zeroCopy_.load(std::memory_order_acquire) ? 1 : 0);
	api->videoSetConvertCpuFallbackToBgra(h, convertBgra_ ? 1 : 0);
	api->videoSetHdrActive(h, hdrActive_ ? 1 : 0);
	api->videoSetPreferredAdapterIndex(h, preferredAdapterIndex_);
	if (api->videoSetReservedSlotMask) {
		api->videoSetReservedSlotMask(h, reservedSlotMask_.load(std::memory_order_acquire));
	}
	if (api->videoSetObsFrameIntervalNs) {
		api->videoSetObsFrameIntervalNs(h, obsFrameIntervalNs_.load(std::memory_order_acquire));
	}
	api->videoSetCallbacks(h, cpuCb_ ? &VideoDecoderProxy::onCpuFrameTrampoline : nullptr,
			       gpuCb_ ? &VideoDecoderProxy::onGpuFrameTrampoline : nullptr, this);
	api_.store(api, std::memory_order_release);
	handle_.store(h, std::memory_order_release);
	// Re-push atomic runtime fields once handle is visible in case a writer raced with init.
	api->videoSetZeroCopyEnabled(h, zeroCopy_.load(std::memory_order_acquire) ? 1 : 0);
	if (api->videoSetReservedSlotMask) {
		api->videoSetReservedSlotMask(h, reservedSlotMask_.load(std::memory_order_acquire));
	}
	if (api->videoSetObsFrameIntervalNs) {
		api->videoSetObsFrameIntervalNs(h, obsFrameIntervalNs_.load(std::memory_order_acquire));
	}
	return true;
}

void VideoDecoderProxy::pushCallbacks()
{
	const auto *api = api_.load(std::memory_order_acquire);
	auto *h = handle_.load(std::memory_order_acquire);
	if (!api || !h) {
		return;
	}
	api->videoSetCallbacks(h, cpuCb_ ? &VideoDecoderProxy::onCpuFrameTrampoline : nullptr,
			       gpuCb_ ? &VideoDecoderProxy::onGpuFrameTrampoline : nullptr, this);
}

void VideoDecoderProxy::onCpuFrameTrampoline(void *userData, const MlDecodedVideoFrame *frame)
{
	auto *self = static_cast<VideoDecoderProxy *>(userData);
	if (!self || !self->cpuCb_ || !frame) {
		return;
	}
	DecodedVideoFrame f;
	f.width = frame->width;
	f.height = frame->height;
	f.format = static_cast<DecodedPixelFormat>(frame->format);
	for (int i = 0; i < 4; ++i) {
		f.data[i] = frame->data[i];
		f.linesize[i] = frame->linesize[i];
	}
	f.fullRange = frame->fullRange != 0;
	f.hdr = frame->hdr != 0;
	f.colorspace = frame->colorspace;
	f.timestampNs = frame->timestampNs;
	self->cpuCb_(f);
}

void VideoDecoderProxy::onGpuFrameTrampoline(void *userData, const MlGpuSharedFrame *frame)
{
	auto *self = static_cast<VideoDecoderProxy *>(userData);
	if (!self || !self->gpuCb_ || !frame) {
		return;
	}
	GpuSharedFrame g;
	g.sharedHandle = frame->sharedHandle;
	g.width = frame->width;
	g.height = frame->height;
	g.slotIndex = frame->slotIndex;
	g.generation = frame->generation;
	g.hdrScrgb = frame->hdrScrgb != 0;
	g.timestampNs = frame->timestampNs;
	self->gpuCb_(g);
}

void VideoDecoderProxy::setFrameCallback(VideoFrameCallback cb)
{
	cpuCb_ = std::move(cb);
	pushCallbacks();
}

void VideoDecoderProxy::setGpuFrameCallback(GpuVideoFrameCallback cb)
{
	gpuCb_ = std::move(cb);
	pushCallbacks();
}

void VideoDecoderProxy::setPreferHardware(bool preferHw)
{
	preferHw_ = preferHw;
	const auto *api = api_.load(std::memory_order_acquire);
	auto *h = handle_.load(std::memory_order_acquire);
	if (api && h) {
		api->videoSetPreferHardware(h, preferHw ? 1 : 0);
	}
}

void VideoDecoderProxy::setZeroCopyEnabled(bool enabled)
{
	zeroCopy_.store(enabled, std::memory_order_release);
	const auto *api = api_.load(std::memory_order_acquire);
	auto *h = handle_.load(std::memory_order_acquire);
	if (api && h) {
		api->videoSetZeroCopyEnabled(h, enabled ? 1 : 0);
	}
}

void VideoDecoderProxy::setConvertCpuFallbackToBgra(bool bgra)
{
	convertBgra_ = bgra;
	const auto *api = api_.load(std::memory_order_acquire);
	auto *h = handle_.load(std::memory_order_acquire);
	if (api && h) {
		api->videoSetConvertCpuFallbackToBgra(h, bgra ? 1 : 0);
	}
}

void VideoDecoderProxy::setHdrActive(bool hdrActive)
{
	hdrActive_ = hdrActive;
	const auto *api = api_.load(std::memory_order_acquire);
	auto *h = handle_.load(std::memory_order_acquire);
	if (api && h) {
		api->videoSetHdrActive(h, hdrActive ? 1 : 0);
	}
}

void VideoDecoderProxy::setPreferredAdapterIndex(int adapterIndex)
{
	preferredAdapterIndex_ = adapterIndex;
	const auto *api = api_.load(std::memory_order_acquire);
	auto *h = handle_.load(std::memory_order_acquire);
	if (api && h) {
		api->videoSetPreferredAdapterIndex(h, adapterIndex);
	}
}

void VideoDecoderProxy::setReservedSlotMask(uint32_t reservedMask)
{
	reservedSlotMask_.store(reservedMask, std::memory_order_release);
	const auto *api = api_.load(std::memory_order_acquire);
	auto *h = handle_.load(std::memory_order_acquire);
	if (api && h && api->videoSetReservedSlotMask) {
		api->videoSetReservedSlotMask(h, reservedMask);
	}
}

void VideoDecoderProxy::setObsFrameIntervalNs(uint64_t intervalNs)
{
	obsFrameIntervalNs_.store(intervalNs, std::memory_order_release);
	const auto *api = api_.load(std::memory_order_acquire);
	auto *h = handle_.load(std::memory_order_acquire);
	if (api && h && api->videoSetObsFrameIntervalNs) {
		api->videoSetObsFrameIntervalNs(h, intervalNs);
	}
}

int VideoDecoderProxy::init(int videoFormat, int width, int height, int redrawRate)
{
	if (!ensureHandle()) {
		return -1;
	}
	const auto *api = api_.load(std::memory_order_acquire);
	auto *h = handle_.load(std::memory_order_acquire);
	return api->videoInit(h, videoFormat, width, height, redrawRate);
}

void VideoDecoderProxy::cleanup()
{
	const auto *api = api_.load(std::memory_order_acquire);
	auto *h = handle_.load(std::memory_order_acquire);
	if (api && h) {
		api->videoCleanup(h);
	}
}

int VideoDecoderProxy::submitDecodeUnit(PDECODE_UNIT decodeUnit)
{
	const auto *api = api_.load(std::memory_order_acquire);
	auto *h = handle_.load(std::memory_order_acquire);
	if (!api || !h) {
		return DR_NEED_IDR;
	}
	return api->videoSubmitDecodeUnit(h, decodeUnit);
}

int VideoDecoderProxy::decodeRawPacket(const uint8_t *data, size_t size, bool isIdr, bool hdrActive, uint8_t colorspace,
				       uint64_t timestampNs, double hostEncodeMs, double netReassemblyMs)
{
	const auto *api = api_.load(std::memory_order_acquire);
	auto *h = handle_.load(std::memory_order_acquire);
	if (!api || !h) {
		return DR_NEED_IDR;
	}
	return api->videoDecodeRawPacket(h, data, size, isIdr ? 1 : 0, hdrActive ? 1 : 0, colorspace, timestampNs,
					 hostEncodeMs, netReassemblyMs);
}

VideoDecoderStats VideoDecoderProxy::stats() const
{
	VideoDecoderStats out;
	const auto *api = api_.load(std::memory_order_acquire);
	auto *h = handle_.load(std::memory_order_acquire);
	if (!api || !h) {
		return out;
	}
	MlVideoDecoderStats c = {};
	api->videoGetStats(h, &c);
	out.framesReceived = c.framesReceived;
	out.framesDecoded = c.framesDecoded;
	out.idrRequests = c.idrRequests;
	out.width = c.width;
	out.height = c.height;
	out.fps = c.fps;
	out.avgDecodeMs = c.avgDecodeMs;
	out.avgHostEncodeMs = c.avgHostEncodeMs;
	out.avgNetReassemblyMs = c.avgNetReassemblyMs;
	out.rttMs = c.rttMs;
	out.rttVarianceMs = c.rttVarianceMs;
	out.hardwareAccelerated = c.hardwareAccelerated != 0;
	out.zeroCopyActive = c.zeroCopyActive != 0;
	out.codecName = c.codecName;
	out.hwDeviceName = c.hwDeviceName;
	return out;
}

uint64_t VideoDecoderProxy::lastFrameTimeMs() const
{
	const auto *api = api_.load(std::memory_order_acquire);
	auto *h = handle_.load(std::memory_order_acquire);
	if (!api || !h) {
		return 0;
	}
	return api->videoLastFrameTimeMs(h);
}

// --- AudioDecoderProxy ---

AudioDecoderProxy::AudioDecoderProxy() = default;

AudioDecoderProxy::~AudioDecoderProxy()
{
	if (api_ && handle_) {
		api_->audioDestroy(handle_);
		handle_ = nullptr;
	}
}

bool AudioDecoderProxy::ensureHandle()
{
	if (handle_) {
		return true;
	}
	api_ = CodecBackendLoader::getApi();
	if (!api_ || !api_->audioCreate) {
		return false;
	}
	handle_ = api_->audioCreate();
	if (!handle_) {
		return false;
	}
	api_->audioSetEnabled(handle_, enabled_ ? 1 : 0);
	pushCallback();
	return true;
}

void AudioDecoderProxy::pushCallback()
{
	if (!api_ || !handle_) {
		return;
	}
	api_->audioSetCallback(handle_, audioCb_ ? &AudioDecoderProxy::onAudioFrameTrampoline : nullptr, this);
}

void AudioDecoderProxy::onAudioFrameTrampoline(void *userData, const MlDecodedAudioFrame *frame)
{
	auto *self = static_cast<AudioDecoderProxy *>(userData);
	if (!self || !self->audioCb_ || !frame) {
		return;
	}
	DecodedAudioFrame f;
	for (int i = 0; i < 8; ++i) {
		f.planes[i] = frame->planes[i];
	}
	f.frames = frame->frames;
	f.sampleRate = frame->sampleRate;
	f.channelCount = frame->channelCount;
	f.timestampNs = frame->timestampNs;
	self->audioCb_(f);
}

void AudioDecoderProxy::setAudioCallback(AudioFrameCallback cb)
{
	audioCb_ = std::move(cb);
	pushCallback();
}

void AudioDecoderProxy::setEnabled(bool enabled)
{
	enabled_ = enabled;
	if (api_ && handle_) {
		api_->audioSetEnabled(handle_, enabled ? 1 : 0);
	}
}

int AudioDecoderProxy::init(int audioConfiguration, const OPUS_MULTISTREAM_CONFIGURATION *opusConfig)
{
	if (!ensureHandle()) {
		return -1;
	}
	return api_->audioInit(handle_, audioConfiguration, opusConfig);
}

void AudioDecoderProxy::cleanup()
{
	if (api_ && handle_) {
		api_->audioCleanup(handle_);
	}
}

void AudioDecoderProxy::decodeAndPlaySample(const char *sampleData, int sampleLength)
{
	if (api_ && handle_) {
		api_->audioDecodeAndPlaySample(handle_, sampleData, sampleLength);
	}
}

} // namespace moonlight_obs
