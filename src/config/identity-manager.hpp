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

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace moonlight_obs {

class IdentityManager {
public:
	static IdentityManager &instance();

	// Loads credentials from PluginConfig or generates & persists new ones.
	bool ensureInitialized(std::string *errorOut = nullptr);

	// Reloads from PluginConfig (useful in unit tests after loading a new config file).
	bool reload(std::string *errorOut = nullptr);

	std::string uniqueId() const;
	std::string certPem() const;
	std::string keyPem() const;

	// Returns raw X.509 signatureValue bytes from any PEM certificate (matches OpenSSL X509_get0_signature).
	static std::vector<uint8_t> extractCertSignatureFromPem(const std::string &pemCert);

	// Returns raw DER bytes of a PEM certificate (used for byte-exact TLS server cert pinning).
	static std::vector<uint8_t> extractCertDerFromPem(const std::string &pemCert);

	// Validates whether a PEM certificate parses cleanly.
	static bool isValidPemCertificate(const std::string &pemCert);

	// Cryptographically secure random bytes.
	static std::vector<uint8_t> randomBytes(size_t count);

	// Utility hex encoders/decoders.
	static std::string toHex(const uint8_t *data, size_t len);
	static std::string toHex(const std::vector<uint8_t> &data);
	static std::string toHex(const std::string &str);
	static std::vector<uint8_t> fromHex(const std::string &hex);

	// Generate a random 4-digit pairing PIN ("0000".."9999").
	static std::string generatePairingPin();

	// Generate a random RFC 4122-style 32-hex-char UUID for GameStream query params.
	static std::string generateRequestUuid();

private:
	IdentityManager() = default;
	bool generateCredentialsLocked(std::string *errorOut);
	static bool validateCredentials(const std::string &certPem, const std::string &keyPem);

	mutable std::mutex mutex_;
	bool initialized_ = false;
	std::string uniqueId_;
	std::string certPem_;
	std::string keyPem_;
};

} // namespace moonlight_obs
