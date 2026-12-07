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

#include "nv-http.hpp"

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace moonlight_obs {

enum class PairState {
	Paired,
	PinWrong,
	AlreadyInProgress,
	Cancelled,
	Failed,
};

struct PairResult {
	PairState state = PairState::Failed;
	std::string serverCertPem;
	ServerInfo serverInfo;
	std::string errorMessage;
};

class NvPairingManager {
public:
	// Executes the full 5-stage GameStream/Sunshine/Apollo PIN pairing handshake.
	// Blocks on Stage 1 until the user enters `pin` in Sunshine/Apollo Web UI or `cancelFlag` is set.
	static PairResult pair(const std::string &hostAddress, uint16_t httpPort, const std::string &pin,
			       const std::atomic<bool> *cancelFlag = nullptr);

	// Crypto primitives exposed for unit testing
	static std::vector<uint8_t> hashBytes(bool useSha256, const std::vector<uint8_t> &input);
	static std::vector<uint8_t> aes128EcbCrypt(bool encrypt, const std::vector<uint8_t> &input,
						   const std::vector<uint8_t> &key16);
	static std::vector<uint8_t> signDataRsaSha256(const std::vector<uint8_t> &data, const std::string &keyPem);
	static bool verifySignatureWithPemCert(const std::vector<uint8_t> &data, const std::vector<uint8_t> &signature,
					       const std::string &certPem);
};

} // namespace moonlight_obs
