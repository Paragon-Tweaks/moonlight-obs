/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 moonlight-obs contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "identity-manager.hpp"
#include "plugin-config.hpp"

#include <mbedtls/asn1.h>
#include <mbedtls/bignum.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/pk.h>
#include <mbedtls/rsa.h>
#include <mbedtls/version.h>
#include <mbedtls/x509_crt.h>
#if MBEDTLS_VERSION_MAJOR >= 3
#include <psa/crypto.h>
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#endif

#include <cstdio>
#include <cstring>
#include <ctime>

namespace moonlight_obs {

namespace {

std::string mbedtlsErrorString(int err)
{
	char buf[256] = {};
	mbedtls_strerror(err, buf, sizeof(buf));
	return std::string(buf);
}

std::string formatAsn1UtcTime(std::time_t t)
{
	std::tm utc = {};
#ifdef _WIN32
	gmtime_s(&utc, &t);
#else
	gmtime_r(&t, &utc);
#endif
	char buf[32] = {};
	std::snprintf(buf, sizeof(buf), "%04d%02d%02d%02d%02d%02d", utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
		      utc.tm_hour, utc.tm_min, utc.tm_sec);
	return std::string(buf);
}

struct RngContext {
	mbedtls_entropy_context entropy;
	mbedtls_ctr_drbg_context ctrDrbg;
	bool valid = false;

	RngContext(const char *pers)
	{
		mbedtls_entropy_init(&entropy);
		mbedtls_ctr_drbg_init(&ctrDrbg);
		int ret = mbedtls_ctr_drbg_seed(&ctrDrbg, mbedtls_entropy_func, &entropy,
						reinterpret_cast<const unsigned char *>(pers), std::strlen(pers));
		valid = (ret == 0);
	}

	~RngContext()
	{
		mbedtls_ctr_drbg_free(&ctrDrbg);
		mbedtls_entropy_free(&entropy);
	}
};

} // namespace

IdentityManager &IdentityManager::instance()
{
	static IdentityManager inst;
	return inst;
}

bool IdentityManager::ensureInitialized(std::string *errorOut)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (initialized_) {
		return true;
	}

#if MBEDTLS_VERSION_MAJOR >= 3
	psa_crypto_init();
#endif

	auto &cfg = PluginConfig::instance();
	certPem_ = cfg.clientCertPem();
	keyPem_ = cfg.clientKeyPem();
	uniqueId_ = cfg.uniqueId();

	bool needSave = false;
	if (!validateCredentials(certPem_, keyPem_)) {
		if (!generateCredentialsLocked(errorOut)) {
			return false;
		}
		needSave = true;
	}

	if (uniqueId_.empty()) {
		auto bytes = randomBytes(8);
		if (bytes.size() != 8) {
			if (errorOut) {
				*errorOut = "Secure random number generator unavailable";
			}
			return false;
		}
		uniqueId_ = toHex(bytes);
		needSave = true;
	}

	if (needSave) {
		cfg.setIdentity(uniqueId_, certPem_, keyPem_);
	}

	initialized_ = true;
	return true;
}

bool IdentityManager::reload(std::string *errorOut)
{
	{
		std::lock_guard<std::mutex> lock(mutex_);
		initialized_ = false;
		uniqueId_.clear();
		certPem_.clear();
		keyPem_.clear();
	}
	return ensureInitialized(errorOut);
}

bool IdentityManager::validateCredentials(const std::string &certPem, const std::string &keyPem)
{
	if (certPem.empty() || keyPem.empty()) {
		return false;
	}

	RngContext rng("moonlight-obs-validate");
	if (!rng.valid) {
		return false;
	}

	mbedtls_x509_crt crt;
	mbedtls_pk_context pk;
	mbedtls_x509_crt_init(&crt);
	mbedtls_pk_init(&pk);

	int retCert = mbedtls_x509_crt_parse(&crt, reinterpret_cast<const unsigned char *>(certPem.c_str()),
					     certPem.size() + 1);
#if MBEDTLS_VERSION_MAJOR >= 3
	int retKey = mbedtls_pk_parse_key(&pk, reinterpret_cast<const unsigned char *>(keyPem.c_str()),
					  keyPem.size() + 1, nullptr, 0, mbedtls_ctr_drbg_random, &rng.ctrDrbg);
#else
	int retKey = mbedtls_pk_parse_key(&pk, reinterpret_cast<const unsigned char *>(keyPem.c_str()),
					  keyPem.size() + 1, nullptr, 0);
#endif

	bool ok = (retCert == 0 && retKey == 0);
	if (ok) {
#if MBEDTLS_VERSION_MAJOR >= 3
		ok = (mbedtls_pk_check_pair(&crt.pk, &pk, mbedtls_ctr_drbg_random, &rng.ctrDrbg) == 0);
#else
		ok = (mbedtls_pk_check_pair(&crt.pk, &pk) == 0);
#endif
	}

	mbedtls_x509_crt_free(&crt);
	mbedtls_pk_free(&pk);
	return ok;
}

bool IdentityManager::generateCredentialsLocked(std::string *errorOut)
{
	RngContext rng("moonlight-obs-keygen");
	if (!rng.valid) {
		if (errorOut) {
			*errorOut = "Failed to initialize MbedTLS CTR-DRBG RNG";
		}
		return false;
	}

	mbedtls_pk_context key;
	mbedtls_x509write_cert crt;
	mbedtls_pk_init(&key);
	mbedtls_x509write_crt_init(&crt);

	auto cleanup = [&]() {
		mbedtls_x509write_crt_free(&crt);
		mbedtls_pk_free(&key);
	};

	int ret = mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_RSA));
	if (ret != 0) {
		if (errorOut) {
			*errorOut = "mbedtls_pk_setup failed: " + mbedtlsErrorString(ret);
		}
		cleanup();
		return false;
	}

	// RSA-2048 matches GameStream/Sunshine/Apollo requirements and generates quickly.
	ret = mbedtls_rsa_gen_key(mbedtls_pk_rsa(key), mbedtls_ctr_drbg_random, &rng.ctrDrbg, 2048, 65537);
	if (ret != 0) {
		if (errorOut) {
			*errorOut = "mbedtls_rsa_gen_key failed: " + mbedtlsErrorString(ret);
		}
		cleanup();
		return false;
	}

	mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
	mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
	mbedtls_x509write_crt_set_subject_key(&crt, &key);
	mbedtls_x509write_crt_set_issuer_key(&crt, &key);

	ret = mbedtls_x509write_crt_set_subject_name(&crt, "CN=NVIDIA GameStream Client");
	if (ret == 0) {
		ret = mbedtls_x509write_crt_set_issuer_name(&crt, "CN=NVIDIA GameStream Client");
	}
	if (ret != 0) {
		if (errorOut) {
			*errorOut = "Failed to set X.509 subject/issuer: " + mbedtlsErrorString(ret);
		}
		cleanup();
		return false;
	}

	unsigned char serialBytes[1] = {0x01};
#if MBEDTLS_VERSION_MAJOR >= 3
	ret = mbedtls_x509write_crt_set_serial_raw(&crt, serialBytes, sizeof(serialBytes));
#else
	mbedtls_mpi serialMpi;
	mbedtls_mpi_init(&serialMpi);
	ret = mbedtls_mpi_read_binary(&serialMpi, serialBytes, sizeof(serialBytes));
	if (ret == 0) {
		ret = mbedtls_x509write_crt_set_serial(&crt, &serialMpi);
	}
	mbedtls_mpi_free(&serialMpi);
#endif
	if (ret != 0) {
		if (errorOut) {
			*errorOut = "Failed to set X.509 serial: " + mbedtlsErrorString(ret);
		}
		cleanup();
		return false;
	}

	// Start 1 day before now for clock-skew tolerance; valid for 20 years.
	std::time_t now = std::time(nullptr);
	std::string notBefore = formatAsn1UtcTime(now - 86400);
	std::string notAfter = formatAsn1UtcTime(now + 86400LL * 365 * 20);
	ret = mbedtls_x509write_crt_set_validity(&crt, notBefore.c_str(), notAfter.c_str());
	if (ret != 0) {
		if (errorOut) {
			*errorOut = "Failed to set X.509 validity: " + mbedtlsErrorString(ret);
		}
		cleanup();
		return false;
	}

	unsigned char certBuf[4096] = {};
	ret = mbedtls_x509write_crt_pem(&crt, certBuf, sizeof(certBuf), mbedtls_ctr_drbg_random, &rng.ctrDrbg);
	if (ret != 0) {
		if (errorOut) {
			*errorOut = "mbedtls_x509write_crt_pem failed: " + mbedtlsErrorString(ret);
		}
		cleanup();
		return false;
	}

	unsigned char keyBuf[4096] = {};
	ret = mbedtls_pk_write_key_pem(&key, keyBuf, sizeof(keyBuf));
	if (ret != 0) {
		if (errorOut) {
			*errorOut = "mbedtls_pk_write_key_pem failed: " + mbedtlsErrorString(ret);
		}
		cleanup();
		return false;
	}

	certPem_ = reinterpret_cast<const char *>(certBuf);
	keyPem_ = reinterpret_cast<const char *>(keyBuf);
	cleanup();

	if (!validateCredentials(certPem_, keyPem_)) {
		if (errorOut) {
			*errorOut = "Newly generated credentials failed self-validation";
		}
		return false;
	}
	return true;
}

std::string IdentityManager::uniqueId() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return uniqueId_;
}

std::string IdentityManager::certPem() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return certPem_;
}

std::string IdentityManager::keyPem() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return keyPem_;
}

std::vector<uint8_t> IdentityManager::extractCertSignatureFromPem(const std::string &pemCert)
{
	if (pemCert.empty()) {
		return {};
	}

	mbedtls_x509_crt crt;
	mbedtls_x509_crt_init(&crt);

	int ret = mbedtls_x509_crt_parse(&crt, reinterpret_cast<const unsigned char *>(pemCert.c_str()),
					 pemCert.size() + 1);
	if (ret != 0) {
		mbedtls_x509_crt_free(&crt);
		return {};
	}

	// Walk DER X.509 Certificate ::= SEQUENCE { tbsCertificate, signatureAlgorithm, signatureValue BIT STRING }
	unsigned char *p = crt.raw.p;
	const unsigned char *end = crt.raw.p + crt.raw.len;
	size_t len = 0;
	std::vector<uint8_t> sig;

	if (mbedtls_asn1_get_tag(&p, end, &len, MBEDTLS_ASN1_CONSTRUCTED | MBEDTLS_ASN1_SEQUENCE) == 0) {
		const unsigned char *seqEnd = p + len;
		if (mbedtls_asn1_get_tag(&p, seqEnd, &len, MBEDTLS_ASN1_CONSTRUCTED | MBEDTLS_ASN1_SEQUENCE) == 0) {
			p += len; // skip tbsCertificate
			if (mbedtls_asn1_get_tag(&p, seqEnd, &len,
						 MBEDTLS_ASN1_CONSTRUCTED | MBEDTLS_ASN1_SEQUENCE) == 0) {
				p += len; // skip signatureAlgorithm
				if (mbedtls_asn1_get_bitstring_null(&p, seqEnd, &len) == 0 && p + len <= seqEnd) {
					sig.assign(p, p + len);
				}
			}
		}
	}

	mbedtls_x509_crt_free(&crt);
	return sig;
}

std::vector<uint8_t> IdentityManager::extractCertDerFromPem(const std::string &pemCert)
{
	if (pemCert.empty()) {
		return {};
	}
	mbedtls_x509_crt crt;
	mbedtls_x509_crt_init(&crt);
	int ret = mbedtls_x509_crt_parse(&crt, reinterpret_cast<const unsigned char *>(pemCert.c_str()),
					 pemCert.size() + 1);
	std::vector<uint8_t> der;
	if (ret == 0 && crt.raw.p && crt.raw.len > 0) {
		der.assign(crt.raw.p, crt.raw.p + crt.raw.len);
	}
	mbedtls_x509_crt_free(&crt);
	return der;
}

bool IdentityManager::isValidPemCertificate(const std::string &pemCert)
{
	return !extractCertDerFromPem(pemCert).empty();
}

std::vector<uint8_t> IdentityManager::randomBytes(size_t count)
{
	// Fails closed: returns an EMPTY vector (never zero-filled bytes) if no secure RNG is available.
	std::vector<uint8_t> out(count);
	if (count == 0) {
		return out;
	}
#ifdef _WIN32
	if (count <= 0xFFFFFFFFu &&
	    BCRYPT_SUCCESS(BCryptGenRandom(nullptr, out.data(), static_cast<ULONG>(out.size()),
					   BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
		return out;
	}
#endif
	RngContext rng("moonlight-obs-rand");
	if (rng.valid && mbedtls_ctr_drbg_random(&rng.ctrDrbg, out.data(), out.size()) == 0) {
		return out;
	}
	return {};
}

std::string IdentityManager::toHex(const uint8_t *data, size_t len)
{
	static constexpr char kHex[] = "0123456789abcdef";
	std::string out;
	out.reserve(len * 2);
	for (size_t i = 0; i < len; ++i) {
		out.push_back(kHex[(data[i] >> 4) & 0x0F]);
		out.push_back(kHex[data[i] & 0x0F]);
	}
	return out;
}

std::string IdentityManager::toHex(const std::vector<uint8_t> &data)
{
	return toHex(data.data(), data.size());
}

std::string IdentityManager::toHex(const std::string &str)
{
	return toHex(reinterpret_cast<const uint8_t *>(str.data()), str.size());
}

std::vector<uint8_t> IdentityManager::fromHex(const std::string &hex)
{
	std::vector<uint8_t> out;
	out.reserve(hex.size() / 2);
	auto nibble = [](char c) -> int {
		if (c >= '0' && c <= '9')
			return c - '0';
		if (c >= 'a' && c <= 'f')
			return 10 + (c - 'a');
		if (c >= 'A' && c <= 'F')
			return 10 + (c - 'A');
		return -1;
	};
	for (size_t i = 0; i + 1 < hex.size(); i += 2) {
		int hi = nibble(hex[i]);
		int lo = nibble(hex[i + 1]);
		if (hi < 0 || lo < 0) {
			return {};
		}
		out.push_back(static_cast<uint8_t>((hi << 4) | lo));
	}
	return out;
}

std::string IdentityManager::generatePairingPin()
{
	// Rejection sampling keeps all 10000 PINs uniformly likely. Returns "" if secure randomness is unavailable
	// (NvPairingManager::pair() rejects any PIN that is not exactly 4 digits).
	constexpr uint32_t kLimit = 0xFFFFFFFFu - (0xFFFFFFFFu % 10000u);
	for (int attempt = 0; attempt < 16; ++attempt) {
		auto bytes = randomBytes(4);
		if (bytes.size() != 4) {
			return {};
		}
		uint32_t val = (static_cast<uint32_t>(bytes[0]) << 24) | (static_cast<uint32_t>(bytes[1]) << 16) |
			       (static_cast<uint32_t>(bytes[2]) << 8) | static_cast<uint32_t>(bytes[3]);
		if (val >= kLimit) {
			continue;
		}
		char buf[8] = {};
		std::snprintf(buf, sizeof(buf), "%04u", val % 10000u);
		return std::string(buf);
	}
	return {};
}

std::string IdentityManager::generateRequestUuid()
{
	auto bytes = randomBytes(16);
	return toHex(bytes);
}

} // namespace moonlight_obs
