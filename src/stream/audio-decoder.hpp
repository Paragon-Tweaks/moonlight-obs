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
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
}

#include <cstdint>
#include <functional>
#include <vector>

namespace moonlight_obs {

struct DecodedAudioFrame {
	const uint8_t *planes[8] = {};
	uint32_t frames = 0;
	uint32_t sampleRate = 48000;
	int channelCount = 2;
	uint64_t timestampNs = 0;
};

class AudioDecoder {
public:
	using AudioCallback = std::function<void(const DecodedAudioFrame &)>;

	AudioDecoder();
	~AudioDecoder();

	void setAudioCallback(AudioCallback cb);
	void setEnabled(bool enabled);

	// Called from moonlight-common-c AUDIO_RENDERER_CALLBACKS
	int init(int audioConfiguration, const OPUS_MULTISTREAM_CONFIGURATION *opusConfig);
	void cleanup();
	void decodeAndPlaySample(const char *sampleData, int sampleLength);

	// Builds RFC 7845 OpusHead extradata from Moonlight's OPUS_MULTISTREAM_CONFIGURATION (exposed for tests)
	static std::vector<uint8_t> buildOpusHeadExtradata(const OPUS_MULTISTREAM_CONFIGURATION &cfg);

private:
	AudioCallback audioCallback_;
	bool enabled_ = true;
	int channelCount_ = 2;
	int sampleRate_ = 48000;

	AVCodecContext *codecCtx_ = nullptr;
	AVPacket *pkt_ = nullptr;
	AVFrame *frame_ = nullptr;
	std::vector<uint8_t> packetBuf_;
};

} // namespace moonlight_obs
