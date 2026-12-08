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

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace moonlight_obs {

enum class NvHttpErrorCode {
	Ok = 0,
	Cancelled,
	ConnectFailed,
	Timeout,
	TlsError,
	CertMismatch,   // Server cert didn't match pinned cert (triggers HTTP fallback / re-pair)
	HttpError,      // Non-200 HTTP transport status
	ProtocolError,  // Non-200 GameStream XML status_code
	MalformedXml,
};

struct NvHttpResult {
	NvHttpErrorCode code = NvHttpErrorCode::Ok;
	int statusCode = 200;
	std::string body;
	std::string errorMessage;

	bool ok() const { return code == NvHttpErrorCode::Ok; }
};

struct ServerInfo {
	std::string uuid;
	std::string hostname;
	std::string macAddress;
	std::string localIp;
	uint16_t httpPort = 47989;
	uint16_t httpsPort = 47984;
	std::string appVersion;
	std::string gfeVersion;
	std::string state;
	bool paired = false;
	int currentGameId = 0;
	bool isNvidiaServerSoftware = false;
	int serverCodecModeSupport = 0;
	int maxLumaPixelsHevc = 0;
	// True only when this info was received over mutual TLS with the pinned server certificate.
	bool verifiedTls = false;
};

struct NvApp {
	int id = 0;
	std::string name;
	bool hdrSupported = false;
};

class NvHttp {
public:
	static constexpr uint16_t kDefaultHttpPort = 47989;
	static constexpr uint16_t kDefaultHttpsPort = 47984;

	NvHttp(std::string hostAddress, uint16_t httpPort, uint16_t httpsPort, std::string serverCertPem,
	       bool useTrueUid = true);

	void setAddress(const std::string &hostAddress, uint16_t httpPort);
	void setHttpsPort(uint16_t httpsPort);
	void setServerCertPem(const std::string &serverCertPem);
	void setUseTrueUid(bool useTrueUid);

	const std::string &address() const { return hostAddress_; }
	uint16_t httpPort() const { return httpPort_; }
	uint16_t httpsPort() const { return httpsPort_; }
	const std::string &serverCertPem() const { return serverCertPem_; }

	// Low-level GameStream GET request (HTTP or mTLS+pinned-cert HTTPS).
	// timeoutMs == 0 means wait indefinitely for response body (still enforces 5s TCP connect timeout).
	NvHttpResult rawGet(bool useTls, const std::string &command, const std::string &arguments, int timeoutMs,
			    const std::atomic<bool> *cancelFlag = nullptr) const;

	// High-level GameStream REST operations
	NvHttpResult getServerInfo(ServerInfo &outInfo, bool fastFail = false,
				   const std::atomic<bool> *cancelFlag = nullptr);
	NvHttpResult getAppList(std::vector<NvApp> &outApps, const std::atomic<bool> *cancelFlag = nullptr) const;

	NvHttpResult startApp(const std::string &verb, // "launch" or "resume"
			      bool isGfe, int appId, const STREAM_CONFIGURATION &streamConfig, bool sops,
			      bool localAudio, std::string &outRtspSessionUrl,
			      const std::atomic<bool> *cancelFlag = nullptr) const;

	NvHttpResult quitApp(const std::atomic<bool> *cancelFlag = nullptr) const;
	NvHttpResult unpair(const std::atomic<bool> *cancelFlag = nullptr, int timeoutMs = 5000) const;

	// XML helpers (public for NvPairingManager and unit tests)
	static NvHttpResult verifyXmlResponseStatus(const std::string &xml);
	static std::string getXmlString(const std::string &xml, const std::string &tagName);
	static std::vector<uint8_t> getXmlHexBytes(const std::string &xml, const std::string &tagName);
	static std::vector<int> parseQuad(const std::string &quad);
	static bool parseServerInfoXml(const std::string &xml, uint16_t httpPort, ServerInfo &outInfo);
	static bool parseAppListXml(const std::string &xml, std::vector<NvApp> &outApps);

	// HTTP/1.1 chunked transfer decoding (overflow-safe; rejects malformed or oversized chunks).
	static bool decodeChunkedBody(const std::string &raw, std::string &outBody);

	// Strips markup-significant characters (< > &), control chars and DEL from host-supplied strings and
	// caps the length so they can never be rendered as rich text or UNC/HTML links.
	static constexpr size_t kMaxHostFieldLen = 128;
	static constexpr size_t kMaxHostMessageLen = 256;
	static std::string sanitizeHostString(const std::string &input, size_t maxLen = kMaxHostFieldLen);

	// Initialize OS networking once (WSAStartup on Windows)
	static void ensureSocketsInitialized();

private:
	std::string buildRequestPath(const std::string &command, const std::string &arguments) const;
	NvHttpResult performHttpRequest(bool useTls, uint16_t port, const std::string &pathAndQuery, int timeoutMs,
					const std::atomic<bool> *cancelFlag) const;

	std::string hostAddress_;
	uint16_t httpPort_ = kDefaultHttpPort;
	uint16_t httpsPort_ = kDefaultHttpsPort;
	std::string serverCertPem_;
	bool useTrueUid_ = true;
};

} // namespace moonlight_obs
