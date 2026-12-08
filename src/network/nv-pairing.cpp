/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 moonlight-obs contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "nv-pairing.hpp"
#include "config/identity-manager.hpp"

#include <mbedtls/aes.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/md.h>
#include <mbedtls/pk.h>
#include <mbedtls/version.h>
#include <mbedtls/x509_crt.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>

namespace moonlight_obs {

namespace {

constexpr int kPairStageTimeoutMs = 10000;
// Stage 1 waits for the user to type the PIN on the Gaming PC, but a stalled/rogue host must never hang the
// pairing worker forever: enforce an overall 120 second deadline.
constexpr int kPairStage1TimeoutMs = 120000;
constexpr int kPairCleanupTimeoutMs = 1000;
constexpr int kPairStage5MaxAttempts = 3;
constexpr int kPairStage5RetryDelayMs = 250;
constexpr int kPairStage0RetryDelayMs = 500;

bool sleepCancellableMs(int totalMs, const std::atomic<bool> *cancelFlag)
{
	constexpr int kSliceMs = 25;
	int remaining = totalMs;
	while (remaining > 0) {
		if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
			return false;
		}
		int step = std::min(remaining, kSliceMs);
		std::this_thread::sleep_for(std::chrono::milliseconds(step));
		remaining -= step;
	}
	return !(cancelFlag && cancelFlag->load(std::memory_order_relaxed));
}

bool isRetryableStage5Error(NvHttpErrorCode code)
{
	return code == NvHttpErrorCode::ConnectFailed || code == NvHttpErrorCode::TlsError ||
	       code == NvHttpErrorCode::CertMismatch || code == NvHttpErrorCode::Timeout;
}

std::vector<uint8_t> computeDigest(mbedtls_md_type_t mdType, const std::vector<uint8_t> &input)
{
	const mbedtls_md_info_t *info = mbedtls_md_info_from_type(mdType);
	if (!info) {
		return {};
	}
	std::vector<uint8_t> out(mbedtls_md_get_size(info));
	if (mbedtls_md(info, input.data(), input.size(), out.data()) != 0) {
		return {};
	}
	return out;
}

} // namespace

std::vector<uint8_t> NvPairingManager::hashBytes(bool useSha256, const std::vector<uint8_t> &input)
{
	return computeDigest(useSha256 ? MBEDTLS_MD_SHA256 : MBEDTLS_MD_SHA1, input);
}

std::vector<uint8_t> NvPairingManager::aes128EcbCrypt(bool encrypt, const std::vector<uint8_t> &input,
						      const std::vector<uint8_t> &key16)
{
	if (input.empty() || (input.size() % 16) != 0 || key16.size() != 16) {
		return {};
	}

	mbedtls_aes_context aes;
	mbedtls_aes_init(&aes);
	int ret = encrypt ? mbedtls_aes_setkey_enc(&aes, key16.data(), 128)
			  : mbedtls_aes_setkey_dec(&aes, key16.data(), 128);
	if (ret != 0) {
		mbedtls_aes_free(&aes);
		return {};
	}

	std::vector<uint8_t> out(input.size());
	int mode = encrypt ? MBEDTLS_AES_ENCRYPT : MBEDTLS_AES_DECRYPT;
	for (size_t off = 0; off < input.size(); off += 16) {
		if (mbedtls_aes_crypt_ecb(&aes, mode, input.data() + off, out.data() + off) != 0) {
			mbedtls_aes_free(&aes);
			return {};
		}
	}

	mbedtls_aes_free(&aes);
	return out;
}

std::vector<uint8_t> NvPairingManager::signDataRsaSha256(const std::vector<uint8_t> &data, const std::string &keyPem)
{
	auto digest = computeDigest(MBEDTLS_MD_SHA256, data);
	if (digest.empty()) {
		return {};
	}

	mbedtls_entropy_context entropy;
	mbedtls_ctr_drbg_context ctrDrbg;
	mbedtls_pk_context pk;
	mbedtls_entropy_init(&entropy);
	mbedtls_ctr_drbg_init(&ctrDrbg);
	mbedtls_pk_init(&pk);

	const char *pers = "moonlight-obs-sign";
	std::vector<uint8_t> sig;

	if (mbedtls_ctr_drbg_seed(&ctrDrbg, mbedtls_entropy_func, &entropy,
				  reinterpret_cast<const unsigned char *>(pers), std::strlen(pers)) == 0 &&
#if MBEDTLS_VERSION_MAJOR >= 3
	    mbedtls_pk_parse_key(&pk, reinterpret_cast<const unsigned char *>(keyPem.c_str()), keyPem.size() + 1,
				 nullptr, 0, mbedtls_ctr_drbg_random, &ctrDrbg) == 0) {
		unsigned char sigBuf[MBEDTLS_PK_SIGNATURE_MAX_SIZE] = {};
		size_t sigLen = 0;
		if (mbedtls_pk_sign(&pk, MBEDTLS_MD_SHA256, digest.data(), digest.size(), sigBuf, sizeof(sigBuf),
				    &sigLen, mbedtls_ctr_drbg_random, &ctrDrbg) == 0) {
			sig.assign(sigBuf, sigBuf + sigLen);
		}
	}
#else
	    mbedtls_pk_parse_key(&pk, reinterpret_cast<const unsigned char *>(keyPem.c_str()), keyPem.size() + 1,
				 nullptr, 0) == 0) {
		unsigned char sigBuf[MBEDTLS_MPI_MAX_SIZE] = {};
		size_t sigLen = 0;
		if (mbedtls_pk_sign(&pk, MBEDTLS_MD_SHA256, digest.data(), digest.size(), sigBuf, &sigLen,
				    mbedtls_ctr_drbg_random, &ctrDrbg) == 0) {
			sig.assign(sigBuf, sigBuf + sigLen);
		}
	}
#endif

	mbedtls_pk_free(&pk);
	mbedtls_ctr_drbg_free(&ctrDrbg);
	mbedtls_entropy_free(&entropy);
	return sig;
}

bool NvPairingManager::verifySignatureWithPemCert(const std::vector<uint8_t> &data,
						  const std::vector<uint8_t> &signature, const std::string &certPem)
{
	if (signature.empty() || certPem.empty()) {
		return false;
	}

	mbedtls_x509_crt crt;
	mbedtls_x509_crt_init(&crt);
	if (mbedtls_x509_crt_parse(&crt, reinterpret_cast<const unsigned char *>(certPem.c_str()),
				   certPem.size() + 1) != 0) {
		mbedtls_x509_crt_free(&crt);
		return false;
	}

	// Try SHA-256 first (Sunshine/GFE standard), then SHA-384 / SHA-512 fallbacks (matching moonlight-qt)
	constexpr mbedtls_md_type_t kAlgos[] = {MBEDTLS_MD_SHA256, MBEDTLS_MD_SHA384, MBEDTLS_MD_SHA512};
	bool verified = false;
	for (mbedtls_md_type_t alg : kAlgos) {
		auto digest = computeDigest(alg, data);
		if (!digest.empty() &&
		    mbedtls_pk_verify(&crt.pk, alg, digest.data(), digest.size(), signature.data(), signature.size()) ==
			    0) {
			verified = true;
			break;
		}
	}

	mbedtls_x509_crt_free(&crt);
	return verified;
}

PairResult NvPairingManager::pair(const std::string &hostAddress, uint16_t httpPort, const std::string &pin,
				  const std::atomic<bool> *cancelFlag)
{
	PairResult result;

	// The PIN must be exactly 4 ASCII digits (an empty PIN means secure RNG failed; fail closed).
	if (pin.size() != 4 || !std::all_of(pin.begin(), pin.end(), [](char c) { return c >= '0' && c <= '9'; })) {
		result.state = PairState::Failed;
		result.errorMessage = "Could not generate a secure pairing PIN";
		return result;
	}

	std::string idErr;
	if (!IdentityManager::instance().ensureInitialized(&idErr)) {
		result.state = PairState::Failed;
		result.errorMessage = "Identity initialization failed: " + idErr;
		return result;
	}

	const uint16_t effectivePort = httpPort ? httpPort : NvHttp::kDefaultHttpPort;
	NvHttp http(hostAddress, effectivePort, 0, "", true);

	// Step 0: Probe HTTP /serverinfo to discover appversion, HttpsPort, and server type.
	// Retry once briefly on ConnectFailed in case Sunshine just restarted after optimizing settings.
	ServerInfo info;
	NvHttpResult infoRes = http.getServerInfo(info, false, cancelFlag);
	if (!infoRes.ok() && infoRes.code == NvHttpErrorCode::ConnectFailed &&
	    sleepCancellableMs(kPairStage0RetryDelayMs, cancelFlag)) {
		infoRes = http.getServerInfo(info, false, cancelFlag);
	}
	if (!infoRes.ok()) {
		result.state = (infoRes.code == NvHttpErrorCode::Cancelled) ? PairState::Cancelled : PairState::Failed;
		if (result.state == PairState::Cancelled) {
			result.errorMessage = "Pairing cancelled";
		} else {
			result.errorMessage = "Could not reach Gaming PC at " + hostAddress + ":" +
					      std::to_string(effectivePort) + " (" + infoRes.errorMessage +
					      "). Make sure Sunshine is running and Windows Firewall allows local connections.";
		}
		return result;
	}

	http.setUseTrueUid(!info.isNvidiaServerSoftware);
	http.setHttpsPort(info.httpsPort);
	result.serverInfo = info;

	// Always use SHA-256 pairing (all Sunshine, Apollo, and modern GameStream hosts support SHA-256),
	// eliminating any unauthenticated serverinfo-based downgrade to SHA-1.
	constexpr bool useSha256 = true;
	constexpr size_t hashLen = 32;

	// Derive 16-byte AES-128-ECB key from random 16-byte salt + ASCII PIN
	std::vector<uint8_t> salt = IdentityManager::randomBytes(16);
	if (salt.size() != 16) {
		result.state = PairState::Failed;
		result.errorMessage = "Secure random number generator unavailable";
		return result;
	}
	std::vector<uint8_t> saltedPin = salt;
	saltedPin.insert(saltedPin.end(), pin.begin(), pin.end());

	std::vector<uint8_t> aesKey = hashBytes(useSha256, saltedPin);
	aesKey.resize(16);

	std::string clientCertPem = IdentityManager::instance().certPem();
	std::string clientKeyPem = IdentityManager::instance().keyPem();
	std::vector<uint8_t> clientCertSig = IdentityManager::extractCertSignatureFromPem(clientCertPem);
	if (clientCertSig.empty()) {
		result.state = PairState::Failed;
		result.errorMessage = "Failed to extract client certificate signature";
		return result;
	}

	auto failAndUnpair = [&](PairState st, const std::string &msg, bool shouldUnpair = true) -> PairResult {
		if (shouldUnpair && st != PairState::Cancelled && st != PairState::AlreadyInProgress) {
			http.unpair(cancelFlag, kPairCleanupTimeoutMs);
		}
		result.state = st;
		result.errorMessage = msg;
		return result;
	};

	// Stage 1: getservercert (long 120s deadline so user has time to type PIN in Sunshine/Apollo Web UI)
	std::string stage1Args = "devicename=roth&updateState=1&phrase=getservercert&salt=" +
				 IdentityManager::toHex(salt) + "&clientcert=" + IdentityManager::toHex(clientCertPem);

	NvHttpResult s1 = http.rawGet(false, "pair", stage1Args, kPairStage1TimeoutMs, cancelFlag);
	if (!s1.ok()) {
		return failAndUnpair(s1.code == NvHttpErrorCode::Cancelled ? PairState::Cancelled : PairState::Failed,
				     "Pairing stage #1 network error: " + s1.errorMessage, false);
	}
	NvHttpResult s1Xml = NvHttp::verifyXmlResponseStatus(s1.body);
	if (!s1Xml.ok()) {
		if (s1Xml.statusCode == 409) {
			return failAndUnpair(PairState::AlreadyInProgress,
					     "A previous pairing request is still open on the Gaming PC", false);
		}
		return failAndUnpair(PairState::Failed, "Pairing stage #1 rejected: " + s1Xml.errorMessage);
	}
	if (NvHttp::getXmlString(s1.body, "paired") != "1") {
		return failAndUnpair(PairState::Failed, "Host rejected pairing at stage #1");
	}

	std::vector<uint8_t> plainCertBytes = NvHttp::getXmlHexBytes(s1.body, "plaincert");
	if (plainCertBytes.empty()) {
		return failAndUnpair(PairState::AlreadyInProgress,
				     "Another pairing attempt is already in progress on the host");
	}
	std::string serverCertPem(reinterpret_cast<const char *>(plainCertBytes.data()), plainCertBytes.size());
	if (!IdentityManager::isValidPemCertificate(serverCertPem)) {
		return failAndUnpair(PairState::Failed, "Host returned an unreadable server certificate");
	}
	std::vector<uint8_t> serverCertSig = IdentityManager::extractCertSignatureFromPem(serverCertPem);
	if (serverCertSig.empty()) {
		return failAndUnpair(PairState::Failed, "Failed to extract server certificate signature");
	}

	// Pin the server certificate for Stage 5 HTTPS verification
	http.setServerCertPem(serverCertPem);

	// Stage 2: clientchallenge
	std::vector<uint8_t> randomChallenge = IdentityManager::randomBytes(16);
	if (randomChallenge.size() != 16) {
		return failAndUnpair(PairState::Failed, "Secure random number generator unavailable");
	}
	std::vector<uint8_t> encChallenge = aes128EcbCrypt(true, randomChallenge, aesKey);
	std::string stage2Args = "devicename=roth&updateState=1&clientchallenge=" + IdentityManager::toHex(encChallenge);

	NvHttpResult s2 = http.rawGet(false, "pair", stage2Args, kPairStageTimeoutMs, cancelFlag);
	if (!s2.ok()) {
		return failAndUnpair(s2.code == NvHttpErrorCode::Cancelled ? PairState::Cancelled : PairState::Failed,
				     "Pairing stage #2 error: " + s2.errorMessage);
	}
	NvHttpResult s2Xml = NvHttp::verifyXmlResponseStatus(s2.body);
	if (!s2Xml.ok() || NvHttp::getXmlString(s2.body, "paired") != "1") {
		return failAndUnpair(PairState::Failed, "Host rejected pairing at stage #2");
	}

	std::vector<uint8_t> encChallengeResp = NvHttp::getXmlHexBytes(s2.body, "challengeresponse");
	std::vector<uint8_t> challengeRespData = aes128EcbCrypt(false, encChallengeResp, aesKey);
	if (challengeRespData.size() < hashLen + 16) {
		return failAndUnpair(PairState::Failed, "Invalid challengeresponse size at stage #2");
	}

	std::vector<uint8_t> serverResponse(challengeRespData.begin(), challengeRespData.begin() + hashLen);
	std::vector<uint8_t> serverChallenge(challengeRespData.begin() + hashLen,
					     challengeRespData.begin() + hashLen + 16);

	// Stage 3: serverchallengeresp
	std::vector<uint8_t> clientSecret = IdentityManager::randomBytes(16);
	if (clientSecret.size() != 16) {
		return failAndUnpair(PairState::Failed, "Secure random number generator unavailable");
	}
	std::vector<uint8_t> challengeRespInput;
	challengeRespInput.reserve(16 + clientCertSig.size() + 16);
	challengeRespInput.insert(challengeRespInput.end(), serverChallenge.begin(), serverChallenge.end());
	challengeRespInput.insert(challengeRespInput.end(), clientCertSig.begin(), clientCertSig.end());
	challengeRespInput.insert(challengeRespInput.end(), clientSecret.begin(), clientSecret.end());

	std::vector<uint8_t> paddedHash = hashBytes(useSha256, challengeRespInput);
	paddedHash.resize(32, 0);
	std::vector<uint8_t> encChallengeRespHash = aes128EcbCrypt(true, paddedHash, aesKey);

	std::string stage3Args =
		"devicename=roth&updateState=1&serverchallengeresp=" + IdentityManager::toHex(encChallengeRespHash);
	NvHttpResult s3 = http.rawGet(false, "pair", stage3Args, kPairStageTimeoutMs, cancelFlag);
	if (!s3.ok()) {
		return failAndUnpair(s3.code == NvHttpErrorCode::Cancelled ? PairState::Cancelled : PairState::Failed,
				     "Pairing stage #3 error: " + s3.errorMessage);
	}
	NvHttpResult s3Xml = NvHttp::verifyXmlResponseStatus(s3.body);
	if (!s3Xml.ok() || NvHttp::getXmlString(s3.body, "paired") != "1") {
		return failAndUnpair(PairState::Failed, "Host rejected pairing at stage #3");
	}

	std::vector<uint8_t> pairingSecret = NvHttp::getXmlHexBytes(s3.body, "pairingsecret");
	if (pairingSecret.size() <= 16) {
		return failAndUnpair(PairState::Failed, "Invalid pairingsecret at stage #3");
	}

	std::vector<uint8_t> serverSecret(pairingSecret.begin(), pairingSecret.begin() + 16);
	std::vector<uint8_t> serverSignature(pairingSecret.begin() + 16, pairingSecret.end());

	if (!verifySignatureWithPemCert(serverSecret, serverSignature, serverCertPem)) {
		return failAndUnpair(PairState::Failed, "Server signature verification failed (MITM check)");
	}

	// Verify PIN match
	std::vector<uint8_t> expectedRespInput;
	expectedRespInput.reserve(16 + serverCertSig.size() + 16);
	expectedRespInput.insert(expectedRespInput.end(), randomChallenge.begin(), randomChallenge.end());
	expectedRespInput.insert(expectedRespInput.end(), serverCertSig.begin(), serverCertSig.end());
	expectedRespInput.insert(expectedRespInput.end(), serverSecret.begin(), serverSecret.end());

	if (hashBytes(useSha256, expectedRespInput) != serverResponse) {
		return failAndUnpair(PairState::PinWrong, "Incorrect PIN entered on host PC");
	}

	// Stage 4: clientpairingsecret
	std::vector<uint8_t> clientSig = signDataRsaSha256(clientSecret, clientKeyPem);
	if (clientSig.empty()) {
		return failAndUnpair(PairState::Failed, "Failed to sign client pairing secret");
	}

	std::vector<uint8_t> clientPairingSecret;
	clientPairingSecret.reserve(clientSecret.size() + clientSig.size());
	clientPairingSecret.insert(clientPairingSecret.end(), clientSecret.begin(), clientSecret.end());
	clientPairingSecret.insert(clientPairingSecret.end(), clientSig.begin(), clientSig.end());

	std::string stage4Args =
		"devicename=roth&updateState=1&clientpairingsecret=" + IdentityManager::toHex(clientPairingSecret);
	NvHttpResult s4 = http.rawGet(false, "pair", stage4Args, kPairStageTimeoutMs, cancelFlag);
	if (!s4.ok()) {
		return failAndUnpair(s4.code == NvHttpErrorCode::Cancelled ? PairState::Cancelled : PairState::Failed,
				     "Pairing stage #4 error: " + s4.errorMessage);
	}
	NvHttpResult s4Xml = NvHttp::verifyXmlResponseStatus(s4.body);
	if (!s4Xml.ok() || NvHttp::getXmlString(s4.body, "paired") != "1") {
		return failAndUnpair(PairState::Failed, "Host rejected pairing at stage #4");
	}

	// Stage 5: pairchallenge over HTTPS (verifies mutual TLS + pinned cert end-to-end!).
	// Retry briefly on transient transport/TLS/401 errors right after Stage 4 while the host persists certs.
	NvHttpResult s5;
	for (int attempt = 0; attempt < kPairStage5MaxAttempts; ++attempt) {
		s5 = http.rawGet(true, "pair", "devicename=roth&updateState=1&phrase=pairchallenge", kPairStageTimeoutMs,
				 cancelFlag);
		if (s5.ok() || s5.code == NvHttpErrorCode::Cancelled || !isRetryableStage5Error(s5.code)) {
			break;
		}
		if (attempt + 1 < kPairStage5MaxAttempts && !sleepCancellableMs(kPairStage5RetryDelayMs, cancelFlag)) {
			s5.code = NvHttpErrorCode::Cancelled;
			s5.errorMessage = "Pairing cancelled";
			break;
		}
	}
	if (!s5.ok()) {
		return failAndUnpair(s5.code == NvHttpErrorCode::Cancelled ? PairState::Cancelled : PairState::Failed,
				     "Pairing stage #5 (HTTPS verification) failed: " + s5.errorMessage);
	}
	NvHttpResult s5Xml = NvHttp::verifyXmlResponseStatus(s5.body);
	if (!s5Xml.ok() || NvHttp::getXmlString(s5.body, "paired") != "1") {
		return failAndUnpair(PairState::Failed, "Host rejected pairing at stage #5");
	}

	// Re-fetch authoritative /serverinfo over HTTPS now that we are paired
	ServerInfo pairedInfo;
	NvHttpResult postInfo = http.getServerInfo(pairedInfo, false, cancelFlag);
	if (!postInfo.ok() && postInfo.code != NvHttpErrorCode::Cancelled && sleepCancellableMs(150, cancelFlag)) {
		postInfo = http.getServerInfo(pairedInfo, false, cancelFlag);
	}
	if (postInfo.ok()) {
		result.serverInfo = pairedInfo;
	}
	result.serverInfo.paired = true;
	result.serverCertPem = serverCertPem;
	result.state = PairState::Paired;
	return result;
}

} // namespace moonlight_obs
