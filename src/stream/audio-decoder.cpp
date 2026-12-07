/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 moonlight-obs contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "audio-decoder.hpp"

extern "C" {
#include <libavutil/channel_layout.h>
}

#include <chrono>
#include <cstring>

namespace moonlight_obs {

namespace {

uint64_t steadyNowNs()
{
	return static_cast<uint64_t>(
		std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
			.count());
}

void appendLe16(std::vector<uint8_t> &buf, uint16_t v)
{
	buf.push_back(static_cast<uint8_t>(v & 0xFF));
	buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}

void appendLe32(std::vector<uint8_t> &buf, uint32_t v)
{
	buf.push_back(static_cast<uint8_t>(v & 0xFF));
	buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
	buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
	buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

} // namespace

AudioDecoder::AudioDecoder() = default;

AudioDecoder::~AudioDecoder()
{
	cleanup();
}

void AudioDecoder::setAudioCallback(AudioCallback cb)
{
	audioCallback_ = std::move(cb);
}

void AudioDecoder::setEnabled(bool enabled)
{
	enabled_ = enabled;
}

std::vector<uint8_t> AudioDecoder::buildOpusHeadExtradata(const OPUS_MULTISTREAM_CONFIGURATION &cfg)
{
	// RFC 7845 Section 5.1 Identification Header ("OpusHead")
	std::vector<uint8_t> head;
	const char magic[8] = {'O', 'p', 'u', 's', 'H', 'e', 'a', 'd'};
	head.insert(head.end(), magic, magic + 8);
	head.push_back(1);                                          // Version
	head.push_back(static_cast<uint8_t>(cfg.channelCount));     // Channel count
	appendLe16(head, 0);                                        // Pre-skip (0 for live RTP stream)
	appendLe32(head, static_cast<uint32_t>(cfg.sampleRate));    // Input sample rate (48000)
	appendLe16(head, 0);                                        // Output gain

	if (cfg.channelCount <= 2 && cfg.streams <= 1) {
		head.push_back(0); // Channel mapping family 0 (mono/stereo)
	} else {
		// Channel mapping family 255 uses the exact channel mapping array as-is without Vorbis permutation!
		// Moonlight's OPUS_MULTISTREAM_CONFIGURATION.mapping[] already targets SMPTE/Windows/OBS order
		// (FL, FR, C, LFE, BL, BR, SL, SR).
		head.push_back(255);
		head.push_back(static_cast<uint8_t>(cfg.streams));
		head.push_back(static_cast<uint8_t>(cfg.coupledStreams));
		for (int i = 0; i < cfg.channelCount && i < AUDIO_CONFIGURATION_MAX_CHANNEL_COUNT; ++i) {
			head.push_back(cfg.mapping[i]);
		}
	}
	return head;
}

int AudioDecoder::init(int /*audioConfiguration*/, const OPUS_MULTISTREAM_CONFIGURATION *opusConfig)
{
	cleanup();

	if (!enabled_) {
		return 0;
	}
	if (!opusConfig || opusConfig->channelCount <= 0 ||
	    opusConfig->channelCount > AUDIO_CONFIGURATION_MAX_CHANNEL_COUNT) {
		return -1;
	}

	// Prefer FFmpeg's built-in "opus" decoder (outputs AV_SAMPLE_FMT_FLTP directly with zero conversion!)
	const AVCodec *codec = avcodec_find_decoder_by_name("opus");
	if (!codec) {
		codec = avcodec_find_decoder(AV_CODEC_ID_OPUS);
	}
	if (!codec) {
		return -1;
	}

	codecCtx_ = avcodec_alloc_context3(codec);
	pkt_ = av_packet_alloc();
	frame_ = av_frame_alloc();
	if (!codecCtx_ || !pkt_ || !frame_) {
		cleanup();
		return -1;
	}

	channelCount_ = opusConfig->channelCount;
	sampleRate_ = opusConfig->sampleRate > 0 ? opusConfig->sampleRate : 48000;
	samplesPerFrame_ = opusConfig->samplesPerFrame > 0 ? opusConfig->samplesPerFrame : 240;
	silenceBuf_.assign(static_cast<size_t>(samplesPerFrame_), 0.0f);

	codecCtx_->sample_rate = sampleRate_;
	av_channel_layout_default(&codecCtx_->ch_layout, channelCount_);

	std::vector<uint8_t> head = buildOpusHeadExtradata(*opusConfig);
	codecCtx_->extradata =
		static_cast<uint8_t *>(av_mallocz(head.size() + AV_INPUT_BUFFER_PADDING_SIZE));
	if (!codecCtx_->extradata) {
		cleanup();
		return -1;
	}
	std::memcpy(codecCtx_->extradata, head.data(), head.size());
	codecCtx_->extradata_size = static_cast<int>(head.size());

	if (avcodec_open2(codecCtx_, codec, nullptr) < 0) {
		cleanup();
		return -1;
	}

	packetBuf_.reserve(4096);
	return 0;
}

void AudioDecoder::cleanup()
{
	if (codecCtx_) {
		avcodec_free_context(&codecCtx_);
	}
	if (pkt_) {
		av_packet_free(&pkt_);
	}
	if (frame_) {
		av_frame_free(&frame_);
	}
	silenceBuf_.clear();
}

void AudioDecoder::decodeAndPlaySample(const char *sampleData, int sampleLength)
{
	if (!enabled_ || !codecCtx_ || !audioCallback_) {
		return;
	}

	if (!sampleData || sampleLength <= 0) {
		// Packet loss silence concealment: output one frame of zeros so A/V sync never drifts.
		if (samplesPerFrame_ > 0 && !silenceBuf_.empty()) {
			DecodedAudioFrame daf;
			daf.frames = static_cast<uint32_t>(samplesPerFrame_);
			daf.sampleRate = static_cast<uint32_t>(sampleRate_);
			daf.channelCount = channelCount_;
			daf.timestampNs = steadyNowNs();
			int maxCh = daf.channelCount < 8 ? daf.channelCount : 8;
			const auto *zeroBytes = reinterpret_cast<const uint8_t *>(silenceBuf_.data());
			for (int ch = 0; ch < maxCh; ++ch) {
				daf.planes[ch] = zeroBytes;
			}
			audioCallback_(daf);
		}
		return;
	}

	size_t len = static_cast<size_t>(sampleLength);
	if (packetBuf_.size() < len + AV_INPUT_BUFFER_PADDING_SIZE) {
		packetBuf_.resize(len + AV_INPUT_BUFFER_PADDING_SIZE);
	}
	std::memcpy(packetBuf_.data(), sampleData, len);
	std::memset(packetBuf_.data() + len, 0, AV_INPUT_BUFFER_PADDING_SIZE);

	av_packet_unref(pkt_);
	pkt_->data = packetBuf_.data();
	pkt_->size = sampleLength;

	if (avcodec_send_packet(codecCtx_, pkt_) < 0) {
		return;
	}

	while (avcodec_receive_frame(codecCtx_, frame_) == 0) {
		if (frame_->nb_samples > 0 && frame_->format == AV_SAMPLE_FMT_FLTP) {
			if (frame_->nb_samples != samplesPerFrame_) {
				samplesPerFrame_ = frame_->nb_samples;
				silenceBuf_.assign(static_cast<size_t>(samplesPerFrame_), 0.0f);
			}
			DecodedAudioFrame daf;
			daf.frames = static_cast<uint32_t>(frame_->nb_samples);
			daf.sampleRate = static_cast<uint32_t>(frame_->sample_rate > 0 ? frame_->sample_rate
										       : sampleRate_);
			daf.channelCount = frame_->ch_layout.nb_channels > 0 ? frame_->ch_layout.nb_channels
									     : channelCount_;
			daf.timestampNs = steadyNowNs();
			int maxCh = daf.channelCount < 8 ? daf.channelCount : 8;
			for (int ch = 0; ch < maxCh; ++ch) {
				daf.planes[ch] = frame_->extended_data[ch];
			}
			audioCallback_(daf);
		}
		av_frame_unref(frame_);
	}
}

} // namespace moonlight_obs
