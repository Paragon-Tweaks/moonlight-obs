/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 moonlight-obs contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "video-decoder.hpp"

extern "C" {
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
}

#include <algorithm>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace moonlight_obs {

namespace {

uint64_t steadyMs(std::chrono::steady_clock::time_point time = std::chrono::steady_clock::now())
{
	return static_cast<uint64_t>(
		std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch()).count());
}

uint64_t steadyNowNs()
{
	return static_cast<uint64_t>(
		std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
			.count());
}

AVCodecID codecIdFromVideoFormat(int videoFormat)
{
	if (videoFormat & VIDEO_FORMAT_MASK_H264) {
		return AV_CODEC_ID_H264;
	}
	if (videoFormat & VIDEO_FORMAT_MASK_H265) {
		return AV_CODEC_ID_HEVC;
	}
	if (videoFormat & VIDEO_FORMAT_MASK_AV1) {
		return AV_CODEC_ID_AV1;
	}
	return AV_CODEC_ID_NONE;
}

struct PlatformHwCandidate {
	AVHWDeviceType type;
	AVPixelFormat pixFmt;
	const char *name;
};

std::vector<PlatformHwCandidate> getPlatformHwCandidates()
{
#if defined(_WIN32)
	return {{AV_HWDEVICE_TYPE_D3D11VA, AV_PIX_FMT_D3D11, "D3D11VA"}};
#elif defined(__APPLE__)
	return {{AV_HWDEVICE_TYPE_VIDEOTOOLBOX, AV_PIX_FMT_VIDEOTOOLBOX, "VideoToolbox"}};
#elif defined(__linux__)
	// Try VAAPI (Intel/AMD/mesa) first, then NVDEC (NVIDIA proprietary Linux driver)
	return {
		{AV_HWDEVICE_TYPE_VAAPI, AV_PIX_FMT_VAAPI, "VAAPI"},
		{AV_HWDEVICE_TYPE_CUDA, AV_PIX_FMT_CUDA, "NVDEC"},
	};
#else
	return {};
#endif
}

} // namespace

std::string VideoDecoder::videoFormatName(int videoFormat)
{
	switch (videoFormat) {
	case VIDEO_FORMAT_H264:
		return "H.264";
	case VIDEO_FORMAT_H264_HIGH8_444:
		return "H.264 4:4:4";
	case VIDEO_FORMAT_H265:
		return "HEVC";
	case VIDEO_FORMAT_H265_MAIN10:
		return "HEVC 10-bit";
	case VIDEO_FORMAT_H265_REXT8_444:
		return "HEVC 4:4:4";
	case VIDEO_FORMAT_H265_REXT10_444:
		return "HEVC 10-bit 4:4:4";
	case VIDEO_FORMAT_AV1_MAIN8:
		return "AV1";
	case VIDEO_FORMAT_AV1_MAIN10:
		return "AV1 10-bit";
	case VIDEO_FORMAT_AV1_HIGH8_444:
		return "AV1 4:4:4";
	case VIDEO_FORMAT_AV1_HIGH10_444:
		return "AV1 10-bit 4:4:4";
	default:
		return "Unknown";
	}
}

VideoDecoder::VideoDecoder() = default;

VideoDecoder::~VideoDecoder()
{
	cleanup();
}

void VideoDecoder::setFrameCallback(FrameCallback cb)
{
	frameCallback_ = std::move(cb);
}

void VideoDecoder::setGpuFrameCallback(GpuFrameCallback cb)
{
	gpuFrameCallback_ = std::move(cb);
}

void VideoDecoder::setPreferHardware(bool preferHw)
{
	preferHardware_ = preferHw;
}

void VideoDecoder::setZeroCopyEnabled(bool enabled)
{
	zeroCopyEnabled_.store(enabled, std::memory_order_relaxed);
}

void VideoDecoder::setConvertCpuFallbackToBgra(bool bgra)
{
	convertCpuFallbackToBgra_ = bgra;
}

void VideoDecoder::setHdrActive(bool hdrActive)
{
	hdrActive_.store(hdrActive, std::memory_order_relaxed);
}

void VideoDecoder::setPreferredAdapterIndex(int adapterIndex)
{
	preferredAdapterIndex_ = adapterIndex;
}

void VideoDecoder::setReservedSlotMask(uint32_t reservedMask)
{
#ifdef _WIN32
	d3d11ZeroCopy_.setReservedSlotMask(reservedMask);
#else
	(void)reservedMask;
#endif
}

void VideoDecoder::setObsFrameIntervalNs(uint64_t intervalNs)
{
	obsFrameIntervalNs_.store(intervalNs, std::memory_order_relaxed);
}

enum AVPixelFormat VideoDecoder::getHwFormatCallback(AVCodecContext *ctx, const enum AVPixelFormat *pixFmts)
{
	if (!pixFmts) {
		return AV_PIX_FMT_NONE;
	}
	auto *self = static_cast<VideoDecoder *>(ctx->opaque);
	if (self && self->usingHardware_ && self->hwPixFmt_ != AV_PIX_FMT_NONE) {
		for (const enum AVPixelFormat *p = pixFmts; *p != AV_PIX_FMT_NONE; ++p) {
			if (*p == self->hwPixFmt_) {
				return *p;
			}
		}
		self->usingHardware_ = false;
		self->hwFormatDroppedToSoftware_ = true;
	}
	// Pick first software pixel format if available; avoid returning a dead hardware format
	for (const enum AVPixelFormat *p = pixFmts; *p != AV_PIX_FMT_NONE; ++p) {
		if (*p != AV_PIX_FMT_D3D11 && *p != AV_PIX_FMT_DXVA2_VLD && *p != AV_PIX_FMT_CUDA &&
		    *p != AV_PIX_FMT_VAAPI && *p != AV_PIX_FMT_VDPAU && *p != AV_PIX_FMT_VIDEOTOOLBOX) {
			return *p;
		}
	}
	return AV_PIX_FMT_NONE;
}

int VideoDecoder::init(int videoFormat, int width, int height, int redrawRate)
{
	cleanup();

	videoFormat_ = videoFormat;
	configuredWidth_ = width;
	configuredHeight_ = height;
	streamFps_ = redrawRate > 0 ? redrawRate : 60;
	frameIntervalUs_ = 1000000ULL / static_cast<uint64_t>(streamFps_);
	consecutiveErrors_ = 0;
	consecutiveEmptyPackets_ = 0;
	hasDecodedAnyFrame_ = false;
	fellBackToSoftware_ = false;
	hwFormatDroppedToSoftware_ = false;
	usingZeroCopy_ = false;
	threadPriorityBoosted_ = false;
	lastGpuBltNs_ = 0;
	lastBltW_ = 0;
	lastBltH_ = 0;
	lastBltHdrHint_ = false;
	statsDeviceNameInitialized_ = false;

	pkt_ = av_packet_alloc();
	frame_ = av_frame_alloc();
	swFrame_ = av_frame_alloc();
	convFrame_ = av_frame_alloc();
	if (!pkt_ || !frame_ || !swFrame_ || !convFrame_) {
		cleanup();
		return -1;
	}

	bool ok = false;
	if (preferHardware_) {
		ok = openDecoder(videoFormat, width, height, true);
	}
	if (!ok) {
		ok = openDecoder(videoFormat, width, height, false);
	}
	if (!ok) {
		cleanup();
		return -1;
	}

	{
		std::lock_guard<std::mutex> lock(statsMutex_);
		stats_ = VideoDecoderStats{};
		stats_.width = static_cast<uint32_t>(width);
		stats_.height = static_cast<uint32_t>(height);
		stats_.hardwareAccelerated = usingHardware_;
		stats_.zeroCopyActive = false;
		stats_.codecName = videoFormatName(videoFormat);
		stats_.hwDeviceName = usingHardware_ ? hwDeviceName_ : "Software";
		lastStatsHardware_ = usingHardware_;
		lastStatsZeroCopy_ = false;
		lastStatsFellBack_ = fellBackToSoftware_;
		statsDeviceNameInitialized_ = true;
		windowStartMs_ = 0;
		windowFrames_ = 0;
		windowDecodeMsSum_ = 0.0;
		windowHostEncodeMsSum_ = 0.0;
		windowHostEncodeCount_ = 0;
		windowNetReassemblyMsSum_ = 0.0;
	}
	lastFrameTimeMs_.store(steadyMs(), std::memory_order_relaxed);
	return 0;
}

bool VideoDecoder::openDecoder(int videoFormat, int width, int height, bool tryHardware)
{
	closeDecoder();

	AVCodecID codecId = codecIdFromVideoFormat(videoFormat);
	if (codecId == AV_CODEC_ID_NONE) {
		return false;
	}

	// Guard AV1 carefully: OBS's bundled FFmpeg "av1" decoder is hardware-only (av1dec) and crashes
	// or fails if opened on a GPU without D3D11VA AV1 decode support or without a hw_device_ctx!
	const AVCodec *codec = nullptr;
	if (codecId == AV_CODEC_ID_AV1) {
		if (tryHardware) {
#ifdef _WIN32
			auto caps = D3D11ZeroCopy::probeGpuDecodeCaps(preferredAdapterIndex_);
			if (caps.probed && !caps.hasAv1Hw) {
				return false;
			}
#endif
			codec = avcodec_find_decoder_by_name("av1");
		} else {
			// Software fallback MUST use a true software AV1 decoder (never hw-only "av1")
			codec = avcodec_find_decoder_by_name("libdav1d");
			if (!codec) {
				codec = avcodec_find_decoder_by_name("libaom-av1");
			}
			if (!codec) {
				return false;
			}
		}
	}
	if (!codec) {
		codec = avcodec_find_decoder(codecId);
	}
	if (!codec) {
		return false;
	}

	codecCtx_ = avcodec_alloc_context3(codec);
	if (!codecCtx_) {
		return false;
	}

	// Match moonlight-qt low-latency FFmpeg decoder configuration
	// (intentionally omit AV_EF_EXPLODE so minor packet/SEI quirks never trigger false-positive IDR freezes!)
	codecCtx_->flags |= AV_CODEC_FLAG_LOW_DELAY;
	codecCtx_->flags |= AV_CODEC_FLAG_OUTPUT_CORRUPT;
	codecCtx_->flags2 |= AV_CODEC_FLAG2_SHOW_ALL;
	codecCtx_->flags2 |= AV_CODEC_FLAG2_FAST;
	codecCtx_->width = width;
	codecCtx_->height = height;
	codecCtx_->pkt_timebase = AVRational{1, 90000};
	codecCtx_->opaque = this;

	usingHardware_ = false;
	usingZeroCopy_ = false;
	hwFormatDroppedToSoftware_ = false;
	hwPixFmt_ = AV_PIX_FMT_NONE;
	hwDeviceName_.clear();
	hwDeviceNameZeroCopy_.clear();

	if (tryHardware) {
		for (const auto &cand : getPlatformHwCandidates()) {
			bool supported = false;
			for (int i = 0;; ++i) {
				const AVCodecHWConfig *cfg = avcodec_get_hw_config(codec, i);
				if (!cfg) {
					break;
				}
				if ((cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) &&
				    cfg->device_type == cand.type) {
					supported = true;
					break;
				}
			}

			int hwRc = -1;
			bool fellBackAdapter = false;
			if (supported) {
				if (preferredAdapterIndex_ >= 0) {
					std::string adapterStr = std::to_string(preferredAdapterIndex_);
					hwRc = av_hwdevice_ctx_create(&hwDeviceCtx_, cand.type, adapterStr.c_str(),
								      nullptr, 0);
					if (hwRc < 0) {
						fellBackAdapter = true;
					}
				}
				if (hwRc < 0) {
					hwRc = av_hwdevice_ctx_create(&hwDeviceCtx_, cand.type, nullptr, nullptr, 0);
				}
			}

			if (hwRc == 0) {
				if (fellBackAdapter) {
					// Never attempt D3D11 shared-texture zero-copy across mismatched GPU adapters!
					zeroCopyEnabled_.store(false, std::memory_order_relaxed);
				}
				codecCtx_->hw_device_ctx = av_buffer_ref(hwDeviceCtx_);
				codecCtx_->get_format = &VideoDecoder::getHwFormatCallback;
				codecCtx_->extra_hw_frames = 8; // Ample DPB headroom for Reference Frame Invalidation
				codecCtx_->thread_count = 1; // Zero frame-threading latency for HW decode
				usingHardware_ = true;
				hwPixFmt_ = cand.pixFmt;
				hwDeviceName_ = cand.name;
				hwDeviceNameZeroCopy_ = std::string(cand.name) + " Zero-Copy";
				break;
			}
		}
	}

	if (tryHardware && codecId == AV_CODEC_ID_AV1 && !usingHardware_) {
		// Hardware-only "av1" decoder cannot run without a hardware device context
		closeDecoder();
		return false;
	}

	if (!usingHardware_) {
		unsigned int hwThreads = std::thread::hardware_concurrency();
		int swThreads = static_cast<int>(std::min<unsigned int>(4u, std::max<unsigned int>(2u, hwThreads)));
		codecCtx_->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
		codecCtx_->thread_count = swThreads;
	}

	if (avcodec_open2(codecCtx_, codec, nullptr) < 0) {
		closeDecoder();
		return false;
	}
	return true;
}

void VideoDecoder::closeDecoder()
{
#ifdef _WIN32
	d3d11ZeroCopy_.reset();
#endif
	if (codecCtx_) {
		avcodec_free_context(&codecCtx_);
	}
	if (hwDeviceCtx_) {
		av_buffer_unref(&hwDeviceCtx_);
	}
	if (swsCtx_) {
		sws_freeContext(swsCtx_);
		swsCtx_ = nullptr;
	}
	swsSrcW_ = 0;
	swsSrcH_ = 0;
	swsSrcFmt_ = AV_PIX_FMT_NONE;
	swsDstFmt_ = AV_PIX_FMT_NONE;
	swsCs_ = -1;
	usingHardware_ = false;
	usingZeroCopy_ = false;
	hwFormatDroppedToSoftware_ = false;
	consecutiveEmptyPackets_ = 0;
	lastGpuBltNs_ = 0;
	lastBltW_ = 0;
	lastBltH_ = 0;
	lastBltHdrHint_ = false;
}

void VideoDecoder::cleanup()
{
	closeDecoder();
	if (pkt_) {
		av_packet_free(&pkt_);
	}
	if (frame_) {
		av_frame_free(&frame_);
	}
	if (swFrame_) {
		av_frame_free(&swFrame_);
	}
	if (convFrame_) {
		av_frame_free(&convFrame_);
	}
}

int VideoDecoder::submitDecodeUnit(PDECODE_UNIT decodeUnit)
{
	if (!codecCtx_ || !pkt_ || !decodeUnit || !decodeUnit->bufferList || decodeUnit->fullLength <= 0) {
		return DR_OK;
	}

#ifdef _WIN32
	if (!threadPriorityBoosted_) {
		SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
		threadPriorityBoosted_ = true;
	}
#endif

	size_t fullLen = static_cast<size_t>(decodeUnit->fullLength);
	av_packet_unref(pkt_);
	if (av_new_packet(pkt_, static_cast<int>(fullLen)) < 0) {
		return DR_NEED_IDR;
	}

	size_t offset = 0;
	for (PLENTRY entry = decodeUnit->bufferList; entry != nullptr; entry = entry->next) {
		if (entry->data && entry->length > 0 && offset + static_cast<size_t>(entry->length) <= fullLen) {
			std::memcpy(pkt_->data + offset, entry->data, static_cast<size_t>(entry->length));
			offset += static_cast<size_t>(entry->length);
		}
	}
	if (offset == 0) {
		av_packet_unref(pkt_);
		return DR_OK;
	}
	pkt_->size = static_cast<int>(offset);
	if (offset < fullLen) {
		std::memset(pkt_->data + offset, 0, AV_INPUT_BUFFER_PADDING_SIZE);
	}

	double hostEncodeMs =
		(decodeUnit->frameHostProcessingLatency > 0) ? (decodeUnit->frameHostProcessingLatency / 10.0) : 0.0;
	double netReassemblyMs = 0.0;
	if (decodeUnit->enqueueTimeUs >= decodeUnit->receiveTimeUs) {
		netReassemblyMs = static_cast<double>(decodeUnit->enqueueTimeUs - decodeUnit->receiveTimeUs) / 1000.0;
	}

	return decodePreparedPacket(decodeUnit->frameType == FRAME_TYPE_IDR,
				    decodeUnit->hdrActive || hdrActive_.load(std::memory_order_relaxed),
				    decodeUnit->colorspace, steadyNowNs(), hostEncodeMs, netReassemblyMs);
}

int VideoDecoder::decodeRawPacket(const uint8_t *data, size_t size, bool isIdr, bool hdrHint, uint8_t csHint,
				  uint64_t timestampNs, double hostEncodeMs, double netReassemblyMs)
{
	if (!codecCtx_ || !pkt_ || !data || size == 0) {
		return DR_OK;
	}

	av_packet_unref(pkt_);
	if (av_new_packet(pkt_, static_cast<int>(size)) < 0) {
		return DR_NEED_IDR;
	}
	std::memcpy(pkt_->data, data, size);

	return decodePreparedPacket(isIdr, hdrHint, csHint, timestampNs, hostEncodeMs, netReassemblyMs);
}

int VideoDecoder::decodePreparedPacket(bool isIdr, bool hdrHint, uint8_t csHint, uint64_t timestampNs,
				       double hostEncodeMs, double netReassemblyMs)
{
	if (!codecCtx_ || !pkt_ || !pkt_->data || pkt_->size <= 0) {
		return DR_OK;
	}

	auto decodeStart = std::chrono::steady_clock::now();

	pkt_->flags = isIdr ? AV_PKT_FLAG_KEY : 0;

	int ret = avcodec_send_packet(codecCtx_, pkt_);
	av_packet_unref(pkt_);
	if (ret < 0) {
		if ((usingHardware_ || hwFormatDroppedToSoftware_) && !hasDecodedAnyFrame_ && !fellBackToSoftware_) {
			fellBackToSoftware_ = true;
			if (openDecoder(videoFormat_, configuredWidth_, configuredHeight_, false)) {
				std::lock_guard<std::mutex> lock(statsMutex_);
				stats_.framesReceived++;
				stats_.hardwareAccelerated = false;
				stats_.zeroCopyActive = false;
				stats_.hwDeviceName = "Software (Fallback)";
				lastStatsHardware_ = false;
				lastStatsZeroCopy_ = false;
				lastStatsFellBack_ = true;
				statsDeviceNameInitialized_ = true;
				stats_.idrRequests++;
				return DR_NEED_IDR;
			}
		}

		consecutiveErrors_++;
		{
			std::lock_guard<std::mutex> lock(statsMutex_);
			stats_.framesReceived++;
			stats_.idrRequests++;
		}
		return DR_NEED_IDR;
	}

	bool decodedAny = false;
	bool corruptFrame = false;
	uint32_t decodedW = 0;
	uint32_t decodedH = 0;

	while ((ret = avcodec_receive_frame(codecCtx_, frame_)) == 0) {
		decodedAny = true;
		hasDecodedAnyFrame_ = true;
		consecutiveErrors_ = 0;
		consecutiveEmptyPackets_ = 0;

		if ((frame_->flags & AV_FRAME_FLAG_CORRUPT) != 0 || frame_->decode_error_flags != 0) {
			corruptFrame = true;
			av_frame_unref(frame_);
			continue;
		}

		bool deliveredZeroCopy = false;
		bool deferredZeroCopy = false;
		bool skippedRedundantBlt = false;
#ifdef _WIN32
		if (zeroCopyEnabled_.load(std::memory_order_relaxed) && gpuFrameCallback_ &&
		    frame_->format == AV_PIX_FMT_D3D11 && hwDeviceCtx_) {
			uint64_t obsInterval = obsFrameIntervalNs_.load(std::memory_order_relaxed);
			if (usingZeroCopy_ && obsInterval > 0 && lastGpuBltNs_ > 0 && frame_->width == lastBltW_ &&
			    frame_->height == lastBltH_ && hdrHint == lastBltHdrHint_ &&
			    d3d11ZeroCopy_.reservedSlotMask() != 0) {
				double obsFps = 1e9 / static_cast<double>(obsInterval);
				if (static_cast<double>(streamFps_) > obsFps * 1.25) {
					uint64_t nowNs = timestampNs > 0 ? timestampNs : steadyNowNs();
					if (nowNs >= lastGpuBltNs_ &&
					    (nowNs - lastGpuBltNs_) < ((obsInterval * 2ULL) / 5ULL)) {
						skippedRedundantBlt = true;
						decodedW = static_cast<uint32_t>(frame_->width);
						decodedH = static_cast<uint32_t>(frame_->height);
					}
				}
			}

			if (!skippedRedundantBlt) {
				// Preserve submit order and queue age across deferred GPU completions.
				const uint64_t bltSubmitNs = (timestampNs > 0) ? steadyNowNs() : 0;
				D3D11FrameQueue::Batch completed;
				ZeroCopyStatus zcStatus = d3d11ZeroCopy_.processFrame(hwDeviceCtx_, frame_, hdrHint,
										      csHint, bltSubmitNs,
										      frameIntervalUs_, completed);
				if (zcStatus == ZeroCopyStatus::Ready) {
					usingZeroCopy_ = true;
					deliveredZeroCopy = true;
					lastGpuBltNs_ = bltSubmitNs > 0 ? bltSubmitNs : steadyNowNs();
					lastBltW_ = frame_->width;
					lastBltH_ = frame_->height;
					lastBltHdrHint_ = hdrHint;
					decodedW = completed.frames[0].width;
					decodedH = completed.frames[0].height;
					for (uint32_t i = 0; i < completed.count; ++i) {
						gpuFrameCallback_(completed.frames[i]);
					}
				} else if (zcStatus == ZeroCopyStatus::Deferred) {
					usingZeroCopy_ = true;
					deferredZeroCopy = true;
					lastGpuBltNs_ = timestampNs > 0 ? timestampNs : steadyNowNs();
					lastBltW_ = frame_->width;
					lastBltH_ = frame_->height;
					lastBltHdrHint_ = hdrHint;
					decodedW = static_cast<uint32_t>(frame_->width);
					decodedH = static_cast<uint32_t>(frame_->height);
				}
			}
		}
#endif

		if (!deliveredZeroCopy && !deferredZeroCopy && !skippedRedundantBlt) {
#ifdef _WIN32
			// Never deliver a pre-fallback pending texture after a CPU frame.
			if (usingZeroCopy_) {
				d3d11ZeroCopy_.reset();
			}
#endif
			usingZeroCopy_ = false;
			AVFrame *readyFrame = frame_;
			if (frame_->hw_frames_ctx != nullptr) {
				av_frame_unref(swFrame_);
				int xfer = av_hwframe_transfer_data(swFrame_, frame_, 0);
				if (xfer < 0) {
					av_frame_unref(frame_);
					continue;
				}
				av_frame_copy_props(swFrame_, frame_);
				readyFrame = swFrame_;
			}
			deliverCpuFrame(readyFrame, hdrHint, csHint, timestampNs, decodedW, decodedH);
		}
		av_frame_unref(frame_);
	}

	// If getHwFormatCallback dropped from hardware to software decode, reopen cleanly with multi-threaded SW decode!
	if (hwFormatDroppedToSoftware_ && !fellBackToSoftware_) {
		fellBackToSoftware_ = true;
		if (openDecoder(videoFormat_, configuredWidth_, configuredHeight_, false)) {
			std::lock_guard<std::mutex> lock(statsMutex_);
			stats_.framesReceived++;
			if (decodedAny) {
				stats_.framesDecoded++;
			}
			if (decodedW > 0 && decodedH > 0) {
				stats_.width = decodedW;
				stats_.height = decodedH;
			}
			stats_.hardwareAccelerated = false;
			stats_.zeroCopyActive = false;
			stats_.hwDeviceName = "Software (Fallback)";
			lastStatsHardware_ = false;
			lastStatsZeroCopy_ = false;
			lastStatsFellBack_ = true;
			statsDeviceNameInitialized_ = true;
			stats_.idrRequests++;
			return DR_NEED_IDR;
		}
	}

	if (decodedAny) {
		double decodeMs =
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - decodeStart)
				.count();
		const uint64_t nowMs = steadyMs();
		lastFrameTimeMs_.store(nowMs, std::memory_order_relaxed);

		std::lock_guard<std::mutex> lock(statsMutex_);
		stats_.framesReceived++;
		stats_.framesDecoded++;
		if (decodedW > 0 && decodedH > 0) {
			stats_.width = decodedW;
			stats_.height = decodedH;
		}
		stats_.hardwareAccelerated = usingHardware_;
		stats_.zeroCopyActive = usingZeroCopy_;
		if (!statsDeviceNameInitialized_ || lastStatsHardware_ != usingHardware_ ||
		    lastStatsZeroCopy_ != usingZeroCopy_ || lastStatsFellBack_ != fellBackToSoftware_) {
			if (usingZeroCopy_) {
				stats_.hwDeviceName = hwDeviceNameZeroCopy_;
			} else if (usingHardware_) {
				stats_.hwDeviceName = hwDeviceName_;
			} else {
				stats_.hwDeviceName = fellBackToSoftware_ ? "Software (Fallback)" : "Software";
			}
			lastStatsHardware_ = usingHardware_;
			lastStatsZeroCopy_ = usingZeroCopy_;
			lastStatsFellBack_ = fellBackToSoftware_;
			statsDeviceNameInitialized_ = true;
		}

		// The connection can be idle for half a second before the first packet.
		// Start with that packet, including its initial GPU setup so a short
		// catch-up burst doesn't inflate the first sample. Count N-1 intervals.
		if (!windowStartMs_) {
			windowStartMs_ = steadyMs(decodeStart);
		} else {
			windowFrames_++;
			windowDecodeMsSum_ += decodeMs;
			windowNetReassemblyMsSum_ += netReassemblyMs;
			if (hostEncodeMs > 0.0) {
				windowHostEncodeMsSum_ += hostEncodeMs;
				windowHostEncodeCount_++;
			}
		}

		uint64_t elapsedMs = nowMs - windowStartMs_;
		if (elapsedMs >= 1000 && windowFrames_ > 0) {
			stats_.fps = (static_cast<double>(windowFrames_) * 1000.0) / static_cast<double>(elapsedMs);
			stats_.avgDecodeMs = windowDecodeMsSum_ / static_cast<double>(windowFrames_);
			stats_.avgNetReassemblyMs = windowNetReassemblyMsSum_ / static_cast<double>(windowFrames_);
			if (windowHostEncodeCount_ > 0) {
				stats_.avgHostEncodeMs =
					windowHostEncodeMsSum_ / static_cast<double>(windowHostEncodeCount_);
			}
			windowStartMs_ = nowMs;
			windowFrames_ = 0;
			windowDecodeMsSum_ = 0.0;
			windowHostEncodeMsSum_ = 0.0;
			windowHostEncodeCount_ = 0;
			windowNetReassemblyMsSum_ = 0.0;
		}

		if (corruptFrame) {
			stats_.idrRequests++;
			return DR_NEED_IDR;
		}
	} else if (ret == AVERROR(EAGAIN)) {
		bool needEmptyIdr = false;
		if (hasDecodedAnyFrame_) {
			consecutiveEmptyPackets_++;
			if (consecutiveEmptyPackets_ >= 3) {
				consecutiveEmptyPackets_ = 0;
				needEmptyIdr = true;
			}
		}
		std::lock_guard<std::mutex> lock(statsMutex_);
		stats_.framesReceived++;
		if (needEmptyIdr) {
			stats_.idrRequests++;
			return DR_NEED_IDR;
		}
	} else if (ret != AVERROR_EOF) {
		if ((usingHardware_ || hwFormatDroppedToSoftware_) && !hasDecodedAnyFrame_ && !fellBackToSoftware_) {
			fellBackToSoftware_ = true;
			if (openDecoder(videoFormat_, configuredWidth_, configuredHeight_, false)) {
				std::lock_guard<std::mutex> lock(statsMutex_);
				stats_.framesReceived++;
				stats_.hardwareAccelerated = false;
				stats_.zeroCopyActive = false;
				stats_.hwDeviceName = "Software (Fallback)";
				lastStatsHardware_ = false;
				lastStatsZeroCopy_ = false;
				lastStatsFellBack_ = true;
				statsDeviceNameInitialized_ = true;
				stats_.idrRequests++;
				return DR_NEED_IDR;
			}
		}

		consecutiveErrors_++;
		std::lock_guard<std::mutex> lock(statsMutex_);
		stats_.framesReceived++;
		if (consecutiveErrors_ >= 3) {
			stats_.idrRequests++;
			return DR_NEED_IDR;
		}
	} else {
		std::lock_guard<std::mutex> lock(statsMutex_);
		stats_.framesReceived++;
	}

	return DR_OK;
}

bool VideoDecoder::deliverCpuFrame(AVFrame *srcFrame, bool hdrHint, uint8_t csHint, uint64_t timestampNs,
				   uint32_t &outW, uint32_t &outH)
{
	if (!frameCallback_ || !srcFrame || srcFrame->width <= 0 || srcFrame->height <= 0) {
		return false;
	}

	bool fullRange = (srcFrame->color_range == AVCOL_RANGE_JPEG) ||
			 (srcFrame->format == AV_PIX_FMT_YUVJ420P) || (srcFrame->format == AV_PIX_FMT_YUVJ444P);
	bool isPqHdr = (srcFrame->color_trc == AVCOL_TRC_SMPTE2084) || hdrHint;
	int colorspace = csHint;
	if (isPqHdr || srcFrame->colorspace == AVCOL_SPC_BT2020_NCL || srcFrame->colorspace == AVCOL_SPC_BT2020_CL) {
		colorspace = COLORSPACE_REC_2020;
	} else if (srcFrame->colorspace == AVCOL_SPC_BT709) {
		colorspace = COLORSPACE_REC_709;
	} else if (srcFrame->colorspace == AVCOL_SPC_SMPTE170M || srcFrame->colorspace == AVCOL_SPC_BT470BG) {
		colorspace = COLORSPACE_REC_601;
	}

	AVFrame *outFrame = srcFrame;
	DecodedPixelFormat outFmt = DecodedPixelFormat::BGRA;
	bool needConvert = false;
	AVPixelFormat targetAvFmt = AV_PIX_FMT_BGRA;

	if (convertCpuFallbackToBgra_) {
		if (srcFrame->format == AV_PIX_FMT_BGRA) {
			outFmt = DecodedPixelFormat::BGRA;
		} else {
			needConvert = true;
			targetAvFmt = AV_PIX_FMT_BGRA;
			outFmt = DecodedPixelFormat::BGRA;
		}
	} else {
		switch (static_cast<AVPixelFormat>(srcFrame->format)) {
		case AV_PIX_FMT_NV12:
			outFmt = DecodedPixelFormat::NV12;
			break;
		case AV_PIX_FMT_P010LE:
			outFmt = DecodedPixelFormat::P010;
			break;
		case AV_PIX_FMT_YUV420P:
		case AV_PIX_FMT_YUVJ420P:
			outFmt = DecodedPixelFormat::I420;
			break;
		case AV_PIX_FMT_YUV444P:
		case AV_PIX_FMT_YUVJ444P:
			outFmt = DecodedPixelFormat::I444;
			break;
		case AV_PIX_FMT_YUV422P:
		case AV_PIX_FMT_YUVJ422P:
			outFmt = DecodedPixelFormat::I422;
			break;
		default:
			needConvert = true;
			targetAvFmt = AV_PIX_FMT_NV12;
			outFmt = DecodedPixelFormat::NV12;
			break;
		}
	}

	if (needConvert) {
		auto srcAvFmt = static_cast<AVPixelFormat>(srcFrame->format);
		if (!swsCtx_ || swsSrcW_ != srcFrame->width || swsSrcH_ != srcFrame->height || swsSrcFmt_ != srcAvFmt ||
		    swsDstFmt_ != targetAvFmt || swsCs_ != colorspace || swsFullRange_ != fullRange) {
			if (swsCtx_) {
				sws_freeContext(swsCtx_);
			}
			swsCtx_ = sws_getContext(srcFrame->width, srcFrame->height, srcAvFmt, srcFrame->width,
						 srcFrame->height, targetAvFmt, SWS_FAST_BILINEAR, nullptr, nullptr,
						 nullptr);
			if (!swsCtx_) {
				return false;
			}
			int swsCsCode = (colorspace == COLORSPACE_REC_601) ? SWS_CS_ITU601
					: (colorspace == COLORSPACE_REC_2020 ? SWS_CS_BT2020 : SWS_CS_ITU709);
			const int *invTable = sws_getCoefficients(swsCsCode);
			const int *table = sws_getCoefficients(SWS_CS_DEFAULT);
			sws_setColorspaceDetails(swsCtx_, invTable, fullRange ? 1 : 0, table, 1, 0, 1 << 16, 1 << 16);

			av_frame_unref(convFrame_);
			convFrame_->format = targetAvFmt;
			convFrame_->width = srcFrame->width;
			convFrame_->height = srcFrame->height;
			if (av_frame_get_buffer(convFrame_, 32) < 0) {
				return false;
			}
			swsSrcW_ = srcFrame->width;
			swsSrcH_ = srcFrame->height;
			swsSrcFmt_ = srcAvFmt;
			swsDstFmt_ = targetAvFmt;
			swsCs_ = colorspace;
			swsFullRange_ = fullRange;
		}

		sws_scale(swsCtx_, srcFrame->data, srcFrame->linesize, 0, srcFrame->height, convFrame_->data,
			  convFrame_->linesize);
		outFrame = convFrame_;
	}

	DecodedVideoFrame dvf;
	dvf.width = static_cast<uint32_t>(outFrame->width);
	dvf.height = static_cast<uint32_t>(outFrame->height);
	dvf.format = outFmt;
	for (int i = 0; i < 4; ++i) {
		dvf.data[i] = outFrame->data[i];
		dvf.linesize[i] = static_cast<uint32_t>(outFrame->linesize[i] > 0 ? outFrame->linesize[i] : 0);
	}
	dvf.fullRange = fullRange;
	dvf.hdr = isPqHdr;
	dvf.colorspace = colorspace;
	dvf.timestampNs = timestampNs;

	outW = dvf.width;
	outH = dvf.height;

	frameCallback_(dvf);
	return true;
}

VideoDecoderStats VideoDecoder::stats() const
{
	std::lock_guard<std::mutex> lock(statsMutex_);
	return stats_;
}

uint64_t VideoDecoder::lastFrameTimeMs() const
{
	return lastFrameTimeMs_.load(std::memory_order_relaxed);
}

} // namespace moonlight_obs
