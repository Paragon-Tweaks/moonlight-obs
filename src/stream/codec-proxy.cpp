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
	std::wstring fullPath = dir.empty() ? std::wstring(dllName) : (dir + L"\\" + dllName);
	// LOAD_WITH_ALTERED_SEARCH_PATH ensures Windows finds sibling DLLs cleanly while still resolving
	// OBS's already-loaded avcodec-*.dll / avutil-*.dll / swscale-*.dll from the host process!
	HMODULE mod = LoadLibraryExW(fullPath.c_str(), nullptr, 0);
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
	if (api_ && handle_) {
		api_->videoDestroy(handle_);
		handle_ = nullptr;
	}
}

bool VideoDecoderProxy::ensureHandle()
{
	if (handle_) {
		return true;
	}
	api_ = CodecBackendLoader::getApi();
	if (!api_ || !api_->videoCreate) {
		return false;
	}
	handle_ = api_->videoCreate();
	if (!handle_) {
		return false;
	}
	api_->videoSetPreferHardware(handle_, preferHw_ ? 1 : 0);
	api_->videoSetZeroCopyEnabled(handle_, zeroCopy_ ? 1 : 0);
	api_->videoSetConvertCpuFallbackToBgra(handle_, convertBgra_ ? 1 : 0);
	api_->videoSetHdrActive(handle_, hdrActive_ ? 1 : 0);
	api_->videoSetPreferredAdapterIndex(handle_, preferredAdapterIndex_);
	pushCallbacks();
	return true;
}

void VideoDecoderProxy::pushCallbacks()
{
	if (!api_ || !handle_) {
		return;
	}
	api_->videoSetCallbacks(handle_, cpuCb_ ? &VideoDecoderProxy::onCpuFrameTrampoline : nullptr,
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
	if (api_ && handle_) {
		api_->videoSetPreferHardware(handle_, preferHw ? 1 : 0);
	}
}

void VideoDecoderProxy::setZeroCopyEnabled(bool enabled)
{
	zeroCopy_ = enabled;
	if (api_ && handle_) {
		api_->videoSetZeroCopyEnabled(handle_, enabled ? 1 : 0);
	}
}

void VideoDecoderProxy::setConvertCpuFallbackToBgra(bool bgra)
{
	convertBgra_ = bgra;
	if (api_ && handle_) {
		api_->videoSetConvertCpuFallbackToBgra(handle_, bgra ? 1 : 0);
	}
}

void VideoDecoderProxy::setHdrActive(bool hdrActive)
{
	hdrActive_ = hdrActive;
	if (api_ && handle_) {
		api_->videoSetHdrActive(handle_, hdrActive ? 1 : 0);
	}
}

void VideoDecoderProxy::setPreferredAdapterIndex(int adapterIndex)
{
	preferredAdapterIndex_ = adapterIndex;
	if (api_ && handle_) {
		api_->videoSetPreferredAdapterIndex(handle_, adapterIndex);
	}
}

int VideoDecoderProxy::init(int videoFormat, int width, int height, int redrawRate)
{
	if (!ensureHandle()) {
		return -1;
	}
	return api_->videoInit(handle_, videoFormat, width, height, redrawRate);
}

void VideoDecoderProxy::cleanup()
{
	if (api_ && handle_) {
		api_->videoCleanup(handle_);
	}
}

int VideoDecoderProxy::submitDecodeUnit(PDECODE_UNIT decodeUnit)
{
	if (!api_ || !handle_) {
		return DR_NEED_IDR;
	}
	return api_->videoSubmitDecodeUnit(handle_, decodeUnit);
}

int VideoDecoderProxy::decodeRawPacket(const uint8_t *data, size_t size, bool isIdr, bool hdrActive, uint8_t colorspace,
				       uint64_t timestampNs, double hostEncodeMs, double netReassemblyMs)
{
	if (!api_ || !handle_) {
		return DR_NEED_IDR;
	}
	return api_->videoDecodeRawPacket(handle_, data, size, isIdr ? 1 : 0, hdrActive ? 1 : 0, colorspace,
					  timestampNs, hostEncodeMs, netReassemblyMs);
}

VideoDecoderStats VideoDecoderProxy::stats() const
{
	VideoDecoderStats out;
	if (!api_ || !handle_) {
		return out;
	}
	MlVideoDecoderStats c = {};
	api_->videoGetStats(handle_, &c);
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
	if (!api_ || !handle_) {
		return 0;
	}
	return api_->videoLastFrameTimeMs(handle_);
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
