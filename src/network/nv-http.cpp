/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 moonlight-obs contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "nv-http.hpp"
#include "config/identity-manager.hpp"

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/pk.h>
#include <mbedtls/ssl.h>
#include <mbedtls/version.h>
#include <mbedtls/x509_crt.h>
#include <pugixml.hpp>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstring>
#include <mutex>
#include <sstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
static constexpr socket_t kInvalidSocket = INVALID_SOCKET;
static inline void closeSocket(socket_t s)
{
	if (s != INVALID_SOCKET) {
		closesocket(s);
	}
}
static inline int lastSocketError()
{
	return WSAGetLastError();
}
static inline bool isWouldBlock(int err)
{
	return err == WSAEWOULDBLOCK || err == WSAEINPROGRESS;
}
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_t = int;
static constexpr socket_t kInvalidSocket = -1;
static inline void closeSocket(socket_t s)
{
	if (s >= 0) {
		close(s);
	}
}
static inline int lastSocketError()
{
	return errno;
}
static inline bool isWouldBlock(int err)
{
	return err == EWOULDBLOCK || err == EAGAIN || err == EINPROGRESS;
}
#endif

namespace moonlight_obs {

namespace {

constexpr int kFastFailTimeoutMs = 2000;
constexpr int kRequestTimeoutMs = 5000;
constexpr int kConnectTimeoutMs = 5000;
// Hard cap on any GameStream HTTP/HTTPS response (serverinfo/applist/pair replies are a few KB).
constexpr size_t kMaxResponseBytes = 2u * 1024u * 1024u;
constexpr int kLaunchTimeoutMs = 120000;
constexpr int kResumeTimeoutMs = 30000;
constexpr int kQuitTimeoutMs = 30000;
constexpr int kPollSliceMs = 100;

using Clock = std::chrono::steady_clock;

bool setNonBlocking(socket_t sock, bool nonBlocking)
{
#ifdef _WIN32
	u_long mode = nonBlocking ? 1 : 0;
	return ioctlsocket(sock, FIONBIO, &mode) == 0;
#else
	int flags = fcntl(sock, F_GETFL, 0);
	if (flags < 0) {
		return false;
	}
	if (nonBlocking) {
		flags |= O_NONBLOCK;
	} else {
		flags &= ~O_NONBLOCK;
	}
	return fcntl(sock, F_SETFL, flags) == 0;
#endif
}

int waitSocketReady(socket_t sock, bool forWrite, int remainingMs, const std::atomic<bool> *cancelFlag,
		    bool forConnect = false)
{
	// Returns: 1 = ready (or connect completed/failed), 0 = timeout, -1 = error, -2 = cancelled
	auto start = Clock::now();
	for (;;) {
		if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
			return -2;
		}

		int sliceMs = kPollSliceMs;
		if (remainingMs > 0) {
			auto elapsed =
				static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count());
			int left = remainingMs - elapsed;
			if (left <= 0) {
				return 0;
			}
			sliceMs = std::min(sliceMs, left);
		}

#ifdef _WIN32
		timeval tv;
		tv.tv_sec = sliceMs / 1000;
		tv.tv_usec = (sliceMs % 1000) * 1000;

		int rc = 0;
		if (forConnect) {
			// On Windows Winsock2, failed non-blocking connect() (e.g. WSAECONNREFUSED) is signaled
			// strictly in exceptfds rather than writefds; keep exceptfds scoped to connect() only so
			// connected send/recv loops never wake on TCP OOB data.
			fd_set writeFds;
			fd_set exceptFds;
			FD_ZERO(&writeFds);
			FD_ZERO(&exceptFds);
			FD_SET(sock, &writeFds);
			FD_SET(sock, &exceptFds);
			rc = select(0, nullptr, &writeFds, &exceptFds, &tv);
		} else {
			fd_set fds;
			FD_ZERO(&fds);
			FD_SET(sock, &fds);
			rc = select(0, forWrite ? nullptr : &fds, forWrite ? &fds : nullptr, nullptr, &tv);
		}
#else
		struct pollfd pfd = {};
		pfd.fd = sock;
		pfd.events = (forWrite || forConnect) ? POLLOUT : POLLIN;
		int rc = poll(&pfd, 1, sliceMs);
#endif
		if (rc > 0) {
			return 1;
		}
		if (rc < 0) {
#ifndef _WIN32
			if (errno == EINTR) {
				continue;
			}
#endif
			return -1;
		}
	}
}

socket_t connectWithTimeout(const std::string &host, uint16_t port, int timeoutMs,
			    const std::atomic<bool> *cancelFlag, NvHttpErrorCode &outErr, std::string &outMsg)
{
	addrinfo hints = {};
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_protocol = IPPROTO_TCP;

	std::string portStr = std::to_string(port);
	addrinfo *res = nullptr;
	int gai = getaddrinfo(host.c_str(), portStr.c_str(), &hints, &res);
	if (gai != 0 || !res) {
		outErr = NvHttpErrorCode::ConnectFailed;
		outMsg = "Failed to resolve host '" + host + "'";
		return kInvalidSocket;
	}

	const int totalBudgetMs = (timeoutMs > 0) ? timeoutMs : kConnectTimeoutMs;
	const auto overallDeadline = Clock::now() + std::chrono::milliseconds(totalBudgetMs);
	bool cancelled = false;
	bool anyTimedOut = false;
	int lastSoErr = 0;

	socket_t sock = kInvalidSocket;
	for (addrinfo *ai = res; ai != nullptr; ai = ai->ai_next) {
		if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
			cancelled = true;
			break;
		}

		auto remMs64 = std::chrono::duration_cast<std::chrono::milliseconds>(overallDeadline - Clock::now()).count();
		if (remMs64 <= 0) {
			anyTimedOut = true;
			break;
		}
		int remMs = static_cast<int>(remMs64);
		int candTimeoutMs = (ai->ai_next != nullptr) ? std::min(remMs, std::max(500, remMs / 2)) : remMs;

		socket_t candidate = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
		if (candidate == kInvalidSocket) {
			continue;
		}
#ifdef SO_NOSIGPIPE
		{
			int noSigPipe = 1;
			setsockopt(candidate, SOL_SOCKET, SO_NOSIGPIPE, &noSigPipe, sizeof(noSigPipe));
		}
#endif

		setNonBlocking(candidate, true);
		int rc = connect(candidate, ai->ai_addr, static_cast<int>(ai->ai_addrlen));
		if (rc == 0) {
			sock = candidate;
			break;
		}

		int err = lastSocketError();
		if (isWouldBlock(err)) {
			int w = waitSocketReady(candidate, true, candTimeoutMs, cancelFlag, true);
			if (w == 1) {
				int soErr = 0;
				socklen_t len = sizeof(soErr);
				if (getsockopt(candidate, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&soErr), &len) == 0 &&
				    soErr == 0) {
					sock = candidate;
					break;
				}
				if (soErr != 0) {
					lastSoErr = soErr;
				}
			} else if (w == -2) {
				closeSocket(candidate);
				cancelled = true;
				break;
			} else if (w == 0) {
				closeSocket(candidate);
				anyTimedOut = true;
				continue;
			}
		} else {
			lastSoErr = err;
		}

		closeSocket(candidate);
	}

	freeaddrinfo(res);
	if (sock == kInvalidSocket) {
		if (cancelled) {
			outErr = NvHttpErrorCode::Cancelled;
			outMsg = "Connection cancelled";
		} else {
#ifdef _WIN32
			const bool refused = (lastSoErr == WSAECONNREFUSED);
#else
			const bool refused = (lastSoErr == ECONNREFUSED);
#endif
			if (refused) {
				outErr = NvHttpErrorCode::ConnectFailed;
				outMsg = "Connection refused by " + host + ":" + portStr;
			} else if (anyTimedOut) {
				outErr = NvHttpErrorCode::Timeout;
				outMsg = "Connection timed out to " + host + ":" + portStr;
			} else {
				outErr = NvHttpErrorCode::ConnectFailed;
				outMsg = "Unable to connect to " + host + ":" + portStr;
			}
		}
	}
	return sock;
}

struct TimedBioCtx {
	socket_t sock = kInvalidSocket;
	int timeoutMs = 5000;
	Clock::time_point deadline;
	bool hasDeadline = false;
	const std::atomic<bool> *cancelFlag = nullptr;
	bool timedOut = false;
	bool cancelled = false;

	int remainingMs() const
	{
		if (!hasDeadline) {
			return 0;
		}
		auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
		return left > 0 ? static_cast<int>(left) : 1;
	}

	bool expired() const { return hasDeadline && Clock::now() >= deadline; }
};

int bioSendCallback(void *ctxPtr, const unsigned char *buf, size_t len)
{
	auto *ctx = static_cast<TimedBioCtx *>(ctxPtr);
	if (ctx->cancelFlag && ctx->cancelFlag->load(std::memory_order_relaxed)) {
		ctx->cancelled = true;
		return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
	}
	if (ctx->expired()) {
		ctx->timedOut = true;
		return MBEDTLS_ERR_SSL_TIMEOUT;
	}

	int w = waitSocketReady(ctx->sock, true, ctx->remainingMs(), ctx->cancelFlag);
	if (w == -2) {
		ctx->cancelled = true;
		return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
	}
	if (w == 0) {
		ctx->timedOut = true;
		return MBEDTLS_ERR_SSL_TIMEOUT;
	}
	if (w < 0) {
		return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
	}

#ifdef MSG_NOSIGNAL
	constexpr int kSendFlags = MSG_NOSIGNAL;
#else
	constexpr int kSendFlags = 0;
#endif
	int sent = static_cast<int>(send(ctx->sock, reinterpret_cast<const char *>(buf), static_cast<int>(len), kSendFlags));
	if (sent < 0) {
		if (isWouldBlock(lastSocketError())) {
			return MBEDTLS_ERR_SSL_WANT_WRITE;
		}
		return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
	}
	return sent;
}

int bioRecvCallback(void *ctxPtr, unsigned char *buf, size_t len)
{
	auto *ctx = static_cast<TimedBioCtx *>(ctxPtr);
	if (ctx->cancelFlag && ctx->cancelFlag->load(std::memory_order_relaxed)) {
		ctx->cancelled = true;
		return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
	}
	if (ctx->expired()) {
		ctx->timedOut = true;
		return MBEDTLS_ERR_SSL_TIMEOUT;
	}

	int w = waitSocketReady(ctx->sock, false, ctx->remainingMs(), ctx->cancelFlag);
	if (w == -2) {
		ctx->cancelled = true;
		return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
	}
	if (w == 0) {
		ctx->timedOut = true;
		return MBEDTLS_ERR_SSL_TIMEOUT;
	}
	if (w < 0) {
		return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
	}

	int recvd = recv(ctx->sock, reinterpret_cast<char *>(buf), static_cast<int>(len), 0);
	if (recvd < 0) {
		if (isWouldBlock(lastSocketError())) {
			return MBEDTLS_ERR_SSL_WANT_READ;
		}
		return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
	}
	return recvd;
}

std::string toLowerAscii(std::string s)
{
	std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return s;
}

std::string trimAscii(const std::string &s)
{
	size_t b = 0;
	while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) {
		++b;
	}
	size_t e = s.size();
	while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) {
		--e;
	}
	return s.substr(b, e - b);
}

bool decodeChunkedBodyImpl(const std::string &raw, std::string &outBody)
{
	outBody.clear();
	size_t pos = 0;
	while (pos < raw.size()) {
		size_t lineEnd = raw.find("\r\n", pos);
		if (lineEnd == std::string::npos) {
			return false;
		}
		std::string sizeHex = raw.substr(pos, lineEnd - pos);
		size_t semi = sizeHex.find(';');
		if (semi != std::string::npos) {
			sizeHex.resize(semi);
		}
		sizeHex = trimAscii(sizeHex);
		// Reject empty, non-hex, or absurdly long chunk-size fields BEFORE any arithmetic (max 8 hex digits).
		if (sizeHex.empty() || sizeHex.size() > 8) {
			return false;
		}
		size_t chunkSize = 0;
		for (char c : sizeHex) {
			int v;
			if (c >= '0' && c <= '9') {
				v = c - '0';
			} else if (c >= 'a' && c <= 'f') {
				v = c - 'a' + 10;
			} else if (c >= 'A' && c <= 'F') {
				v = c - 'A' + 10;
			} else {
				return false;
			}
			chunkSize = (chunkSize << 4) | static_cast<size_t>(v);
		}
		pos = lineEnd + 2;
		if (chunkSize == 0) {
			return true;
		}
		// Overflow-safe bounds check (never computes pos + chunkSize)
		if (pos > raw.size() || chunkSize > raw.size() - pos) {
			return false;
		}
		if (outBody.size() + chunkSize > kMaxResponseBytes) {
			return false;
		}
		outBody.append(raw, pos, chunkSize);
		pos += chunkSize;
		if (pos + 2 <= raw.size() && raw[pos] == '\r' && raw[pos + 1] == '\n') {
			pos += 2;
		}
	}
	return true;
}

bool parseHttpResponse(const std::string &rawResponse, int &outStatusCode, std::string &outBody)
{
	size_t headerEnd = rawResponse.find("\r\n\r\n");
	if (headerEnd == std::string::npos) {
		return false;
	}

	std::string headerBlock = rawResponse.substr(0, headerEnd);
	std::string bodyPart = rawResponse.substr(headerEnd + 4);

	std::istringstream iss(headerBlock);
	std::string statusLine;
	if (!std::getline(iss, statusLine)) {
		return false;
	}
	// HTTP/1.1 200 OK
	std::istringstream sls(statusLine);
	std::string httpVer;
	outStatusCode = 0;
	sls >> httpVer >> outStatusCode;
	if (outStatusCode <= 0) {
		return false;
	}

	bool chunked = false;
	int64_t contentLength = -1;
	std::string line;
	while (std::getline(iss, line)) {
		if (!line.empty() && line.back() == '\r') {
			line.pop_back();
		}
		size_t colon = line.find(':');
		if (colon == std::string::npos) {
			continue;
		}
		std::string key = toLowerAscii(trimAscii(line.substr(0, colon)));
		std::string val = trimAscii(line.substr(colon + 1));
		if (key == "transfer-encoding" && toLowerAscii(val).find("chunked") != std::string::npos) {
			chunked = true;
		} else if (key == "content-length") {
			try {
				contentLength = std::stoll(val);
			} catch (...) {
			}
		}
	}

	if (chunked) {
		if (!decodeChunkedBodyImpl(bodyPart, outBody)) {
			// Malformed chunk framing: hand the (size-capped) raw body to the XML parser, which rejects junk.
			outBody = std::move(bodyPart);
		}
	} else if (contentLength >= 0 && static_cast<size_t>(contentLength) <= bodyPart.size()) {
		outBody = bodyPart.substr(0, static_cast<size_t>(contentLength));
	} else {
		outBody = std::move(bodyPart);
	}
	return true;
}

bool endsWith(const std::string &str, const std::string &suffix)
{
	return str.size() >= suffix.size() && str.compare(str.size() - suffix.size(), suffix.size(), suffix) == 0;
}

} // namespace

bool NvHttp::decodeChunkedBody(const std::string &raw, std::string &outBody)
{
	return decodeChunkedBodyImpl(raw, outBody);
}

std::string NvHttp::sanitizeHostString(const std::string &input, size_t maxLen)
{
	// Host-supplied strings end up in Qt labels, OBS property text, and logs. Strip anything that could be
	// interpreted as markup (<, >, &), control characters, and DEL, then cap the length.
	std::string out;
	out.reserve(std::min(input.size(), maxLen));
	for (unsigned char c : input) {
		if (out.size() >= maxLen) {
			break;
		}
		if (c < 0x20 || c == 0x7F || c == '<' || c == '>' || c == '&') {
			continue;
		}
		out.push_back(static_cast<char>(c));
	}
	// Never leave a truncated (invalid) UTF-8 sequence at the end
	size_t i = out.size();
	size_t cont = 0;
	while (i > 0 && (static_cast<unsigned char>(out[i - 1]) & 0xC0) == 0x80 && cont < 3) {
		--i;
		++cont;
	}
	if (i > 0) {
		unsigned char lead = static_cast<unsigned char>(out[i - 1]);
		size_t need = (lead >= 0xF0) ? 3 : (lead >= 0xE0) ? 2 : (lead >= 0xC0) ? 1 : 0;
		if (lead >= 0x80 && need != cont) {
			out.resize(i - 1);
		}
	} else if (cont > 0) {
		out.clear();
	}
	return out;
}

void NvHttp::ensureSocketsInitialized()
{
#ifdef _WIN32
	static std::once_flag once;
	std::call_once(once, []() {
		WSADATA wsa = {};
		WSAStartup(MAKEWORD(2, 2), &wsa);
	});
#endif
}

NvHttp::NvHttp(std::string hostAddress, uint16_t httpPort, uint16_t httpsPort, std::string serverCertPem,
	       bool useTrueUid)
	: hostAddress_(std::move(hostAddress)),
	  httpPort_(httpPort ? httpPort : kDefaultHttpPort),
	  httpsPort_(httpsPort),
	  serverCertPem_(std::move(serverCertPem)),
	  useTrueUid_(useTrueUid)
{
	ensureSocketsInitialized();
}

void NvHttp::setAddress(const std::string &hostAddress, uint16_t httpPort)
{
	hostAddress_ = hostAddress;
	httpPort_ = httpPort ? httpPort : kDefaultHttpPort;
}

void NvHttp::setHttpsPort(uint16_t httpsPort)
{
	httpsPort_ = httpsPort;
}

void NvHttp::setServerCertPem(const std::string &serverCertPem)
{
	serverCertPem_ = serverCertPem;
}

void NvHttp::setUseTrueUid(bool useTrueUid)
{
	useTrueUid_ = useTrueUid;
}

std::string NvHttp::buildRequestPath(const std::string &command, const std::string &arguments) const
{
	std::string uid = useTrueUid_ ? IdentityManager::instance().uniqueId() : "0123456789ABCDEF";
	std::string path = "/" + command + "?uniqueid=" + uid + "&uuid=" + IdentityManager::generateRequestUuid();
	if (!arguments.empty()) {
		path += "&" + arguments;
	}
	return path;
}

NvHttpResult NvHttp::rawGet(bool useTls, const std::string &command, const std::string &arguments, int timeoutMs,
			    const std::atomic<bool> *cancelFlag) const
{
	uint16_t port = useTls ? httpsPort_ : httpPort_;
	if (port == 0) {
		NvHttpResult r;
		r.code = NvHttpErrorCode::ConnectFailed;
		r.errorMessage = useTls ? "HTTPS port not initialized" : "HTTP port not initialized";
		return r;
	}
	return performHttpRequest(useTls, port, buildRequestPath(command, arguments), timeoutMs, cancelFlag);
}

NvHttpResult NvHttp::performHttpRequest(bool useTls, uint16_t port, const std::string &pathAndQuery, int timeoutMs,
					const std::atomic<bool> *cancelFlag) const
{
	NvHttpResult result;

	int connectTimeout = (timeoutMs > 0) ? std::min(timeoutMs, kConnectTimeoutMs) : kConnectTimeoutMs;
	socket_t sock = connectWithTimeout(hostAddress_, port, connectTimeout, cancelFlag, result.code,
					   result.errorMessage);
	if (sock == kInvalidSocket) {
		return result;
	}

	// Format HTTP/1.1 Host header (brackets for IPv6 literals)
	std::string hostHeader = (hostAddress_.find(':') != std::string::npos)
					 ? ("[" + hostAddress_ + "]:" + std::to_string(port))
					 : (hostAddress_ + ":" + std::to_string(port));

	// Connection: close is mandatory; GFE/Sunshine reject persistent HTTP keep-alive reuse.
	std::string req = "GET " + pathAndQuery + " HTTP/1.1\r\n" + "Host: " + hostHeader + "\r\n" +
			  "User-Agent: moonlight-obs\r\n" + "Connection: close\r\n\r\n";

	TimedBioCtx bioCtx;
	bioCtx.sock = sock;
	bioCtx.timeoutMs = timeoutMs;
	bioCtx.cancelFlag = cancelFlag;
	if (timeoutMs > 0) {
		bioCtx.hasDeadline = true;
		bioCtx.deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
	}

	std::string rawResp;

	if (!useTls) {
		// Plain HTTP send + receive
		size_t totalSent = 0;
		while (totalSent < req.size()) {
			int sent = bioSendCallback(&bioCtx, reinterpret_cast<const unsigned char *>(req.data() + totalSent),
						   req.size() - totalSent);
			if (sent == MBEDTLS_ERR_SSL_WANT_WRITE) {
				continue;
			}
			if (sent <= 0) {
				closeSocket(sock);
				if (bioCtx.cancelled) {
					result.code = NvHttpErrorCode::Cancelled;
					result.errorMessage = "Request cancelled";
				} else if (bioCtx.timedOut) {
					result.code = NvHttpErrorCode::Timeout;
					result.errorMessage = "HTTP send timed out";
				} else {
					result.code = NvHttpErrorCode::ConnectFailed;
					result.errorMessage = "HTTP send failed";
				}
				return result;
			}
			totalSent += static_cast<size_t>(sent);
		}

		unsigned char buf[8192];
		for (;;) {
			int recvd = bioRecvCallback(&bioCtx, buf, sizeof(buf));
			if (recvd == MBEDTLS_ERR_SSL_WANT_READ) {
				continue;
			}
			if (recvd == 0) {
				break;
			}
			if (recvd < 0) {
				closeSocket(sock);
				if (bioCtx.cancelled) {
					result.code = NvHttpErrorCode::Cancelled;
					result.errorMessage = "Request cancelled";
				} else if (bioCtx.timedOut) {
					result.code = NvHttpErrorCode::Timeout;
					result.errorMessage = "HTTP read timed out";
				} else {
					result.code = NvHttpErrorCode::ConnectFailed;
					result.errorMessage = "HTTP read failed";
				}
				return result;
			}
			if (rawResp.size() + static_cast<size_t>(recvd) > kMaxResponseBytes) {
				closeSocket(sock);
				result.code = NvHttpErrorCode::HttpError;
				result.errorMessage = "HTTP response from host is too large";
				return result;
			}
			rawResp.append(reinterpret_cast<const char *>(buf), static_cast<size_t>(recvd));
		}
		closeSocket(sock);
	} else {
		// HTTPS with mTLS client certificate + byte-exact pinned server cert verification
		std::vector<uint8_t> expectedServerDer = IdentityManager::extractCertDerFromPem(serverCertPem_);
		if (expectedServerDer.empty()) {
			closeSocket(sock);
			result.code = NvHttpErrorCode::CertMismatch;
			result.statusCode = 401;
			result.errorMessage = "Missing pinned server certificate";
			return result;
		}

		auto &idMgr = IdentityManager::instance();
		std::string clientCertPem = idMgr.certPem();
		std::string clientKeyPem = idMgr.keyPem();

		mbedtls_entropy_context entropy;
		mbedtls_ctr_drbg_context ctrDrbg;
		mbedtls_ssl_context ssl;
		mbedtls_ssl_config conf;
		mbedtls_x509_crt clientCert;
		mbedtls_pk_context clientKey;

		mbedtls_entropy_init(&entropy);
		mbedtls_ctr_drbg_init(&ctrDrbg);
		mbedtls_ssl_init(&ssl);
		mbedtls_ssl_config_init(&conf);
		mbedtls_x509_crt_init(&clientCert);
		mbedtls_pk_init(&clientKey);

		auto cleanupTls = [&]() {
			mbedtls_ssl_free(&ssl);
			mbedtls_ssl_config_free(&conf);
			mbedtls_x509_crt_free(&clientCert);
			mbedtls_pk_free(&clientKey);
			mbedtls_ctr_drbg_free(&ctrDrbg);
			mbedtls_entropy_free(&entropy);
			closeSocket(sock);
		};

		const char *pers = "moonlight-obs-https";
		int ret = mbedtls_ctr_drbg_seed(&ctrDrbg, mbedtls_entropy_func, &entropy,
						reinterpret_cast<const unsigned char *>(pers), std::strlen(pers));
		if (ret == 0) {
			ret = mbedtls_x509_crt_parse(&clientCert,
						     reinterpret_cast<const unsigned char *>(clientCertPem.c_str()),
						     clientCertPem.size() + 1);
		}
		if (ret == 0) {
#if MBEDTLS_VERSION_MAJOR >= 3
			ret = mbedtls_pk_parse_key(&clientKey,
						   reinterpret_cast<const unsigned char *>(clientKeyPem.c_str()),
						   clientKeyPem.size() + 1, nullptr, 0, mbedtls_ctr_drbg_random,
						   &ctrDrbg);
#else
			ret = mbedtls_pk_parse_key(&clientKey,
						   reinterpret_cast<const unsigned char *>(clientKeyPem.c_str()),
						   clientKeyPem.size() + 1, nullptr, 0);
#endif
		}
		if (ret == 0) {
			ret = mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
							  MBEDTLS_SSL_PRESET_DEFAULT);
		}
		if (ret == 0) {
			// Self-signed Sunshine/GFE cert: we perform strict DER cert-pinning right after handshake.
			mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE);
			mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &ctrDrbg);
			ret = mbedtls_ssl_conf_own_cert(&conf, &clientCert, &clientKey);
		}
		if (ret == 0) {
			ret = mbedtls_ssl_setup(&ssl, &conf);
		}
		if (ret != 0) {
			char errBuf[256] = {};
			mbedtls_strerror(ret, errBuf, sizeof(errBuf));
			cleanupTls();
			result.code = NvHttpErrorCode::TlsError;
			result.errorMessage = std::string("TLS setup failed: ") + errBuf;
			return result;
		}

		mbedtls_ssl_set_bio(&ssl, &bioCtx, bioSendCallback, bioRecvCallback, nullptr);

		while ((ret = mbedtls_ssl_handshake(&ssl)) != 0) {
			if (ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE) {
				char errBuf[256] = {};
				mbedtls_strerror(ret, errBuf, sizeof(errBuf));
				cleanupTls();
				if (bioCtx.cancelled) {
					result.code = NvHttpErrorCode::Cancelled;
					result.errorMessage = "HTTPS handshake cancelled";
				} else if (bioCtx.timedOut) {
					result.code = NvHttpErrorCode::Timeout;
					result.errorMessage = "HTTPS handshake timed out";
				} else {
					// TLS alert / cert rejection from server (e.g. client was unpaired on host)
					result.code = NvHttpErrorCode::CertMismatch;
					result.statusCode = 401;
					result.errorMessage = std::string("TLS handshake failed: ") + errBuf;
				}
				return result;
			}
		}

		// Strict server certificate pinning check BEFORE transmitting any HTTP bytes!
		const mbedtls_x509_crt *peerCert = mbedtls_ssl_get_peer_cert(&ssl);
		if (!peerCert || peerCert->raw.len != expectedServerDer.size() ||
		    std::memcmp(peerCert->raw.p, expectedServerDer.data(), expectedServerDer.size()) != 0) {
			mbedtls_ssl_close_notify(&ssl);
			cleanupTls();
			result.code = NvHttpErrorCode::CertMismatch;
			result.statusCode = 401;
			result.errorMessage = "Server certificate mismatch (host cert changed or unpaired)";
			return result;
		}

		// Send HTTP request over TLS
		size_t totalSent = 0;
		while (totalSent < req.size()) {
			ret = mbedtls_ssl_write(&ssl, reinterpret_cast<const unsigned char *>(req.data() + totalSent),
						req.size() - totalSent);
			if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
				continue;
			}
			if (ret <= 0) {
				cleanupTls();
				if (bioCtx.cancelled) {
					result.code = NvHttpErrorCode::Cancelled;
					result.errorMessage = "HTTPS send cancelled";
				} else if (bioCtx.timedOut) {
					result.code = NvHttpErrorCode::Timeout;
					result.errorMessage = "HTTPS send timed out";
				} else {
					result.code = NvHttpErrorCode::TlsError;
					result.errorMessage = "HTTPS write failed";
				}
				return result;
			}
			totalSent += static_cast<size_t>(ret);
		}

		// Receive HTTP response over TLS
		unsigned char buf[8192];
		for (;;) {
			ret = mbedtls_ssl_read(&ssl, buf, sizeof(buf));
			if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
				continue;
			}
			if (ret == 0 || ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
				break;
			}
			if (ret < 0) {
				// Some servers close TCP right after sending response without close_notify
				if (!rawResp.empty() && rawResp.find("\r\n\r\n") != std::string::npos) {
					break;
				}
				cleanupTls();
				if (bioCtx.cancelled) {
					result.code = NvHttpErrorCode::Cancelled;
					result.errorMessage = "HTTPS read cancelled";
				} else if (bioCtx.timedOut) {
					result.code = NvHttpErrorCode::Timeout;
					result.errorMessage = "HTTPS read timed out";
				} else {
					result.code = NvHttpErrorCode::TlsError;
					result.errorMessage = "HTTPS read failed";
				}
				return result;
			}
			if (rawResp.size() + static_cast<size_t>(ret) > kMaxResponseBytes) {
				mbedtls_ssl_close_notify(&ssl);
				cleanupTls();
				result.code = NvHttpErrorCode::HttpError;
				result.errorMessage = "HTTPS response from host is too large";
				return result;
			}
			rawResp.append(reinterpret_cast<const char *>(buf), static_cast<size_t>(ret));
		}

		mbedtls_ssl_close_notify(&ssl);
		cleanupTls();
	}

	int httpCode = 0;
	if (!parseHttpResponse(rawResp, httpCode, result.body)) {
		result.code = NvHttpErrorCode::HttpError;
		result.errorMessage = "Malformed HTTP response from host";
		return result;
	}

	result.statusCode = httpCode;
	if (httpCode != 200) {
		result.code = (httpCode == 401) ? NvHttpErrorCode::CertMismatch : NvHttpErrorCode::HttpError;
		result.errorMessage = "HTTP status " + std::to_string(httpCode);
		return result;
	}

	result.code = NvHttpErrorCode::Ok;
	return result;
}

NvHttpResult NvHttp::verifyXmlResponseStatus(const std::string &xml)
{
	NvHttpResult res;
	pugi::xml_document doc;
	if (!doc.load_buffer(xml.data(), xml.size())) {
		res.code = NvHttpErrorCode::MalformedXml;
		res.errorMessage = "Malformed XML response";
		return res;
	}

	pugi::xml_node root = doc.child("root");
	if (!root) {
		res.code = NvHttpErrorCode::MalformedXml;
		res.errorMessage = "Malformed XML (missing root element)";
		return res;
	}

	// Status code may be 0xFFFFFFFF (-1) on some GFE/Sunshine errors.
	uint32_t rawStatus = root.attribute("status_code").as_uint(0);
	int statusCode = static_cast<int>(rawStatus);
	res.statusCode = statusCode;
	if (statusCode == 200) {
		res.code = NvHttpErrorCode::Ok;
		return res;
	}

	std::string msg = sanitizeHostString(root.attribute("status_message").as_string(""), kMaxHostMessageLen);
	res.code = (statusCode == 401) ? NvHttpErrorCode::CertMismatch : NvHttpErrorCode::ProtocolError;
	if (statusCode == -1 && msg == "Invalid") {
		res.statusCode = 418;
		res.errorMessage = "Missing audio capture device on host PC";
	} else {
		res.errorMessage = msg.empty() ? ("Host returned error code " + std::to_string(statusCode))
					       : (msg + " (code " + std::to_string(statusCode) + ")");
	}
	return res;
}

std::string NvHttp::getXmlString(const std::string &xml, const std::string &tagName)
{
	pugi::xml_document doc;
	if (!doc.load_buffer(xml.data(), xml.size())) {
		return {};
	}
	pugi::xml_node root = doc.child("root");
	if (!root) {
		return {};
	}
	pugi::xml_node child = root.child(tagName.c_str());
	if (!child) {
		return {};
	}
	return child.child_value();
}

std::vector<uint8_t> NvHttp::getXmlHexBytes(const std::string &xml, const std::string &tagName)
{
	return IdentityManager::fromHex(getXmlString(xml, tagName));
}

std::vector<int> NvHttp::parseQuad(const std::string &quad)
{
	std::vector<int> out;
	if (quad.empty()) {
		return out;
	}
	std::istringstream iss(quad);
	std::string part;
	while (std::getline(iss, part, '.')) {
		try {
			out.push_back(std::stoi(part));
		} catch (...) {
			out.push_back(0);
		}
	}
	return out;
}

bool NvHttp::parseServerInfoXml(const std::string &xml, uint16_t httpPort, ServerInfo &outInfo)
{
	pugi::xml_document doc;
	if (!doc.load_buffer(xml.data(), xml.size())) {
		return false;
	}
	pugi::xml_node root = doc.child("root");
	if (!root) {
		return false;
	}

	auto strOf = [&](const char *tag) -> std::string {
		pugi::xml_node n = root.child(tag);
		return n ? std::string(n.child_value()) : std::string();
	};
	auto intOf = [&](const char *tag, int defVal = 0) -> int {
		std::string s = strOf(tag);
		if (s.empty())
			return defVal;
		try {
			return std::stoi(s);
		} catch (...) {
			return defVal;
		}
	};

	outInfo.uuid = sanitizeHostString(strOf("uniqueid"), kMaxHostFieldLen);
	outInfo.hostname = sanitizeHostString(strOf("hostname"), kMaxHostFieldLen);
	outInfo.macAddress = sanitizeHostString(strOf("mac"), 64);
	outInfo.localIp = sanitizeHostString(strOf("LocalIP"), 64);
	outInfo.httpPort = httpPort ? httpPort : kDefaultHttpPort;

	int hp = intOf("HttpsPort", 0);
	outInfo.httpsPort = (hp > 0 && hp <= 65535) ? static_cast<uint16_t>(hp) : kDefaultHttpsPort;

	outInfo.appVersion = sanitizeHostString(strOf("appversion"), 64);
	outInfo.gfeVersion = sanitizeHostString(strOf("GfeVersion"), 64);
	outInfo.state = sanitizeHostString(strOf("state"), kMaxHostFieldLen);
	outInfo.paired = (strOf("PairStatus") == "1");
	outInfo.isNvidiaServerSoftware = (outInfo.state.find("MJOLNIR") != std::string::npos);

	// Match moonlight-qt getCurrentGame() semantics: only non-zero when state ends with _SERVER_BUSY.
	if (endsWith(outInfo.state, "_SERVER_BUSY")) {
		outInfo.currentGameId = intOf("currentgame", 0);
	} else {
		outInfo.currentGameId = 0;
	}

	outInfo.serverCodecModeSupport = intOf("ServerCodecModeSupport", SCM_H264);
	outInfo.maxLumaPixelsHevc = intOf("MaxLumaPixelsHEVC", 0);
	return !outInfo.uuid.empty();
}

bool NvHttp::parseAppListXml(const std::string &xml, std::vector<NvApp> &outApps)
{
	outApps.clear();
	pugi::xml_document doc;
	if (!doc.load_buffer(xml.data(), xml.size())) {
		return false;
	}
	pugi::xml_node root = doc.child("root");
	if (!root) {
		return false;
	}
	for (pugi::xml_node appNode : root.children("App")) {
		NvApp app;
		pugi::xml_node idNode = appNode.child("ID");
		pugi::xml_node titleNode = appNode.child("AppTitle");
		pugi::xml_node hdrNode = appNode.child("IsHdrSupported");
		if (!idNode) {
			continue;
		}
		try {
			app.id = std::stoi(idNode.child_value());
		} catch (...) {
			continue;
		}
		app.name = titleNode ? sanitizeHostString(titleNode.child_value(), kMaxHostFieldLen) : std::string();
		if (app.name.empty()) {
			app.name = "App #" + std::to_string(app.id);
		}
		app.hdrSupported = (hdrNode && std::string(hdrNode.child_value()) == "1");
		outApps.push_back(std::move(app));
	}
	return true;
}

NvHttpResult NvHttp::getServerInfo(ServerInfo &outInfo, bool fastFail, const std::atomic<bool> *cancelFlag)
{
	int timeout = fastFail ? kFastFailTimeoutMs : kRequestTimeoutMs;

	// If we have a pinned server cert AND HTTPS port, prefer HTTPS first (reports true PairStatus).
	if (!serverCertPem_.empty() && httpsPort_ != 0) {
		NvHttpResult res = rawGet(true, "serverinfo", "", timeout, cancelFlag);
		if (res.ok()) {
			NvHttpResult st = verifyXmlResponseStatus(res.body);
			if (st.ok()) {
				if (!parseServerInfoXml(res.body, httpPort_, outInfo)) {
					res.code = NvHttpErrorCode::MalformedXml;
					res.errorMessage = "Missing uniqueid in /serverinfo";
					return res;
				}
				// Response arrived over mutual TLS with the byte-exact pinned server certificate.
				outInfo.verifiedTls = true;
				return res;
			}
			if (st.statusCode != 401) {
				return st;
			}
			// 401 -> fall through to HTTP probe below
		} else if (res.code != NvHttpErrorCode::CertMismatch) {
			return res;
		}

		// Fallback to HTTP after 401 / cert mismatch
		NvHttpResult httpRes = rawGet(false, "serverinfo", "", timeout, cancelFlag);
		if (!httpRes.ok()) {
			return httpRes;
		}
		NvHttpResult st = verifyXmlResponseStatus(httpRes.body);
		if (!st.ok()) {
			return st;
		}
		if (!parseServerInfoXml(httpRes.body, httpPort_, outInfo)) {
			httpRes.code = NvHttpErrorCode::MalformedXml;
			httpRes.errorMessage = "Missing uniqueid in /serverinfo";
			return httpRes;
		}
		// Force paired=false when HTTPS rejected our cert (unauthenticated HTTP data)
		outInfo.paired = false;
		outInfo.verifiedTls = false;
		return httpRes;
	}

	// Otherwise query HTTP first to discover HttpsPort
	NvHttpResult res = rawGet(false, "serverinfo", "", timeout, cancelFlag);
	if (!res.ok()) {
		return res;
	}
	NvHttpResult st = verifyXmlResponseStatus(res.body);
	if (!st.ok()) {
		return st;
	}
	if (!parseServerInfoXml(res.body, httpPort_, outInfo)) {
		res.code = NvHttpErrorCode::MalformedXml;
		res.errorMessage = "Missing uniqueid in /serverinfo";
		return res;
	}
	outInfo.verifiedTls = false;

	setHttpsPort(outInfo.httpsPort);

	// Now that we know HttpsPort, retry over HTTPS if we already have a pinned cert.
	if (!serverCertPem_.empty() && httpsPort_ != 0) {
		return getServerInfo(outInfo, fastFail, cancelFlag);
	}
	return res;
}

NvHttpResult NvHttp::getAppList(std::vector<NvApp> &outApps, const std::atomic<bool> *cancelFlag) const
{
	NvHttpResult res = rawGet(true, "applist", "", kRequestTimeoutMs, cancelFlag);
	if (!res.ok()) {
		return res;
	}
	NvHttpResult st = verifyXmlResponseStatus(res.body);
	if (!st.ok()) {
		return st;
	}
	if (!parseAppListXml(res.body, outApps)) {
		res.code = NvHttpErrorCode::MalformedXml;
		res.errorMessage = "Failed to parse /applist XML";
		return res;
	}
	return res;
}

NvHttpResult NvHttp::startApp(const std::string &verb, bool isGfe, int appId, const STREAM_CONFIGURATION &streamConfig,
			      bool sops, bool localAudio, std::string &outRtspSessionUrl,
			      const std::atomic<bool> *cancelFlag) const
{
	// Big-endian riKeyId matching moonlight-qt's NvHTTP::startApp()
	const auto *iv = reinterpret_cast<const uint8_t *>(streamConfig.remoteInputAesIv);
	int32_t riKeyId = static_cast<int32_t>((static_cast<uint32_t>(iv[0]) << 24) |
					       (static_cast<uint32_t>(iv[1]) << 16) |
					       (static_cast<uint32_t>(iv[2]) << 8) | static_cast<uint32_t>(iv[3]));

	int modeFps = (streamConfig.fps > 60 && isGfe) ? 0 : streamConfig.fps;
	std::string riKeyHex = IdentityManager::toHex(
		reinterpret_cast<const uint8_t *>(streamConfig.remoteInputAesKey), sizeof(streamConfig.remoteInputAesKey));

	std::ostringstream args;
	args << "appid=" << appId << "&mode=" << streamConfig.width << "x" << streamConfig.height << "x" << modeFps
	     << "&additionalStates=1"
	     << "&sops=" << (sops ? 1 : 0) << "&rikey=" << riKeyHex << "&rikeyid=" << riKeyId;

	if (streamConfig.supportedVideoFormats & VIDEO_FORMAT_MASK_10BIT) {
		args << "&hdrMode=1&clientHdrCapVersion=0&clientHdrCapSupportedFlagsInUint32=0"
		     << "&clientHdrCapMetaDataId=NV_STATIC_METADATA_TYPE_1"
		     << "&clientHdrCapDisplayData=0x0x0x0x0x0x0x0x0x0x0";
	}

	args << "&localAudioPlayMode=" << (localAudio ? 1 : 0)
	     << "&surroundAudioInfo=" << SURROUNDAUDIOINFO_FROM_AUDIO_CONFIGURATION(streamConfig.audioConfiguration)
	     << "&remoteControllersBitmap=0&gcmap=0&gcpersist=0";

	const char *extra = LiGetLaunchUrlQueryParameters();
	if (extra && extra[0] != '\0') {
		args << extra;
	}

	int timeout = (verb == "resume") ? kResumeTimeoutMs : kLaunchTimeoutMs;
	NvHttpResult res = rawGet(true, verb, args.str(), timeout, cancelFlag);
	if (!res.ok()) {
		return res;
	}

	NvHttpResult st = verifyXmlResponseStatus(res.body);
	if (!st.ok()) {
		return st;
	}

	outRtspSessionUrl = getXmlString(res.body, "sessionUrl0");
	return res;
}

NvHttpResult NvHttp::quitApp(const std::atomic<bool> *cancelFlag) const
{
	NvHttpResult res = rawGet(true, "cancel", "", kQuitTimeoutMs, cancelFlag);
	if (!res.ok()) {
		return res;
	}
	return verifyXmlResponseStatus(res.body);
}

NvHttpResult NvHttp::unpair(const std::atomic<bool> *cancelFlag, int timeoutMs) const
{
	return rawGet(false, "unpair", "", timeoutMs > 0 ? timeoutMs : kRequestTimeoutMs, cancelFlag);
}

} // namespace moonlight_obs
