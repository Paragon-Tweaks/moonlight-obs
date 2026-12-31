/*
 * moonlight-obs - Standalone Protocol, Crypto, Pairing & Decoder Verification Suite
 */

#define MBEDTLS_ALLOW_PRIVATE_ACCESS

#include "config/identity-manager.hpp"
#include "config/plugin-config.hpp"
#include "network/host-discovery.hpp"
#include "network/nv-http.hpp"
#include "network/nv-pairing.hpp"
#include "sender/sender-i18n.hpp"
#if defined(_WIN32) || defined(__linux__)
#include "sender/sunshine-api.hpp"
#endif
#include "stream/codec-proxy.hpp"
#include "stream/d3d11-zerocopy.hpp"
#include "stream/frame-pacer.hpp"
#include "stream/moonlight-session.hpp"
#include "update/update-checker.hpp"

#include <mbedtls/bignum.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/pk.h>
#include <mbedtls/rsa.h>
#include <mbedtls/ssl.h>
#include <mbedtls/version.h>
#include <mbedtls/x509_crt.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <d3d11.h>
using test_socket_t = SOCKET;
static constexpr test_socket_t kTestInvalidSocket = INVALID_SOCKET;
using test_socklen_t = int;
static inline void testCloseSocket(test_socket_t s)
{
	if (s != INVALID_SOCKET) {
		closesocket(s);
	}
}
static inline int testSelectNfds(test_socket_t)
{
	return 0;
}
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/stat.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
using test_socket_t = int;
static constexpr test_socket_t kTestInvalidSocket = -1;
using test_socklen_t = socklen_t;
static inline void testCloseSocket(test_socket_t s)
{
	if (s >= 0) {
		close(s);
	}
}
static inline int testSelectNfds(test_socket_t s)
{
	return s + 1;
}
#endif

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace moonlight_obs;

#define CHECK(cond, msg)                                                                        \
	do {                                                                                    \
		if (!(cond)) {                                                                  \
			std::cerr << "[FAIL] " << __FUNCTION__ << ":" << __LINE__ << " - " << (msg) \
				  << std::endl;                                                 \
			return false;                                                           \
		}                                                                               \
	} while (0)

namespace {

bool generateSelfSignedCert(std::string &outCertPem, std::string &outKeyPem)
{
	mbedtls_entropy_context entropy;
	mbedtls_ctr_drbg_context drbg;
	mbedtls_pk_context key;
	mbedtls_x509write_cert crt;
	mbedtls_entropy_init(&entropy);
	mbedtls_ctr_drbg_init(&drbg);
	mbedtls_pk_init(&key);
	mbedtls_x509write_crt_init(&crt);

	const char *pers = "mock-sunshine";
	bool ok = false;
	if (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy,
				  reinterpret_cast<const unsigned char *>(pers), std::strlen(pers)) == 0 &&
	    mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_RSA)) == 0 &&
	    mbedtls_rsa_gen_key(mbedtls_pk_rsa(key), mbedtls_ctr_drbg_random, &drbg, 2048, 65537) == 0) {
		mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
		mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
		mbedtls_x509write_crt_set_subject_key(&crt, &key);
		mbedtls_x509write_crt_set_issuer_key(&crt, &key);
		mbedtls_x509write_crt_set_subject_name(&crt, "CN=Sunshine Mock Server");
		mbedtls_x509write_crt_set_issuer_name(&crt, "CN=Sunshine Mock Server");
		unsigned char serial[1] = {0x02};
#if MBEDTLS_VERSION_MAJOR >= 3
		mbedtls_x509write_crt_set_serial_raw(&crt, serial, sizeof(serial));
#else
		mbedtls_mpi serialMpi;
		mbedtls_mpi_init(&serialMpi);
		mbedtls_mpi_read_binary(&serialMpi, serial, sizeof(serial));
		mbedtls_x509write_crt_set_serial(&crt, &serialMpi);
		mbedtls_mpi_free(&serialMpi);
#endif
		mbedtls_x509write_crt_set_validity(&crt, "20250101000000", "20450101000000");

		unsigned char certBuf[4096] = {};
		unsigned char keyBuf[4096] = {};
		if (mbedtls_x509write_crt_pem(&crt, certBuf, sizeof(certBuf), mbedtls_ctr_drbg_random, &drbg) == 0 &&
		    mbedtls_pk_write_key_pem(&key, keyBuf, sizeof(keyBuf)) == 0) {
			outCertPem = reinterpret_cast<const char *>(certBuf);
			outKeyPem = reinterpret_cast<const char *>(keyBuf);
			ok = true;
		}
	}

	mbedtls_x509write_crt_free(&crt);
	mbedtls_pk_free(&key);
	mbedtls_ctr_drbg_free(&drbg);
	mbedtls_entropy_free(&entropy);
	return ok;
}

std::map<std::string, std::string> parseQueryParams(const std::string &reqLine)
{
	std::map<std::string, std::string> params;
	size_t q = reqLine.find('?');
	if (q == std::string::npos)
		return params;
	size_t sp = reqLine.find(' ', q);
	std::string query = reqLine.substr(q + 1, sp == std::string::npos ? std::string::npos : sp - q - 1);
	std::istringstream iss(query);
	std::string kv;
	while (std::getline(iss, kv, '&')) {
		size_t eq = kv.find('=');
		if (eq != std::string::npos) {
			params[kv.substr(0, eq)] = kv.substr(eq + 1);
		}
	}
	return params;
}

std::string parsePath(const std::string &reqLine)
{
	size_t sp1 = reqLine.find(' ');
	if (sp1 == std::string::npos)
		return "";
	size_t sp2 = reqLine.find(' ', sp1 + 1);
	std::string uri = reqLine.substr(sp1 + 1, sp2 == std::string::npos ? std::string::npos : sp2 - sp1 - 1);
	size_t q = uri.find('?');
	return q == std::string::npos ? uri : uri.substr(0, q);
}

bool testIdentityAndConfig()
{
	auto tmpCfg = std::filesystem::temp_directory_path() / "moonlight-obs-test-config.json";
	std::error_code ec;
	std::filesystem::remove(tmpCfg, ec);

	CHECK(PluginConfig::instance().loadFromFile(tmpCfg.string()), "Failed to load fresh config");
	std::string err;
	CHECK(IdentityManager::instance().reload(&err), "IdentityManager init failed: " + err);

	std::string uid = IdentityManager::instance().uniqueId();
	std::string certPem = IdentityManager::instance().certPem();
	std::string keyPem = IdentityManager::instance().keyPem();
	CHECK(uid.size() == 16, "Expected 16-hex-char uniqueId");
	CHECK(certPem.find("BEGIN CERTIFICATE") != std::string::npos, "Missing PEM cert header");
	CHECK(keyPem.find("BEGIN RSA PRIVATE KEY") != std::string::npos ||
		      keyPem.find("BEGIN PRIVATE KEY") != std::string::npos,
	      "Missing PEM key header");

	// Verify our ASN.1 DER signature extractor matches MbedTLS internal crt.sig byte-for-byte!
	auto extractedSig = IdentityManager::extractCertSignatureFromPem(certPem);
	mbedtls_x509_crt crt;
	mbedtls_x509_crt_init(&crt);
	CHECK(mbedtls_x509_crt_parse(&crt, reinterpret_cast<const unsigned char *>(certPem.c_str()),
				     certPem.size() + 1) == 0,
	      "Failed to parse generated cert");
	CHECK(extractedSig.size() == crt.sig.len &&
		      std::memcmp(extractedSig.data(), crt.sig.p, crt.sig.len) == 0,
	      "ASN.1 signature extraction does not match MbedTLS internal crt.sig!");
	mbedtls_x509_crt_free(&crt);

	// Test persistence across reload
	PairedHost h;
	h.uuid = "test-host-uuid-1234";
	h.name = "GamingPC";
	h.address = "192.168.1.50";
	h.serverCertPem = certPem;
	PluginConfig::instance().upsertHost(h);

	CHECK(PluginConfig::instance().loadFromFile(tmpCfg.string()), "Failed to reload saved config");
	auto reloaded = PluginConfig::instance().findHostByUuid("test-host-uuid-1234");
	CHECK(reloaded.has_value() && reloaded->name == "GamingPC" && reloaded->isPaired(),
	      "Reloaded PairedHost mismatch");
	CHECK(PluginConfig::instance().uniqueId() == uid, "uniqueId did not persist");

	std::filesystem::remove(tmpCfg, ec);
	std::cout << "[PASS] testIdentityAndConfig" << std::endl;
	return true;
}

bool testCryptoPrimitives()
{
	auto key = IdentityManager::randomBytes(16);
	auto plain = IdentityManager::randomBytes(48); // Multi-block (3 AES blocks!)
	auto enc = NvPairingManager::aes128EcbCrypt(true, plain, key);
	CHECK(enc.size() == plain.size() && enc != plain, "AES-128-ECB encrypt failed");
	auto dec = NvPairingManager::aes128EcbCrypt(false, enc, key);
	CHECK(dec == plain, "AES-128-ECB round-trip mismatch");

	auto msg = IdentityManager::randomBytes(32);
	auto sig = NvPairingManager::signDataRsaSha256(msg, IdentityManager::instance().keyPem());
	CHECK(!sig.empty(), "RSA-SHA256 signing failed");
	CHECK(NvPairingManager::verifySignatureWithPemCert(msg, sig, IdentityManager::instance().certPem()),
	      "RSA-SHA256 signature verification failed");
	msg[0] ^= 0xFF;
	CHECK(!NvPairingManager::verifySignatureWithPemCert(msg, sig, IdentityManager::instance().certPem()),
	      "Tampered signature unexpectedly verified");

	std::cout << "[PASS] testCryptoPrimitives" << std::endl;
	return true;
}

// Full loopback 5-stage pairing + HTTPS /serverinfo + /applist + /launch + cert-pinning rejection test!
bool testLoopbackPairingAndHttps()
{
	NvHttp::ensureSocketsInitialized();

	std::string serverCertPem, serverKeyPem;
	CHECK(generateSelfSignedCert(serverCertPem, serverKeyPem), "Failed to generate mock Sunshine server cert");
	auto serverCertSig = IdentityManager::extractCertSignatureFromPem(serverCertPem);
	CHECK(!serverCertSig.empty(), "Failed to extract mock server cert signature");

	auto bindLoopback = [](uint16_t &outPort) -> test_socket_t {
		test_socket_t s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (s == kTestInvalidSocket)
			return kTestInvalidSocket;
		sockaddr_in addr = {};
		addr.sin_family = AF_INET;
		addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		addr.sin_port = 0;
		if (bind(s, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 || listen(s, 8) != 0) {
			testCloseSocket(s);
			return kTestInvalidSocket;
		}
		test_socklen_t len = sizeof(addr);
		getsockname(s, reinterpret_cast<sockaddr *>(&addr), &len);
		outPort = ntohs(addr.sin_port);
		return s;
	};

	uint16_t httpPort = 0, httpsPort = 0;
	test_socket_t httpListen = bindLoopback(httpPort);
	test_socket_t httpsListen = bindLoopback(httpsPort);
	CHECK(httpListen != kTestInvalidSocket && httpsListen != kTestInvalidSocket, "Failed to bind loopback listeners");

	const std::string expectedPin = "4829";
	std::atomic<bool> stopServer{false};
	std::atomic<bool> isPaired{false};
	std::atomic<int> dropFirstHttpsConnects{1}; // exercises Stage 5 transient HTTPS retry!

	// Shared mock pairing state
	std::vector<uint8_t> aesKey;
	std::vector<uint8_t> serverChallenge = IdentityManager::randomBytes(16);
	std::vector<uint8_t> serverSecret = IdentityManager::randomBytes(16);
	std::vector<uint8_t> clientCertSig;

	// Plain HTTP mock Sunshine server thread
	std::thread httpThread([&]() {
		while (!stopServer.load()) {
			fd_set fds;
			FD_ZERO(&fds);
			FD_SET(httpListen, &fds);
			timeval tv{0, 50000};
			if (select(testSelectNfds(httpListen), &fds, nullptr, nullptr, &tv) <= 0)
				continue;
			test_socket_t c = accept(httpListen, nullptr, nullptr);
			if (c == kTestInvalidSocket)
				continue;

			char buf[8192] = {};
			int n = recv(c, buf, sizeof(buf) - 1, 0);
			if (n > 0) {
				std::string req(buf, n);
				std::string firstLine = req.substr(0, req.find("\r\n"));
				std::string path = parsePath(firstLine);
				auto params = parseQueryParams(firstLine);
				std::string xml;

				if (path == "/serverinfo") {
					xml = "<root status_code=\"200\">"
					      "<hostname>MockSunshinePC</hostname>"
					      "<appversion>7.1.431.-1</appversion>"
					      "<GfeVersion>3.23.0.74</GfeVersion>"
					      "<uniqueid>ABCD-1234-MOCK-HOST</uniqueid>"
					      "<HttpsPort>" +
					      std::to_string(httpsPort) +
					      "</HttpsPort>"
					      "<mac>AA:BB:CC:DD:EE:FF</mac>"
					      "<LocalIP>127.0.0.1</LocalIP>"
					      "<state>SUNSHINE_SERVER_FREE</state>"
					      "<currentgame>0</currentgame>"
					      "<PairStatus>" +
					      std::string(isPaired.load() ? "1" : "0") +
					      "</PairStatus>"
					      "<ServerCodecModeSupport>197377</ServerCodecModeSupport>"
					      "</root>";
				} else if (path == "/pair") {
					if (params["phrase"] == "getservercert") {
						auto salt = IdentityManager::fromHex(params["salt"]);
						auto clientCertBytes = IdentityManager::fromHex(params["clientcert"]);
						std::string clientCertStr(
							reinterpret_cast<const char *>(clientCertBytes.data()),
							clientCertBytes.size());
						clientCertSig =
							IdentityManager::extractCertSignatureFromPem(clientCertStr);

						std::vector<uint8_t> sp = salt;
						sp.insert(sp.end(), expectedPin.begin(), expectedPin.end());
						aesKey = NvPairingManager::hashBytes(true, sp);
						aesKey.resize(16);

						xml = "<root status_code=\"200\"><paired>1</paired><plaincert>" +
						      IdentityManager::toHex(serverCertPem) + "</plaincert></root>";
					} else if (params.count("clientchallenge")) {
						auto encCh = IdentityManager::fromHex(params["clientchallenge"]);
						auto randCh = NvPairingManager::aes128EcbCrypt(false, encCh, aesKey);

						std::vector<uint8_t> respIn;
						respIn.insert(respIn.end(), randCh.begin(), randCh.end());
						respIn.insert(respIn.end(), serverCertSig.begin(), serverCertSig.end());
						respIn.insert(respIn.end(), serverSecret.begin(), serverSecret.end());
						auto serverResp = NvPairingManager::hashBytes(true, respIn);

						std::vector<uint8_t> payload = serverResp;
						payload.insert(payload.end(), serverChallenge.begin(),
							       serverChallenge.end());
						auto encResp = NvPairingManager::aes128EcbCrypt(true, payload, aesKey);
						xml = "<root status_code=\"200\"><paired>1</paired><challengeresponse>" +
						      IdentityManager::toHex(encResp) + "</challengeresponse></root>";
					} else if (params.count("serverchallengeresp")) {
						auto serverSig =
							NvPairingManager::signDataRsaSha256(serverSecret, serverKeyPem);
						std::vector<uint8_t> ps = serverSecret;
						ps.insert(ps.end(), serverSig.begin(), serverSig.end());
						xml = "<root status_code=\"200\"><paired>1</paired><pairingsecret>" +
						      IdentityManager::toHex(ps) + "</pairingsecret></root>";
					} else if (params.count("clientpairingsecret")) {
						xml = "<root status_code=\"200\"><paired>1</paired></root>";
					}
				} else if (path == "/unpair") {
					xml = "<root status_code=\"200\"></root>";
				}

				std::string resp = "HTTP/1.1 200 OK\r\nContent-Type: application/xml\r\nContent-Length: " +
						   std::to_string(xml.size()) + "\r\nConnection: close\r\n\r\n" + xml;
				send(c, resp.data(), static_cast<int>(resp.size()), 0);
			}
			testCloseSocket(c);
		}
	});

	// HTTPS (MbedTLS server requiring client cert!) mock Sunshine server thread
	std::thread httpsThread([&]() {
		mbedtls_entropy_context entropy;
		mbedtls_ctr_drbg_context drbg;
		mbedtls_ssl_config conf;
		mbedtls_x509_crt srvCert;
		mbedtls_pk_context srvKey;
		mbedtls_entropy_init(&entropy);
		mbedtls_ctr_drbg_init(&drbg);
		mbedtls_ssl_config_init(&conf);
		mbedtls_x509_crt_init(&srvCert);
		mbedtls_pk_init(&srvKey);

		const char *pers = "mock-https";
		mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy,
				      reinterpret_cast<const unsigned char *>(pers), std::strlen(pers));
		mbedtls_x509_crt_parse(&srvCert, reinterpret_cast<const unsigned char *>(serverCertPem.c_str()),
				       serverCertPem.size() + 1);
#if MBEDTLS_VERSION_MAJOR >= 3
		mbedtls_pk_parse_key(&srvKey, reinterpret_cast<const unsigned char *>(serverKeyPem.c_str()),
				     serverKeyPem.size() + 1, nullptr, 0, mbedtls_ctr_drbg_random, &drbg);
#else
		mbedtls_pk_parse_key(&srvKey, reinterpret_cast<const unsigned char *>(serverKeyPem.c_str()),
				     serverKeyPem.size() + 1, nullptr, 0);
#endif
		mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM,
					    MBEDTLS_SSL_PRESET_DEFAULT);
		mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);
		mbedtls_ssl_conf_own_cert(&conf, &srvCert, &srvKey);
		mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_OPTIONAL);
		mbedtls_ssl_conf_ca_chain(&conf, &srvCert, nullptr);

		while (!stopServer.load()) {
			fd_set fds;
			FD_ZERO(&fds);
			FD_SET(httpsListen, &fds);
			timeval tv{0, 50000};
			if (select(testSelectNfds(httpsListen), &fds, nullptr, nullptr, &tv) <= 0)
				continue;
			test_socket_t c = accept(httpsListen, nullptr, nullptr);
			if (c == kTestInvalidSocket)
				continue;
			if (dropFirstHttpsConnects.fetch_sub(1) > 0) {
				testCloseSocket(c);
				continue;
			}

			mbedtls_ssl_context ssl;
			mbedtls_ssl_init(&ssl);
			mbedtls_ssl_setup(&ssl, &conf);

			auto sendCb = [](void *ctx, const unsigned char *b, size_t l) -> int {
				test_socket_t s = *static_cast<test_socket_t *>(ctx);
				return static_cast<int>(send(s, reinterpret_cast<const char *>(b), static_cast<int>(l), 0));
			};
			auto recvCb = [](void *ctx, unsigned char *b, size_t l) -> int {
				test_socket_t s = *static_cast<test_socket_t *>(ctx);
				return static_cast<int>(recv(s, reinterpret_cast<char *>(b), static_cast<int>(l), 0));
			};
			mbedtls_ssl_set_bio(&ssl, &c, sendCb, recvCb, nullptr);

			if (mbedtls_ssl_handshake(&ssl) == 0) {
				unsigned char buf[4096] = {};
				int n = mbedtls_ssl_read(&ssl, buf, sizeof(buf) - 1);
				if (n > 0) {
					std::string req(reinterpret_cast<char *>(buf), n);
					std::string firstLine = req.substr(0, req.find("\r\n"));
					std::string path = parsePath(firstLine);
					auto params = parseQueryParams(firstLine);
					std::string xml;

					if (path == "/pair" && params["phrase"] == "pairchallenge") {
						isPaired.store(true);
						xml = "<root status_code=\"200\"><paired>1</paired></root>";
					} else if (path == "/serverinfo") {
						xml = "<root status_code=\"200\"><hostname>MockSunshinePC</hostname>"
						      "<appversion>7.1.431.-1</appversion><uniqueid>ABCD-1234-MOCK-HOST</uniqueid>"
						      "<HttpsPort>" +
						      std::to_string(httpsPort) +
						      "</HttpsPort><mac>AA:BB:CC:DD:EE:FF</mac>"
						      "<state>SUNSHINE_SERVER_FREE</state><currentgame>0</currentgame>"
						      "<PairStatus>1</PairStatus><ServerCodecModeSupport>197377</ServerCodecModeSupport></root>";
					} else if (path == "/applist") {
						xml = "<root status_code=\"200\">"
						      "<App><ID>881448767</ID><AppTitle>Desktop</AppTitle><IsHdrSupported>1</IsHdrSupported></App>"
						      "<App><ID>123456</ID><AppTitle>Steam Big Picture</AppTitle><IsHdrSupported>1</IsHdrSupported></App>"
						      "</root>";
					} else if (path == "/launch") {
						xml = "<root status_code=\"200\"><gamesession>1</gamesession>"
						      "<sessionUrl0>rtsp://127.0.0.1:48010</sessionUrl0></root>";
					}

					std::string resp =
						"HTTP/1.1 200 OK\r\nContent-Type: application/xml\r\nContent-Length: " +
						std::to_string(xml.size()) + "\r\nConnection: close\r\n\r\n" + xml;
					mbedtls_ssl_write(&ssl, reinterpret_cast<const unsigned char *>(resp.data()),
							  resp.size());
					mbedtls_ssl_close_notify(&ssl);
				}
			}
			mbedtls_ssl_free(&ssl);
			testCloseSocket(c);
		}

		mbedtls_pk_free(&srvKey);
		mbedtls_x509_crt_free(&srvCert);
		mbedtls_ssl_config_free(&conf);
		mbedtls_ctr_drbg_free(&drbg);
		mbedtls_entropy_free(&entropy);
	});

	// 1. Wrong PIN must be detected cleanly!
	PairResult wrongPin = NvPairingManager::pair("127.0.0.1", httpPort, "0000");
	CHECK(wrongPin.state == PairState::PinWrong,
	      "Expected PinWrong for bad PIN, got state=" + std::to_string(static_cast<int>(wrongPin.state)) + " (" +
		      wrongPin.errorMessage + ")");

	// 2. Correct PIN must pass all 5 stages including HTTPS mTLS pairchallenge!
	PairResult goodPair = NvPairingManager::pair("127.0.0.1", httpPort, expectedPin);
	CHECK(goodPair.state == PairState::Paired,
	      "Expected Paired for valid PIN, got: " + goodPair.errorMessage);
	CHECK(goodPair.serverInfo.uuid == "ABCD-1234-MOCK-HOST", "Server UUID mismatch");
	CHECK(goodPair.serverInfo.httpsPort == httpsPort, "Dynamic HttpsPort mismatch");

	// 3. HTTPS /applist & /launch using pinned server certificate
	NvHttp http("127.0.0.1", httpPort, httpsPort, goodPair.serverCertPem, true);
	std::vector<NvApp> apps;
	CHECK(http.getAppList(apps).ok() && apps.size() == 2 && apps[0].name == "Desktop",
	      "HTTPS /applist failed");

	StreamSettings st;
	st.width = 2560;
	st.height = 1440;
	st.fps = 120;
	st.bitrateKbps = 120000;
	st.codec = CodecPreference::Hevc;
	st.enableHdr = true;
	st.localAudioPlayMode = true;
	auto scfg = MoonlightSession::buildStreamConfig(st, goodPair.serverInfo);
	CHECK((scfg.supportedVideoFormats & VIDEO_FORMAT_H265_MAIN10) != 0, "Expected HEVC Main10 negotiated");

	std::string rtspUrl;
	CHECK(http.startApp("launch", false, apps[0].id, scfg, false, true, rtspUrl).ok() &&
		      rtspUrl == "rtsp://127.0.0.1:48010",
	      "HTTPS /launch failed or sessionUrl0 mismatch");

	// 4. Cert-pinning rejection test: wrong pinned cert MUST fail with CertMismatch!
	NvHttp badPinHttp("127.0.0.1", httpPort, httpsPort, IdentityManager::instance().certPem(), true);
	NvHttpResult badRes = badPinHttp.rawGet(true, "applist", "", 3000);
	CHECK(!badRes.ok() && badRes.code == NvHttpErrorCode::CertMismatch,
	      "Expected CertMismatch when pinned cert does not match server!");

	stopServer.store(true);
	testCloseSocket(httpListen);
	testCloseSocket(httpsListen);
	httpThread.join();
	httpsThread.join();

	std::cout << "[PASS] testLoopbackPairingAndHttps (5-stage PIN + mTLS + cert pinning + /applist + /launch)"
		  << std::endl;
	return true;
}

bool testDecoders()
{
	std::string codecErr;
	CHECK(CodecBackendLoader::getApi(&codecErr) != nullptr, "Failed to load dynamic codec backend: " + codecErr);
	std::cout << "  Loaded dynamic codec backend: " << CodecBackendLoader::activeBackendName() << std::endl;

	// 1. VideoDecoderProxy init with D3D11VA hardware acceleration for H.264, HEVC, and AV1
	VideoDecoderProxy vdec;
	vdec.setPreferHardware(true);
	vdec.setReservedSlotMask(0x1Fu);
	vdec.setObsFrameIntervalNs(16666667ULL);
	CHECK(vdec.init(VIDEO_FORMAT_H264, 1920, 1080, 60) == 0, "VideoDecoder H.264 init failed");
	auto h264Stats = vdec.stats();
	std::cout << "  H.264 decoder backend: " << h264Stats.hwDeviceName << std::endl;

	CHECK(vdec.init(VIDEO_FORMAT_H265_MAIN10, 2560, 1440, 120) == 0, "VideoDecoder HEVC Main10 init failed");
	auto hevcStats = vdec.stats();
	std::cout << "  HEVC Main10 decoder backend: " << hevcStats.hwDeviceName << std::endl;

	CHECK(vdec.init(VIDEO_FORMAT_AV1_MAIN8, 1920, 1080, 60) == 0, "VideoDecoder AV1 init failed");
	auto av1Stats = vdec.stats();
	std::cout << "  AV1 decoder backend: " << av1Stats.hwDeviceName << std::endl;
	vdec.setReservedSlotMask(0);
	vdec.cleanup();

	// 2. AudioDecoderProxy init + packet-loss silence concealment for Stereo (family 0) and 5.1 Surround (family 255)
	AudioDecoderProxy adec;
	int silenceCallbacks = 0;
	uint32_t lastSilenceFrames = 0;
	uint32_t lastSilenceRate = 0;
	int lastSilenceCh = 0;
	bool silenceAllZero = true;
	adec.setAudioCallback([&](const DecodedAudioFrame &f) {
		silenceCallbacks++;
		lastSilenceFrames = f.frames;
		lastSilenceRate = f.sampleRate;
		lastSilenceCh = f.channelCount;
		for (int ch = 0; ch < f.channelCount && ch < 8; ++ch) {
			if (!f.planes[ch]) {
				silenceAllZero = false;
				return;
			}
			const auto *samples = reinterpret_cast<const float *>(f.planes[ch]);
			for (uint32_t i = 0; i < f.frames; ++i) {
				if (samples[i] != 0.0f) {
					silenceAllZero = false;
					return;
				}
			}
		}
	});

	OPUS_MULTISTREAM_CONFIGURATION stereoCfg = {};
	stereoCfg.sampleRate = 48000;
	stereoCfg.channelCount = 2;
	stereoCfg.streams = 1;
	stereoCfg.coupledStreams = 1;
	stereoCfg.samplesPerFrame = 240;
	stereoCfg.mapping[0] = 0;
	stereoCfg.mapping[1] = 1;
	CHECK(adec.init(AUDIO_CONFIGURATION_STEREO, &stereoCfg) == 0, "AudioDecoder Stereo Opus init failed");
	adec.decodeAndPlaySample(nullptr, 0);
	CHECK(silenceCallbacks == 1 && lastSilenceFrames == 240 && lastSilenceRate == 48000 && lastSilenceCh == 2 &&
		      silenceAllZero,
	      "AudioDecoder stereo silence concealment failed");

	OPUS_MULTISTREAM_CONFIGURATION surr51 = {};
	surr51.sampleRate = 48000;
	surr51.channelCount = 6;
	surr51.streams = 4;
	surr51.coupledStreams = 2;
	surr51.samplesPerFrame = 240;
	surr51.mapping[0] = 0;
	surr51.mapping[1] = 4;
	surr51.mapping[2] = 1;
	surr51.mapping[3] = 5;
	surr51.mapping[4] = 2;
	surr51.mapping[5] = 3;
	CHECK(adec.init(AUDIO_CONFIGURATION_51_SURROUND, &surr51) == 0, "AudioDecoder 5.1 Opus init failed");
	adec.decodeAndPlaySample(nullptr, 0);
	CHECK(silenceCallbacks == 2 && lastSilenceFrames == 240 && lastSilenceRate == 48000 && lastSilenceCh == 6 &&
		      silenceAllZero,
	      "AudioDecoder 5.1 silence concealment failed");
	adec.cleanup();

	std::cout << "[PASS] testDecoders (" << CodecBackendLoader::activeBackendName()
		  << " H.264/HEVC/AV1 + Stereo/5.1 Opus + silence concealment)" << std::endl;
	return true;
}

bool testFramePacer()
{
	FramePacer pacer;
	auto advance = [&](size_t count, uint64_t age) {
		return pacer.advance(count, [age](size_t) { return age; });
	};
	StreamSettings settings;
	settings.obsFrameIntervalNs = 16666667;
	CHECK(settings.bltThrottleIntervalNs() == 0, "Buffered decoding must retain closely spaced blits");
	settings.lowestLatencyUnbuffered = true;
	CHECK(settings.bltThrottleIntervalNs() == settings.obsFrameIntervalNs, "Unbuffered throttle lost");

	for (int ratio : {1, 2}) {
		pacer.reset();
		pacer.configure(6000 * ratio, 16666667, false);
		CHECK(advance(0, 0) == 0 && pacer.stats().repeated == 0, "Counted a startup repeat");
		size_t queued = 0;
		for (int tick = 0; tick < 180; ++tick) {
			// A complete burst every three ticks, with no arrivals on the next two.
			if (tick % 3 == 0) {
				queued += 3 * ratio;
			}
			size_t taken = advance(queued, (tick % 3) * 16666667ULL);
			CHECK(taken == static_cast<size_t>(ratio), "Burst did not play out at the OBS cadence");
			queued -= taken;
		}
		CHECK(!queued && !pacer.stats().repeated && !pacer.stats().skipped, "Incorrect rate conversion counts");
		CHECK(!advance(0, 0) && pacer.stats().repeated == 1, "Missed an underrun");
		CHECK(advance(2 * ratio, 0) == static_cast<size_t>(ratio), "Underrun consumed the next burst");
	}

	pacer.reset();
	pacer.configure(6000, 16666667, false);
	CHECK(advance(1, 0) == 1 && advance(4, 12000000) == 1 && advance(3, 26500000) == 1 &&
		      advance(2, 39000000) == 1 && advance(1, 51000000) == 1,
	      "A short burst of four should last four ticks");
	CHECK(!pacer.stats().skipped && !pacer.stats().repeated && advance(4, 30000000) == 2,
	      "Do not retain an extra frame for older backlogs");

	pacer.reset();
	pacer.configure(6000, 16666666, false);
	CHECK(pacer.accept(12) && !pacer.accept(11) && pacer.accept(13), "Accepted a stale GPU completion");
	CHECK(pacer.stats().outOfOrder == 1, "Missed an out-of-order completion");
	CHECK(advance(6, 0) == 4 && pacer.stats().skipped == 3, "Reserve should be bounded");
	CHECK(advance(3, 60000000) == 3 && pacer.stats().skipped == 5, "Stale backlog was replayed");
	pacer.evicted();
	CHECK(pacer.stats().skipped == 6, "Queue eviction was not counted");
	pacer.configure(6000, 16666667, true);
	CHECK(advance(4, 0) == 4 && pacer.stats().skipped == 9, "Unbuffered mode should show the newest frame");

	pacer.reset();
	CHECK(pacer.accept(1) && !pacer.stats().repeated && !pacer.stats().skipped && !pacer.stats().outOfOrder,
	      "Session reset retained old timestamps or counters");
	pacer.configure(6000, 16666667, false);
	for (int i = 0; i < 29; ++i) {
		CHECK(advance(3, 38000000) == 1, "A brief backlog should remain available");
	}
	CHECK(advance(3, 38000000) == 2, "Steady input retained unnecessary delay");
	CHECK(advance(2, 21000000) == 1, "Recovery took too many frames");
	// After a genuine 60 Hz underrun, keep the next spare through a second
	// gap, even if half a second of smooth delivery separates them.
	pacer.reset();
	CHECK(advance(1, 0) == 1 && !advance(0, 0), "Expected a real underrun");
	for (int tick = 0; tick < 60; ++tick) {
		CHECK(advance(2, 29000000) == 1, "Trimmed a needed recovery frame");
	}
	CHECK(advance(1, 29000000) == 1 && pacer.stats().repeated == 1 && pacer.stats().skipped == 0,
	      "Second gap should consume the spare without another repeat");
	size_t trims = 0;
	for (int tick = 0; tick < 61; ++tick) {
		trims += advance(2, 29000000) - 1;
	}
	CHECK(trims == 1, "Recovery delay should expire after stable delivery");
	pacer.reset();
	pacer.configure(12000, 16666667, false);
	CHECK(advance(1, 0) == 1 && pacer.stats().singleAdvances == 0, "Counted initial 120 FPS picture");
	for (int tick = 0; tick < 180; ++tick) {
		CHECK(advance(4, 31000000) == 2, "Lost 120 FPS reserve under light jitter");
	}
	CHECK(advance(2, 31000000) == 2 && !pacer.stats().skipped && !pacer.stats().repeated,
	      "Rate conversion should absorb an empty arrival tick");
	CHECK(advance(1, 1000000) == 1 && pacer.stats().singleAdvances == 1 && !pacer.stats().repeated &&
		      !pacer.stats().skipped,
	      "One-frame advance at double rate was not distinguished from a repeat");
	CHECK(advance(4, 51000000) == 4, "Extra buffering retained a stale backlog");
	pacer.configure(12000, 16666667, true);
	CHECK(advance(4, 31000000) == 4, "Unbuffered mode must bypass reserves");
	pacer.reset();
	CHECK(pacer.stats().singleAdvances == 0, "Reconnect retained old cadence counts");
	// A deferred picture and the next three-frame burst arrived together.
	// Expiring the entire queue here produced two extra freezes on the real trace.
	pacer.configure(6000, 16666667, false);
	const uint64_t ages[] = {54000000, 7100000, 4600000, 2300000};
	CHECK(pacer.advance(4, [&](size_t offset) { return ages[offset]; }) == 2 && advance(2, 21000000) == 1 &&
		      advance(1, 35000000) == 1 && pacer.stats().skipped == 1 && pacer.stats().repeated == 0,
	      "One expired completion flushed a fresh burst");
	CHECK(pacer.advance(4, [](size_t i) { return i < 2 ? 60000000ULL : 12000000ULL; }) == 3,
	      "Failed to skip all expired frames");
	pacer.reset();
	pacer.configure(9000, 16666667, false);
	size_t consumed = 0;
	for (int i = 0; i < 120; ++i) {
		consumed += advance(2, 0);
	}
	CHECK(consumed == 180 && !pacer.stats().skipped, "Fractional rate conversion drifted");

	pacer.reset();
	pacer.configure(3000, 16666667, false);
	CHECK(advance(2, 0) == 1 && !advance(1, 16000000) && advance(1, 33000000) == 1,
	      "Lower input rates should hold pictures across ticks");
	pacer.reset();
	pacer.configure(5994, 16683333, false);
	CHECK(advance(1, 0) == 1 && advance(1, 0) == 1, "Rounded 59.94 interval lost a tick");
	CHECK(pacer.advanceLatest(3) == 3 && pacer.stats().skipped == 2, "CPU buffer overwrites were missed");
	std::cout << "[PASS] testFramePacer" << std::endl;
	return true;
}

#ifdef _WIN32
bool testD3D11FrameOrder()
{
	using Query = D3D11FrameQueue::Query;
	using Status = ZeroCopyStatus;
	D3D11FrameQueue queue;
	D3D11FrameQueue::Batch batch;
	auto submit = [&](uint32_t slot, uint64_t stamp) {
		GpuSharedFrame frame{};
		frame.slotIndex = slot;
		frame.timestampNs = stamp;
		return queue.submit(frame);
	};
	auto complete = [](uint32_t) {
		return Query::Complete;
	};
	auto waiting = [](uint32_t) {
		return Query::Pending;
	};

	// Observed under load: 139 missed its wait, became ready during 140's
	// wait, and used to arrive on the next submission, after 140.
	CHECK(submit(2, 138) && queue.collect(batch, complete) == Status::Ready && batch.count == 1,
	      "First frame did not pass through immediately");
	CHECK(submit(3, 139) && queue.collect(batch, waiting) == Status::Deferred && !batch.count,
	      "In-flight frame was published early");
	CHECK(!submit(3, 140), "Reused an in-flight shared texture");
	CHECK(submit(4, 140) && queue.collect(batch, complete) == Status::Ready && batch.count == 2 &&
		      batch.frames[0].timestampNs == 139 && batch.frames[1].timestampNs == 140,
	      "A later blit overtook a completion or discarded it");
	CHECK(submit(5, 141) && queue.collect(batch, complete) == Status::Ready && batch.count == 1 &&
		      batch.frames[0].timestampNs == 141 && !queue.slotMask(),
	      "Replayed a completion on the following call");

	// Check all completion masks across ring wrap. Never publish past a
	// pending slot, even if a newer query is already signaled.
	constexpr uint32_t slots = D3D11FrameQueue::kSlotCount;
	for (uint32_t mask = 0; mask < (1u << slots); ++mask) {
		uint32_t prefix = 0;
		uint32_t held = 0;
		for (uint32_t i = 0; i < slots; ++i) {
			const uint32_t slot = (i + 6) % slots;
			CHECK(submit(slot, 100 + i), "Queue did not free an earlier texture");
			if (i == prefix && (mask & (1u << slot))) {
				++prefix;
			} else {
				held |= 1u << slot;
			}
		}
		CHECK(!submit(0, 999) && !submit(slots, 999), "Overfilled the shared ring");
		auto poll = [mask](uint32_t slot) {
			return mask & (1u << slot) ? Query::Complete : Query::Pending;
		};
		CHECK(queue.collect(batch, poll) == (prefix ? Status::Ready : Status::Deferred) &&
			      batch.count == prefix && queue.slotMask() == held,
		      "Incorrect ready prefix or pending reservations");
		for (uint32_t i = 0; i < batch.count; ++i) {
			CHECK(batch.frames[i].timestampNs == 100 + i, "Reordered a batch across ring wrap");
		}
		queue.collect(batch, complete);
		CHECK(batch.count == slots - prefix && !queue.slotMask(), "Lost or duplicated a pending frame");
		for (uint32_t i = 0; i < batch.count; ++i) {
			CHECK(batch.frames[i].timestampNs == 100 + prefix + i, "Late completion order changed");
		}
	}
	CHECK(submit(7, 1) && submit(0, 2), "Failed to prime error path");
	auto failure = [](uint32_t slot) {
		return slot ? Query::Complete : Query::Failed;
	};
	CHECK(queue.collect(batch, failure) == Status::Failed && !batch.count,
	      "Published a partial batch on query failure");
	queue.clear();
	CHECK(!queue.slotMask() && queue.collect(batch, complete) == Status::Deferred && !batch.count,
	      "Reset left old frames pending");
	std::cout << "[PASS] testD3D11FrameOrder (deferred blit, all 256 completion masks, reset)" << std::endl;
	return true;
}
#endif

bool testD3D11ZeroCopyInterop()
{
#ifdef _WIN32
	// Simulate FFmpeg's D3D11VA device + OBS's independent D3D11 device
	ID3D11Device *decDev = nullptr;
	ID3D11DeviceContext *decCtx = nullptr;
	D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
	HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
				       nullptr, 0, D3D11_SDK_VERSION, &decDev, &fl, &decCtx);
	if (FAILED(hr) || !decDev || !decCtx) {
		std::cout << "[SKIP] testD3D11ZeroCopyInterop (no hardware D3D11 video adapter available, hr=0x"
			  << std::hex << hr << std::dec << ")" << std::endl;
		return true;
	}

	ID3D11VideoDevice *videoDev = nullptr;
	ID3D11VideoContext *videoCtx = nullptr;
	if (FAILED(decDev->QueryInterface(__uuidof(ID3D11VideoDevice), reinterpret_cast<void **>(&videoDev))) ||
	    FAILED(decCtx->QueryInterface(__uuidof(ID3D11VideoContext), reinterpret_cast<void **>(&videoCtx)))) {
		if (videoCtx)
			videoCtx->Release();
		if (videoDev)
			videoDev->Release();
		decCtx->Release();
		decDev->Release();
		std::cout << "[SKIP] testD3D11ZeroCopyInterop (D3D11 adapter has no hardware video processor)" << std::endl;
		return true;
	}

	ID3D11Device *obsDev = nullptr;
	ID3D11DeviceContext *obsCtx = nullptr;
	hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &obsDev,
			       &fl, &obsCtx);
	CHECK(SUCCEEDED(hr) && obsDev && obsCtx, "Failed to create simulated OBS D3D11 device");

	D3D11ZeroCopy zc;
	CHECK(D3D11ZeroCopy::kSharedSlotCount == 8, "Expected 8 shared slots for adaptive FIFO pacing");

	// 1. Test SDR NV12 (macroblock-padded 1920x1088 -> cropped 1920x1080) -> BGRA8 shared texture
	D3D11_TEXTURE2D_DESC nv12Desc = {};
	nv12Desc.Width = 1920;
	nv12Desc.Height = 1088;
	nv12Desc.MipLevels = 1;
	nv12Desc.ArraySize = 2;
	nv12Desc.Format = DXGI_FORMAT_NV12;
	nv12Desc.SampleDesc.Count = 1;
	nv12Desc.Usage = D3D11_USAGE_DEFAULT;
	nv12Desc.BindFlags = D3D11_BIND_DECODER;
	ID3D11Texture2D *nv12Tex = nullptr;
	CHECK(SUCCEEDED(decDev->CreateTexture2D(&nv12Desc, nullptr, &nv12Tex)), "Failed to create NV12 test surface");

	D3D11FrameQueue::Batch ready;
	// A busy adapter may miss the bounded first wait. Reserve the ring while
	// polling so retries cannot submit a second copy or overwrite the first.
	auto firstFrame = [&](ID3D11Texture2D *texture, UINT slice, UINT width, UINT height, bool hdr, uint64_t stamp) {
		ZeroCopyStatus status;
		const auto timeout = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
		do {
			status = zc.processRawTexture(decDev, decCtx, videoDev, videoCtx, texture, slice, width, height,
						      hdr, false, hdr ? COLORSPACE_REC_2020 : COLORSPACE_REC_709, stamp,
						      ready, 16667);
			if (status != ZeroCopyStatus::Deferred)
				break;
			zc.setReservedSlotMask(0xFFu);
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		} while (std::chrono::steady_clock::now() < timeout);
		zc.setReservedSlotMask(0);
		return status == ZeroCopyStatus::Ready && ready.count == 1 && ready.frames[0].timestampNs == stamp;
	};
	CHECK(firstFrame(nv12Tex, 1, 1920, 1080, false, 1000), "D3D11ZeroCopy NV12->BGRA8 failed");
	const auto sdrFrame = ready.frames[0];
	CHECK(sdrFrame.sharedHandle != 0 && sdrFrame.width == 1920 && sdrFrame.height == 1080 && !sdrFrame.hdrScrgb,
	      "Unexpected SDR shared frame metadata");

	// 1b. Reader-aware slot reservation: reserved slots (e.g. OBS latched + 4 FIFO slots) must NEVER be overwritten!
	const uint32_t reservedMask = (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4);
	zc.setReservedSlotMask(reservedMask);
	int readyCount = 0;
	int deferredCount = 0;
	for (int iter = 0; iter < 12; ++iter) {
		ZeroCopyStatus st = zc.processRawTexture(decDev, decCtx, videoDev, videoCtx, nv12Tex, 1, 1920, 1080,
							 false, false, COLORSPACE_REC_709, 2000 + iter * 1000, ready,
							 16667);
		CHECK(st != ZeroCopyStatus::Failed,
		      "Reader-aware slot selection unexpectedly failed (iter=" + std::to_string(iter) + ")");
		if (st == ZeroCopyStatus::Ready) {
			for (uint32_t i = 0; i < ready.count; ++i) {
				++readyCount;
				CHECK((reservedMask & (1u << ready.frames[i].slotIndex)) == 0,
				      "D3D11ZeroCopy overwrote an OBS-reserved slot!");
			}
		} else {
			deferredCount++;
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
	}
	std::cout << "  Reader-aware 8-slot ring test: ready=" << readyCount << " deferred=" << deferredCount
		  << std::endl;
	CHECK(readyCount >= 6, "Expected at least 6 Ready frames across 12 reader-aware zero-copy iterations");
	// A full ring may still retire previously deferred work. It must never
	// submit a new blit or fall back to CPU just because all slots are held.
	zc.setReservedSlotMask(0xFFu);
	for (uint32_t iter = 0; iter <= D3D11ZeroCopy::kSharedSlotCount; ++iter) {
		auto status = zc.processRawTexture(decDev, decCtx, videoDev, videoCtx, nv12Tex, 1, 1920, 1080, false,
						   false, COLORSPACE_REC_709, 99999, ready, 16667);
		if (status == ZeroCopyStatus::Deferred)
			break;
		CHECK(status == ZeroCopyStatus::Ready && ready.count && iter < D3D11ZeroCopy::kSharedSlotCount,
		      "Full ring should defer once outstanding frames have retired");
		for (uint32_t i = 0; i < ready.count; ++i) {
			CHECK(ready.frames[i].timestampNs < 99999, "Overwrote a reserved slot");
		}
	}
	zc.setReservedSlotMask(0u);

	ID3D11Texture2D *openedSdr = nullptr;
	hr = obsDev->OpenSharedResource(reinterpret_cast<HANDLE>(static_cast<uintptr_t>(sdrFrame.sharedHandle)),
					__uuidof(ID3D11Texture2D), reinterpret_cast<void **>(&openedSdr));
	CHECK(SUCCEEDED(hr) && openedSdr != nullptr, "Simulated OBS OpenSharedResource failed for SDR BGRA8");
	D3D11_TEXTURE2D_DESC openedDesc = {};
	openedSdr->GetDesc(&openedDesc);
	CHECK(openedDesc.Width == 1920 && openedDesc.Height == 1080 && openedDesc.Format == DXGI_FORMAT_B8G8R8A8_UNORM,
	      "Opened SDR texture dimensions/format mismatch");
	D3D11TextureReads reads;
	CHECK(!reads.prepare(nullptr, 0) && !reads.prepare(obsDev, D3D11ZeroCopy::kSharedSlotCount),
	      "Invalid OBS read accepted");
	const uint32_t slot = sdrFrame.slotIndex;
	const uint32_t otherSlot = (slot + 1) % D3D11ZeroCopy::kSharedSlotCount;
	openedDesc.Usage = D3D11_USAGE_STAGING;
	openedDesc.BindFlags = 0;
	openedDesc.MiscFlags = 0;
	openedDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ID3D11Texture2D *stage = nullptr;
	CHECK(SUCCEEDED(obsDev->CreateTexture2D(&openedDesc, nullptr, &stage)), "Failed to create readback");
	for (int draw = 0; draw < 2; ++draw) {
		CHECK(reads.prepare(obsDev, slot), "Failed to prepare OBS GPU read");
		obsCtx->CopyResource(stage, openedSdr);
		reads.finishDraw(slot);
		CHECK(reads.pendingMask() == (1u << slot), "Lost an in-flight OBS read");
	}
	obsCtx->Flush();
	D3D11_MAPPED_SUBRESOURCE mapped{};
	CHECK(SUCCEEDED(obsCtx->Map(stage, 0, D3D11_MAP_READ, 0, &mapped)), "Failed to read shared image");
	obsCtx->Unmap(stage, 0);
	const auto readLimit = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
	while (reads.pendingMask() && std::chrono::steady_clock::now() < readLimit) {
		CHECK(reads.prepare(obsDev, otherSlot), "Failed to check the previous read");
		std::this_thread::yield();
	}
	CHECK(!reads.pendingMask(), "Completed OBS read kept a slot reserved");
	reads.finishDraw(otherSlot);
	reads.reset();
	CHECK(!reads.pendingMask(), "Old reader slots leaked into a new generation");
	stage->Release();
	openedSdr->Release();
	nv12Tex->Release();

	// 2. Test HDR10 P010 -> RGBA16F scRGB shared texture
	D3D11_TEXTURE2D_DESC p010Desc = nv12Desc;
	p010Desc.Width = 2560;
	p010Desc.Height = 1440;
	p010Desc.Format = DXGI_FORMAT_P010;
	ID3D11Texture2D *p010Tex = nullptr;
	CHECK(SUCCEEDED(decDev->CreateTexture2D(&p010Desc, nullptr, &p010Tex)), "Failed to create P010 test surface");

	CHECK(firstFrame(p010Tex, 0, 2560, 1440, true, 2000), "D3D11ZeroCopy P010->RGBA16F failed");
	const auto hdrFrame = ready.frames[0];
	CHECK(hdrFrame.sharedHandle != 0 && hdrFrame.generation > sdrFrame.generation && hdrFrame.width == 2560 &&
		      hdrFrame.height == 1440,
	      "Unexpected HDR shared frame metadata");

	ID3D11Texture2D *openedHdr = nullptr;
	hr = obsDev->OpenSharedResource(reinterpret_cast<HANDLE>(static_cast<uintptr_t>(hdrFrame.sharedHandle)),
					__uuidof(ID3D11Texture2D), reinterpret_cast<void **>(&openedHdr));
	CHECK(SUCCEEDED(hr) && openedHdr != nullptr, "Simulated OBS OpenSharedResource failed for HDR texture");
	openedHdr->GetDesc(&openedDesc);
	std::cout << "  D3D11 Zero-Copy HDR output format: "
		  << (openedDesc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? "RGBA16F (scRGB HDR)" : "BGRA8 (SDR fallback)")
		  << std::endl;
	openedHdr->Release();
	p010Tex->Release();

	zc.reset();
	obsCtx->Release();
	obsDev->Release();
	videoCtx->Release();
	videoDev->Release();
	decCtx->Release();
	decDev->Release();
	std::cout << "[PASS] testD3D11ZeroCopyInterop (8-slot reader-aware ring + NV12->BGRA8 + P010->RGBA16F)"
		  << std::endl;
#endif
	return true;
}

bool testUpdateChecker()
{
	// 1. Semver normalization & comparison
	CHECK(UpdateChecker::normalizeVersion(" v0.2.1 ") == "0.2.1", "normalizeVersion failed");
	CHECK(UpdateChecker::compareSemver("0.1.0", "0.1.1") < 0, "0.1.0 < 0.1.1 failed");
	CHECK(UpdateChecker::compareSemver("0.1.9", "0.2.0") < 0, "0.1.9 < 0.2.0 failed");
	CHECK(UpdateChecker::compareSemver("0.2.0", "1.0.0") < 0, "0.2.0 < 1.0.0 failed");
	CHECK(UpdateChecker::compareSemver("v1.2.3", "1.2.3") == 0, "v1.2.3 == 1.2.3 failed");
	CHECK(UpdateChecker::compareSemver("0.2.0-beta.1", "0.2.0") < 0, "prerelease < stable failed");
	CHECK(UpdateChecker::compareSemver("0.2.0", "0.1.9") > 0, "0.2.0 > 0.1.9 failed");

	// 2. Startup popup dismissal semantics
	CHECK(UpdateChecker::shouldPromptOnStartup("0.1.0", "0.2.0", ""),
	      "Should prompt for newer version when nothing dismissed");
	CHECK(!UpdateChecker::shouldPromptOnStartup("0.1.0", "0.2.0", "0.2.0"),
	      "Must NOT prompt on startup once user dismissed 0.2.0");
	CHECK(!UpdateChecker::shouldPromptOnStartup("0.1.0", "0.2.0", "v0.2.0"),
	      "Dismiss check must ignore leading v");
	CHECK(UpdateChecker::shouldPromptOnStartup("0.1.0", "0.2.1", "0.2.0"),
	      "Must prompt again when an even newer version (0.2.1) ships");
	CHECK(!UpdateChecker::shouldPromptOnStartup("0.2.0", "0.2.0", ""),
	      "Must NOT prompt when already on latest version");
	CHECK(!UpdateChecker::shouldPromptOnStartup("0.3.0", "0.2.0", ""),
	      "Must NOT prompt when ahead of latest release");

	// 3. GitHub Releases API JSON parsing
	const std::string mockReleaseJson = R"({
		"tag_name": "v0.2.0",
		"name": "Moonlight OBS v0.2.0",
		"draft": false,
		"body": "### What's New\n- Auto-updater\n- Faster AV1 zero-copy",
		"html_url": "https://github.com/Paragon-Tweaks/moonlight-obs/releases/tag/v0.2.0",
		"assets": [
			{
				"name": "SHA256SUMS.txt",
				"size": 256,
				"browser_download_url": "https://github.com/Paragon-Tweaks/moonlight-obs/releases/download/v0.2.0/SHA256SUMS.txt"
			},
			{
				"name": "moonlight-obs-0.2.0-windows-x64.zip",
				"size": 1200000,
				"browser_download_url": "https://github.com/Paragon-Tweaks/moonlight-obs/releases/download/v0.2.0/moonlight-obs-0.2.0-windows-x64.zip"
			},
			{
				"name": "MoonlightOBS-Setup-0.2.0.exe",
				"size": 2500000,
				"browser_download_url": "https://github.com/Paragon-Tweaks/moonlight-obs/releases/download/v0.2.0/MoonlightOBS-Setup-0.2.0.exe"
			}
		]
	})";
	ReleaseInfo info;
	CHECK(UpdateChecker::parseGitHubReleaseJson(mockReleaseJson, info), "parseGitHubReleaseJson failed");
	CHECK(info.version == "0.2.0", "Parsed version mismatch");
	CHECK(info.installerFileName == "MoonlightOBS-Setup-0.2.0.exe", "Did not pick .exe installer asset");
	CHECK(info.installerSize == 2500000, "Installer size mismatch");
	CHECK(info.htmlUrl.find("/releases/tag/v0.2.0") != std::string::npos, "htmlUrl mismatch");

	// Draft release must be rejected
	ReleaseInfo draftInfo;
	CHECK(!UpdateChecker::parseGitHubReleaseJson(R"({"tag_name":"v9.9.9","draft":true})", draftInfo),
	      "Draft release should not be accepted");

	// 4. Persistence of autoCheckUpdates and dismissedUpdateVersion in PluginConfig
	auto tmpCfg = std::filesystem::temp_directory_path() / "moonlight-obs-test-updater-config.json";
	std::error_code ec;
	std::filesystem::remove(tmpCfg, ec);
	CHECK(PluginConfig::instance().loadFromFile(tmpCfg.string()), "Failed to load fresh updater config");
	CHECK(PluginConfig::instance().autoCheckUpdates(), "autoCheckUpdates should default to true");
	CHECK(PluginConfig::instance().dismissedUpdateVersion().empty(), "dismissedUpdateVersion should default empty");
	PluginConfig::instance().setAutoCheckUpdates(false);
	PluginConfig::instance().setDismissedUpdateVersion("0.2.0");

	CHECK(PluginConfig::instance().loadFromFile(tmpCfg.string()), "Failed to reload updater config");
	CHECK(!PluginConfig::instance().autoCheckUpdates(), "autoCheckUpdates=false did not persist");
	CHECK(PluginConfig::instance().dismissedUpdateVersion() == "0.2.0", "dismissedUpdateVersion did not persist");
	std::filesystem::remove(tmpCfg, ec);

	std::cout << "[PASS] testUpdateChecker (semver + dismiss semantics + GitHub JSON + config persistence)"
		  << std::endl;
	return true;
}

// M1: chunked-transfer integer overflow + response size cap
bool testChunkedAndResponseCap()
{
	std::string out;
	// Classic 64-bit wraparound: pos + 0xFFFFFFFFFFFFFFEE overflows. Must be rejected (no crash / hang / OOB read).
	CHECK(!NvHttp::decodeChunkedBody("FFFFFFFFFFFFFFEE\r\nabc\r\n0\r\n\r\n", out),
	      "Overflowing chunk size FFFFFFFFFFFFFFEE must be rejected");
	CHECK(out.size() <= 3, "Overflowing chunk must not produce a body");
	CHECK(!NvHttp::decodeChunkedBody("FFFFFFFF\r\nabc\r\n", out), "Chunk larger than buffer must be rejected");
	CHECK(!NvHttp::decodeChunkedBody("12xz\r\nabc\r\n", out), "Non-hex chunk size must be rejected");
	CHECK(!NvHttp::decodeChunkedBody("123456789\r\nabc\r\n", out), "Over-long chunk size must be rejected");
	CHECK(NvHttp::decodeChunkedBody("3\r\nabc\r\n2;ext=1\r\nde\r\n0\r\n\r\n", out) && out == "abcde",
	      "Valid chunked body failed to decode");

	// Loopback server streaming a 3 MB response: client must stop at the 2 MB cap with a clean error.
	NvHttp::ensureSocketsInitialized();
	test_socket_t listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	CHECK(listenSock != kTestInvalidSocket, "socket() failed");
	sockaddr_in addr = {};
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	CHECK(bind(listenSock, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0 && listen(listenSock, 4) == 0,
	      "bind/listen failed");
	test_socklen_t alen = sizeof(addr);
	getsockname(listenSock, reinterpret_cast<sockaddr *>(&addr), &alen);
	uint16_t port = ntohs(addr.sin_port);

	std::thread server([listenSock]() {
		test_socket_t c = accept(listenSock, nullptr, nullptr);
		if (c == kTestInvalidSocket)
			return;
		char reqBuf[4096];
		recv(c, reqBuf, sizeof(reqBuf), 0);
		std::string hdr = "HTTP/1.1 200 OK\r\nContent-Type: application/xml\r\nConnection: close\r\n\r\n";
		send(c, hdr.data(), static_cast<int>(hdr.size()), 0);
		std::string junk(64 * 1024, 'A');
		for (int i = 0; i < 48; ++i) { // 3 MB
			if (send(c, junk.data(), static_cast<int>(junk.size()), 0) <= 0)
				break;
		}
		testCloseSocket(c);
	});

	NvHttp http("127.0.0.1", port, 0, "", true);
	NvHttpResult res = http.rawGet(false, "serverinfo", "", 10000);
	server.join();
	testCloseSocket(listenSock);
	CHECK(!res.ok() && res.errorMessage.find("too large") != std::string::npos,
	      "Expected oversized response to be rejected, got: " + res.errorMessage);

	std::cout << "[PASS] testChunkedAndResponseCap (overflow-safe chunk decoding + 2 MB response cap)" << std::endl;
	return true;
}

// M3 + L6 + L3: host string sanitization, mDNS target filtering, fail-closed RNG
bool testHostStringSanitizationAndDiscoveryFilters()
{
	std::string evil = std::string("<a href=\"\\\\evil\\share\">Gaming&PC</a>") + '\x01' + '\x1F' + '\x7F' + "OK";
	std::string clean = NvHttp::sanitizeHostString(evil);
	CHECK(clean.find_first_of("<>&") == std::string::npos, "Markup characters not stripped: " + clean);
	for (unsigned char c : clean) {
		CHECK(c >= 0x20 && c != 0x7F, "Control character not stripped");
	}
	CHECK(clean.find("GamingPC") != std::string::npos && clean.find("OK") != std::string::npos,
	      "Sanitizer removed legitimate text: " + clean);
	CHECK(NvHttp::sanitizeHostString(std::string(500, 'x')).size() == NvHttp::kMaxHostFieldLen,
	      "Hostname length cap not enforced");

	// XML entities decode to markup inside pugixml: parsed hostname / app names must still be plain text
	ServerInfo si;
	CHECK(NvHttp::parseServerInfoXml("<root status_code=\"200\"><uniqueid>U1</uniqueid>"
					 "<hostname>&lt;img src=\\\\10.0.0.5\\x&gt;PC&amp;1</hostname></root>",
					 47989, si),
	      "parseServerInfoXml failed");
	CHECK(si.hostname.find_first_of("<>&") == std::string::npos, "Hostname still contains markup: " + si.hostname);
	std::vector<NvApp> apps;
	CHECK(NvHttp::parseAppListXml("<root status_code=\"200\"><App><ID>5</ID><AppTitle>&lt;b&gt;Steam&lt;/b&gt;"
				      "</AppTitle></App></root>",
				      apps) &&
		      apps.size() == 1,
	      "parseAppListXml failed");
	CHECK(apps[0].name.find_first_of("<>&") == std::string::npos, "App name still contains markup");
	NvHttpResult st = NvHttp::verifyXmlResponseStatus(
		"<root status_code=\"500\" status_message=\"&lt;a href='file://x'&gt;oops&lt;/a&gt;\"/>");
	CHECK(st.errorMessage.find_first_of("<>") == std::string::npos, "status_message not sanitized");

	// L6: only private RFC1918 / link-local IPv4 accepted from mDNS
	CHECK(HostDiscovery::isPrivateLanIpv4("192.168.1.50"), "192.168/16 should be private");
	CHECK(HostDiscovery::isPrivateLanIpv4("10.20.30.40"), "10/8 should be private");
	CHECK(HostDiscovery::isPrivateLanIpv4("172.16.0.1") && HostDiscovery::isPrivateLanIpv4("172.31.255.254"),
	      "172.16/12 should be private");
	CHECK(HostDiscovery::isPrivateLanIpv4("169.254.10.10"), "Link-local should be accepted");
	CHECK(!HostDiscovery::isPrivateLanIpv4("172.32.0.1"), "172.32 is public");
	CHECK(!HostDiscovery::isPrivateLanIpv4("8.8.8.8"), "Public IP must be rejected");
	CHECK(!HostDiscovery::isPrivateLanIpv4("127.0.0.1"), "Loopback must be rejected");
	CHECK(!HostDiscovery::isPrivateLanIpv4("0.0.0.0"), "0.0.0.0 must be rejected");
	CHECK(!HostDiscovery::isPrivateLanIpv4("224.0.0.251"), "Multicast must be rejected");
	CHECK(!HostDiscovery::isPrivateLanIpv4("fe80::1") && !HostDiscovery::isPrivateLanIpv4(""),
	      "Non-IPv4 must be rejected");

	// L3: RNG never returns zero-length/zeroed output on success; PINs are always 4 digits
	auto r = IdentityManager::randomBytes(32);
	CHECK(r.size() == 32, "randomBytes size mismatch");
	bool allZero = std::all_of(r.begin(), r.end(), [](uint8_t b) { return b == 0; });
	CHECK(!allZero, "randomBytes returned all-zero bytes");
	for (int i = 0; i < 50; ++i) {
		std::string pin = IdentityManager::generatePairingPin();
		CHECK(pin.size() == 4 && std::all_of(pin.begin(), pin.end(), [](char c) { return c >= '0' && c <= '9'; }),
		      "Invalid pairing PIN: " + pin);
	}
	PairResult badPin = NvPairingManager::pair("127.0.0.1", 1, "");
	CHECK(badPin.state == PairState::Failed, "Empty PIN (RNG failure) must fail closed");

	std::cout << "[PASS] testHostStringSanitizationAndDiscoveryFilters (rich-text/UNC stripping + mDNS RFC1918 filter + RNG)"
		  << std::endl;
	return true;
}

// M7 + L7: updater URL / redirect / filename validation and Authenticode gate
bool testUpdaterUrlValidation()
{
	const std::string good =
		"https://github.com/Paragon-Tweaks/moonlight-obs/releases/download/v0.3.0/MoonlightOBS-Setup-0.3.0.exe";
	CHECK(UpdateChecker::isTrustedInstallerUrl(good), "Valid release installer URL rejected");
	CHECK(UpdateChecker::isTrustedDownloadUrl(good), "Valid download URL rejected");
	CHECK(UpdateChecker::isTrustedDownloadUrl(
		      "https://objects.githubusercontent.com/github-production-release-asset/123?X-Amz-Signature=abc"),
	      "GitHub CDN redirect target rejected");
	CHECK(UpdateChecker::isTrustedDownloadUrl("https://release-assets.githubusercontent.com/x/y?sig=1"),
	      "release-assets CDN rejected");

	// http://, foreign hosts, look-alike hosts, credentials, ports
	CHECK(!UpdateChecker::isTrustedDownloadUrl(
		      "http://github.com/Paragon-Tweaks/moonlight-obs/releases/download/v0.3.0/Setup.exe"),
	      "http:// must be rejected");
	CHECK(!UpdateChecker::isTrustedDownloadUrl("https://evil.example.com/Setup.exe"), "Foreign host accepted");
	CHECK(!UpdateChecker::isTrustedDownloadUrl("https://github.com.evil.com/Setup.exe"), "Look-alike host accepted");
	CHECK(!UpdateChecker::isTrustedDownloadUrl("https://github.com@evil.com/Setup.exe"), "Userinfo trick accepted");
	CHECK(!UpdateChecker::isTrustedDownloadUrl("https://github.com:8443/x.exe"), "Non-443 port accepted");
	CHECK(!UpdateChecker::isTrustedDownloadUrl("file://\\\\evil\\share\\Setup.exe"), "file:// accepted");

	// Installer URL must be THIS repo's release download path, no traversal
	CHECK(!UpdateChecker::isTrustedInstallerUrl(
		      "https://github.com/Other-Org/moonlight-obs/releases/download/v0.3.0/Setup.exe"),
	      "Other repo accepted");
	CHECK(!UpdateChecker::isTrustedInstallerUrl(
		      "https://github.com/Paragon-Tweaks/moonlight-obs/releases/download/v0.3.0/../../evil.exe"),
	      "Path traversal accepted");
	CHECK(!UpdateChecker::isTrustedInstallerUrl(
		      "https://github.com/Paragon-Tweaks/moonlight-obs/releases/download/v0.3.0/%2e%2e/evil.exe"),
	      "Encoded traversal accepted");
	CHECK(!UpdateChecker::isTrustedDownloadUrl(
		      "https://release-assets.githubusercontent.com/a%2fb/file.exe"),
	      "Encoded slash in download path accepted");
	CHECK(UpdateChecker::isTrustedDownloadUrl(
		      "https://release-assets.githubusercontent.com/github-production-release-asset/1486402642/7e440bb1"
		      "?sp=r&rscd=attachment%3B+filename%3DMoonlightOBS-Setup-0.2.1.exe&rsct=application%2Foctet-stream"
		      "&response-content-type=application%2Foctet-stream"),
	      "Valid GitHub Azure SAS redirect URL with %2F in query string was rejected");
	CHECK(!UpdateChecker::isTrustedInstallerUrl(
		      "https://github.com/Paragon-Tweaks/moonlight-obs/releases/download/v0.3.0/Setup.zip"),
	      "Non-.exe installer accepted");

	// Release page links (L7)
	CHECK(UpdateChecker::isTrustedReleasePageUrl(
		      "https://github.com/Paragon-Tweaks/moonlight-obs/releases/tag/v0.3.0"),
	      "Valid release page rejected");
	CHECK(!UpdateChecker::isTrustedReleasePageUrl("https://github.com/Paragon-Tweaks/moonlight-obs-evil/x"),
	      "Prefix-confusion repo accepted");
	CHECK(!UpdateChecker::isTrustedReleasePageUrl("file:///C:/Windows/System32/calc.exe"), "file:// page accepted");

	// Filename sanitization (path traversal)
	CHECK(UpdateChecker::sanitizeInstallerFileName("..\\..\\Windows\\evil.exe") ==
		      UpdateChecker::kSafeInstallerFileName,
	      "Backslash traversal filename accepted");
	CHECK(UpdateChecker::sanitizeInstallerFileName("../evil.exe") == UpdateChecker::kSafeInstallerFileName,
	      "Slash traversal filename accepted");
	CHECK(UpdateChecker::sanitizeInstallerFileName("C:evil.exe") == UpdateChecker::kSafeInstallerFileName,
	      "Drive-relative filename accepted");
	CHECK(UpdateChecker::sanitizeInstallerFileName("Setup.dll") == UpdateChecker::kSafeInstallerFileName,
	      "Non-.exe filename accepted");
	CHECK(UpdateChecker::sanitizeInstallerFileName("MoonlightOBS-Setup-0.3.0.exe") == "MoonlightOBS-Setup-0.3.0.exe",
	      "Valid filename altered");

	// Hostile release JSON: untrusted installer + html_url must be dropped
	ReleaseInfo info;
	CHECK(UpdateChecker::parseGitHubReleaseJson(R"({
		"tag_name": "v9.0.0",
		"html_url": "file://\\\\evil\\share",
		"assets": [
			{"name": "..\\..\\evil.exe", "size": 1, "browser_download_url": "http://evil.example.com/evil.exe"}
		]
	})",
						    info),
	      "parseGitHubReleaseJson failed on hostile JSON");
	CHECK(info.installerUrl.empty(), "Untrusted installer URL was accepted");
	CHECK(info.htmlUrl == "https://github.com/Paragon-Tweaks/moonlight-obs/releases",
	      "Untrusted html_url not replaced: " + info.htmlUrl);

	ReleaseInfo traversal;
	CHECK(UpdateChecker::parseGitHubReleaseJson(R"({
		"tag_name": "v9.0.0",
		"html_url": "https://github.com/Paragon-Tweaks/moonlight-obs/releases/tag/v9.0.0",
		"assets": [
			{"name": "..\\..\\Start Menu\\evil.exe", "size": 1,
			 "browser_download_url": "https://github.com/Paragon-Tweaks/moonlight-obs/releases/download/v9.0.0/MoonlightOBS-Setup-9.0.0.exe"}
		]
	})",
						    traversal),
	      "parseGitHubReleaseJson failed on traversal JSON");
	CHECK(traversal.installerFileName == UpdateChecker::kSafeInstallerFileName,
	      "Traversal asset name not sanitized: " + traversal.installerFileName);

	// downloadFile refuses untrusted URLs before any network I/O
	std::string dlErr;
	CHECK(!UpdateChecker::downloadFile("http://github.com/x.exe", "unused.exe", "test", nullptr, nullptr, dlErr),
	      "downloadFile accepted http://");

#ifdef _WIN32
	// Authenticode gate: an unsigned file must be rejected
	auto unsignedPath = std::filesystem::temp_directory_path() / "moonlight-obs-test-unsigned.exe";
	{
		std::ofstream f(unsignedPath, std::ios::binary | std::ios::trunc);
		f << "MZ not a real signed installer";
	}
	std::string sigErr;
	CHECK(!UpdateChecker::verifyInstallerSignature(unsignedPath.string(), sigErr), "Unsigned installer accepted");
	std::error_code ec;
	std::filesystem::remove(unsignedPath, ec);
#endif

	std::cout << "[PASS] testUpdaterUrlValidation (https-only + trusted hosts + traversal + Authenticode gate)"
		  << std::endl;
	return true;
}

bool testFractionalFpsConfig()
{
	ServerInfo info;
	info.serverCodecModeSupport = SCM_H264 | SCM_HEVC | SCM_HEVC_MAIN10;

	StreamSettings st5994;
	st5994.fps = 60;
	st5994.fpsX100 = 5994;
	auto cfg5994 = MoonlightSession::buildStreamConfig(st5994, info);
	CHECK(cfg5994.fps == 60 && cfg5994.clientRefreshRateX100 == 5994,
	      "Expected clientRefreshRateX100 == 5994 for 59.94 fps");

	StreamSettings st11988;
	st11988.fps = 120;
	st11988.fpsX100 = 11988;
	auto cfg11988 = MoonlightSession::buildStreamConfig(st11988, info);
	CHECK(cfg11988.fps == 120 && cfg11988.clientRefreshRateX100 == 11988,
	      "Expected clientRefreshRateX100 == 11988 for 119.88 fps");

	StreamSettings stInteger;
	stInteger.fps = 60;
	stInteger.fpsX100 = 0;
	auto cfgInteger = MoonlightSession::buildStreamConfig(stInteger, info);
	CHECK(cfgInteger.clientRefreshRateX100 == 6000,
	      "Expected fallback clientRefreshRateX100 == 6000 when fpsX100 == 0");

	StreamSettings st6000 = st5994;
	st6000.fpsX100 = 6000;
	CHECK(!st5994.streamConfigEquals(st6000), "streamConfigEquals must detect fpsX100 changes");

	std::cout << "[PASS] testFractionalFpsConfig (5994 / 11988 / 6000 clientRefreshRateX100)" << std::endl;
	return true;
}

bool testGpuDecodeCaps()
{
#ifdef _WIN32
	auto caps = D3D11ZeroCopy::probeGpuDecodeCaps();
	if (caps.probed) {
		std::cout << "  Probed Streaming PC GPU: " << caps.gpuName << " (H264=" << caps.hasH264Hw
			  << " HEVC=" << caps.hasHevcHw << " HEVC10=" << caps.hasHevc10Hw
			  << " AV1=" << caps.hasAv1Hw << ")" << std::endl;
	} else {
		std::cout << "  [SKIP] testGpuDecodeCaps (no hardware D3D11 video adapter)" << std::endl;
	}
#endif
	std::cout << "[PASS] testGpuDecodeCaps" << std::endl;
	return true;
}

bool testConnectRefusedFastFail()
{
	NvHttp::ensureSocketsInitialized();
	test_socket_t s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	CHECK(s != kTestInvalidSocket, "socket() failed");
	sockaddr_in sin = {};
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sin.sin_port = 0;
	CHECK(bind(s, reinterpret_cast<sockaddr *>(&sin), sizeof(sin)) == 0, "bind() failed");
	test_socklen_t slen = sizeof(sin);
	CHECK(getsockname(s, reinterpret_cast<sockaddr *>(&sin), &slen) == 0, "getsockname() failed");
	uint16_t closedPort = ntohs(sin.sin_port);
	testCloseSocket(s);

	auto t0 = std::chrono::steady_clock::now();
	NvHttp http("127.0.0.1", closedPort, 0, "", true);
	ServerInfo info;
	NvHttpResult res = http.getServerInfo(info, false);
	auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();

	CHECK(!res.ok(), "Expected closed port connect to fail");
	CHECK(res.code == NvHttpErrorCode::ConnectFailed,
	      "Expected ConnectFailed (not Timeout) on refused port, got code=" +
		      std::to_string(static_cast<int>(res.code)) + " (" + res.errorMessage + ")");
	CHECK(elapsedMs < 2500, "Refused non-blocking connect stalled for " + std::to_string(elapsedMs) +
					"ms (exceptfds/SO_ERROR missing?)");
	std::cout << "[PASS] testConnectRefusedFastFail (refused in " << elapsedMs << " ms: " << res.errorMessage
		  << ")" << std::endl;
	return true;
}

bool testLocaleParityAndCleanStrings()
{
	// 1. Verify all 14 Sender languages via rawTr() (no English fallback!) + placeholder parity + zero em/en dashes
	static const char *kSenderCodes[] = {
		"en-US", "de-DE", "es-ES", "fr-FR", "it-IT", "pt-BR", "pl-PL",
		"ru-RU", "uk-UA", "tr-TR", "ja-JP", "ko-KR", "zh-CN", "zh-TW",
	};
	const std::string kEmDash = "\xE2\x80\x94";
	const std::string kEnDash = "\xE2\x80\x93";
	auto checkPlaceholders = [](const std::string &en, const std::string &loc, const char *token) -> bool {
		bool enHas = (en.find(token) != std::string::npos);
		bool locHas = (loc.find(token) != std::string::npos);
		return enHas == locHas;
	};

	const size_t senderStrCount = static_cast<size_t>(moonlight_sender::StrId::Count);
	for (size_t li = 0; li < static_cast<size_t>(moonlight_sender::SenderLang::Count); ++li) {
		auto lang = static_cast<moonlight_sender::SenderLang>(li);
		const char *code = kSenderCodes[li];
		moonlight_sender::initSenderLanguage(code);
		CHECK(std::string(moonlight_sender::currentSenderLanguageCode()) == code,
		      std::string("Sender language code mismatch for ") + code);
		for (size_t i = 0; i < senderStrCount; ++i) {
			auto id = static_cast<moonlight_sender::StrId>(i);
			const char *raw = moonlight_sender::rawTr(lang, id);
			CHECK(raw != nullptr && raw[0] != '\0',
			      std::string("Missing raw Sender string idx=") + std::to_string(i) + " in " + code);
			std::string val(raw);
			std::string enVal(moonlight_sender::rawTr(moonlight_sender::SenderLang::En, id));
			CHECK(val.find(kEmDash) == std::string::npos && val.find(kEnDash) == std::string::npos,
			      std::string("Em/en dash found in Sender locale ") + code);
			CHECK(checkPlaceholders(enVal, val, "%1") && checkPlaceholders(enVal, val, "%2"),
			      std::string("Placeholder mismatch in Sender locale ") + code + " idx=" + std::to_string(i));
		}
		// Verify Intel QuickSync presets produce 5 distinct localized labels with no duplicates
		std::set<std::string> qsvLabels;
		for (const char *pid : {"slow", "medium", "fast", "faster", "veryfast"}) {
			std::string lbl, det;
			moonlight_sender::localizePresetOption(pid, false, true, lbl, det);
			CHECK(!lbl.empty() && !det.empty(),
			      std::string("Empty QuickSync preset localization for ") + pid + " in " + code);
			qsvLabels.insert(lbl);
		}
		CHECK(qsvLabels.size() == 5,
		      std::string("Duplicate QuickSync preset labels in Sender locale ") + code);
	}
	// Verify vue_ptu alias "ua" maps to Ukrainian and "zh-Hans"/"zh-Hant" map to zh-CN/zh-TW
	moonlight_sender::initSenderLanguage("ua");
	CHECK(std::string(moonlight_sender::currentSenderLanguageCode()) == "uk-UA", "ua alias failed");
	moonlight_sender::initSenderLanguage("zh-Hans");
	CHECK(std::string(moonlight_sender::currentSenderLanguageCode()) == "zh-CN", "zh-Hans alias failed");
	moonlight_sender::initSenderLanguage("zh-Hant");
	CHECK(std::string(moonlight_sender::currentSenderLanguageCode()) == "zh-TW", "zh-Hant alias failed");
	moonlight_sender::initSenderLanguage("en");

#ifdef MOONLIGHT_OBS_SOURCE_DIR
	// 2. Verify all 14 OBS plugin data/locale/*.ini files exist, match 100% of en-US keys + placeholders, and zero em/en dashes
	std::filesystem::path localeDir = std::filesystem::path(MOONLIGHT_OBS_SOURCE_DIR) / "data" / "locale";
	auto parseIniMap = [&](const std::filesystem::path &p, std::map<std::string, std::string> &outMap,
			       std::string &outErr) -> bool {
		std::ifstream in(p, std::ios::binary);
		if (!in.is_open()) {
			outErr = "Failed to open " + p.string();
			return false;
		}
		std::string line;
		while (std::getline(in, line)) {
			if (!line.empty() && line.back() == '\r') {
				line.pop_back();
			}
			if (line.find(kEmDash) != std::string::npos || line.find(kEnDash) != std::string::npos) {
				outErr = "Em/en dash found in " + p.filename().string() + ": " + line;
				return false;
			}
			if (line.empty() || line.front() == '#') {
				continue;
			}
			size_t eq = line.find('=');
			if (eq == std::string::npos || eq == 0) {
				outErr = "Malformed INI line in " + p.filename().string() + ": " + line;
				return false;
			}
			outMap[line.substr(0, eq)] = line.substr(eq + 1);
		}
		return true;
	};

	std::map<std::string, std::string> enMap;
	std::string err;
	CHECK(parseIniMap(localeDir / "en-US.ini", enMap, err), err);
	CHECK(enMap.size() >= 120, "Expected at least 120 keys in en-US.ini, got " + std::to_string(enMap.size()));

	for (const char *code : kSenderCodes) {
		std::map<std::string, std::string> locMap;
		std::filesystem::path f = localeDir / (std::string(code) + ".ini");
		CHECK(parseIniMap(f, locMap, err), err);
		CHECK(locMap.size() == enMap.size(),
		      std::string("Locale key count mismatch in ") + f.filename().string() + " (expected " +
			      std::to_string(enMap.size()) + ", got " + std::to_string(locMap.size()) + ")");
		for (const auto &kv : enMap) {
			auto it = locMap.find(kv.first);
			CHECK(it != locMap.end() && !it->second.empty(),
			      std::string("Missing/empty key '") + kv.first + "' in " + f.filename().string());
			for (const char *tok : {"%1", "%2", "%s", "{0}", "{1}"}) {
				CHECK(checkPlaceholders(kv.second, it->second, tok),
				      std::string("Placeholder '") + tok + "' mismatch for key '" + kv.first + "' in " +
					      f.filename().string());
			}
		}
	}
	std::cout << "[PASS] testLocaleParityAndCleanStrings (14 OBS locales x " << enMap.size()
		  << " keys + 14 Sender locales x " << senderStrCount << " raw keys + placeholder parity)" << std::endl;
#endif
	return true;
}

#if defined(_WIN32) || defined(__linux__)
bool testSenderConfigRevisionAndNvencDefaults()
{
	using namespace moonlight_sender;
	GpuInfo nvGpu;
	nvGpu.vendor = GpuVendor::Nvidia;
	nvGpu.tier = GpuTier::ModernHighEnd;
	nvGpu.name = "NVIDIA GeForce RTX 5080";
	nvGpu.fingerprint = "10DE:2C02:NVIDIA GeForce RTX 5080";

	auto cfg = SunshineApi::recommendedConfigForGpu(nvGpu, "auto");
	CHECK(cfg["encoder"] == "nvenc", "Expected nvenc encoder for NVIDIA GPU");
	CHECK(cfg["nvenc_preset"] == "7", "Expected auto NVENC preset P7");
	CHECK(cfg["nvenc_spatial_aq"] == "disabled", "Expected Spatial AQ disabled");
	CHECK(cfg["nvenc_twopass"] == "quarter_res", "Expected quarter_res two-pass for P7");
#ifdef _WIN32
	CHECK(SunshineApi::kCurrentConfigRevision == 2, "Windows config revision should be 2 (HAGS disable)");
	CHECK(cfg["nvenc_realtime_hags"] == "disabled",
	      "Expected nvenc_realtime_hags explicitly disabled so Sunshine never preempts game GPU queue");
#else
	CHECK(SunshineApi::kCurrentConfigRevision == 1,
	      "Linux config revision should remain 1 (no Windows HAGS key -> no unnecessary restart)");
	CHECK(cfg.find("nvenc_realtime_hags") == cfg.end(), "Linux config must not emit Windows-only HAGS key");
#endif

	// Verify tuning-profile revision triggers one-time automatic re-tune after Sender upgrade
	SenderSettings st;
	CHECK(st.checkUpdatesOnStartup, "checkUpdatesOnStartup should default to true");
	CHECK(st.lastOptimizedConfigRevision == 0, "lastOptimizedConfigRevision should default to 0");
	CHECK(SunshineApi::needsOptimization(st, nvGpu), "Fresh settings must require optimization");

	st.lastOptimizedGpuFingerprint = nvGpu.fingerprint;
	st.lastOptimizedConfigRevision = 0; // Pre-revision upgrade
	CHECK(SunshineApi::needsOptimization(st, nvGpu),
	      "Same GPU with older config revision must trigger automatic re-tune");

	// M2: toggling ONLY "Check for updates on startup" must NOT trigger Sunshine re-optimization / restart
	CHECK(!SunshineApi::shouldReoptimizeAfterAdvancedSave("auto", "auto", true, false, st, nvGpu),
	      "Toggling startup updates alone must not restart Sunshine even when revision is stale");
	CHECK(SunshineApi::shouldReoptimizeAfterAdvancedSave("auto", "p5", true, false, st, nvGpu),
	      "Changing encoder preset must trigger Sunshine re-optimization");
	CHECK(SunshineApi::shouldReoptimizeAfterAdvancedSave("auto", "auto", true, true, st, nvGpu),
	      "Clicking Apply unchanged while unoptimized should optimize");

	st.lastOptimizedConfigRevision = SunshineApi::kCurrentConfigRevision;
	CHECK(!SunshineApi::needsOptimization(st, nvGpu),
	      "Same GPU at current config revision must not re-tune redundantly");
	CHECK(!SunshineApi::shouldReoptimizeAfterAdvancedSave("auto", "auto", true, true, st, nvGpu),
	      "Already optimized with no changes must not restart Sunshine");

	GpuInfo amdGpu;
	amdGpu.vendor = GpuVendor::Amd;
	amdGpu.name = "AMD Radeon RX 7900 XTX";
	amdGpu.fingerprint = "1002:744C:AMD Radeon RX 7900 XTX";
	CHECK(SunshineApi::needsOptimization(st, amdGpu), "Swapped GPU must trigger automatic re-tune");

	// Cross-platform settings JSON round-trip + L10 ProgramData machine-defaults scope stripping
	st.autoOptimize = false;
	st.encoderPreset = "p5";
	st.checkUpdatesOnStartup = false;
	st.dismissedUpdateVersion = "0.3.9";
	std::string userJson = SunshineApi::serializeSettingsJson(st, false);
	SenderSettings parsedUser;
	CHECK(SunshineApi::parseSettingsJson(userJson, parsedUser), "parseSettingsJson(user) failed");
	CHECK(!parsedUser.autoOptimize && parsedUser.encoderPreset == "p5" &&
		      parsedUser.lastOptimizedGpuFingerprint == nvGpu.fingerprint &&
		      parsedUser.lastOptimizedConfigRevision == SunshineApi::kCurrentConfigRevision &&
		      !parsedUser.checkUpdatesOnStartup && parsedUser.dismissedUpdateVersion == "0.3.9",
	      "User settings JSON round-trip mismatch");

	std::string machineJson = SunshineApi::serializeSettingsJson(st, true);
	SenderSettings parsedMachine;
	CHECK(SunshineApi::parseSettingsJson(machineJson, parsedMachine), "parseSettingsJson(machine) failed");
	CHECK(parsedMachine.checkUpdatesOnStartup && parsedMachine.dismissedUpdateVersion.empty(),
	      "ProgramData machine-defaults scope must not leak per-user update opt-out or skipped version");

	// H1: cancel-during-verify state machine must NEVER launch installer if cancelled
	CHECK(UpdateChecker::shouldLaunchVerifiedInstaller(true, false), "Verified + not cancelled should launch");
	CHECK(!UpdateChecker::shouldLaunchVerifiedInstaller(true, true),
	      "Verified + cancelled during verification must NEVER launch");
	CHECK(!UpdateChecker::shouldLaunchVerifiedInstaller(false, false), "Failed verification must NEVER launch");

#ifdef _WIN32
	// M4: verify exclusive temp file creation (dwShareMode=0) -> write -> read-only reopen with inode identity
	// check -> blocks concurrent writes/deletes while allowing read-only opens + resolveLockedLaunchPath +
	// WinVerifyTrust(hFile), then cleans up temp subdirectory.
	std::string tmpPath;
	void *tmpHandle = nullptr;
	std::string tmpErr;
	CHECK(UpdateChecker::createLockedTempInstallerFile(tmpPath, &tmpHandle, tmpErr),
	      "createLockedTempInstallerFile failed: " + tmpErr);
	CHECK(!tmpPath.empty() && tmpHandle != nullptr, "Expected non-empty path and valid handle");
	const char sample[] = "MZ_UNSIGNED_TEST_PAYLOAD";
	DWORD written = 0;
	CHECK(WriteFile(static_cast<HANDLE>(tmpHandle), sample, sizeof(sample) - 1, &written, nullptr) &&
		      written == sizeof(sample) - 1,
	      "WriteFile to locked temp installer failed");

	std::wstring wTmpPath;
	int wlen = MultiByteToWideChar(CP_UTF8, 0, tmpPath.c_str(), -1, nullptr, 0);
	wTmpPath.resize(static_cast<size_t>(wlen - 1));
	MultiByteToWideChar(CP_UTF8, 0, tmpPath.c_str(), -1, wTmpPath.data(), wlen);

	// Concurrent write open MUST fail with sharing violation during download
	HANDLE hRaceWrite = CreateFileW(wTmpPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
					OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	CHECK(hRaceWrite == INVALID_HANDLE_VALUE, "Concurrent write open succeeded during locked download!");

	// Transition to read-only lock with NTFS file-identity check
	CHECK(UpdateChecker::transitionToReadOnlyLock(tmpHandle, tmpErr),
	      "transitionToReadOnlyLock failed: " + tmpErr);
	std::string canonicalLaunch = UpdateChecker::resolveLockedLaunchPath(tmpHandle);
	CHECK(!canonicalLaunch.empty() && canonicalLaunch.rfind("\\\\?\\", 0) != 0,
	      "resolveLockedLaunchPath must return a clean local drive path, got: " + canonicalLaunch);
	// Concurrent write open MUST STILL fail while read-only lock is held
	HANDLE hRaceWrite2 = CreateFileW(wTmpPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
					 OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	CHECK(hRaceWrite2 == INVALID_HANDLE_VALUE, "Concurrent write open succeeded under read-only lock!");
	// Concurrent read open MUST succeed (required for ShellExecuteW / CreateProcess SEC_IMAGE)
	HANDLE hReadOk = CreateFileW(wTmpPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
				     FILE_ATTRIBUTE_NORMAL, nullptr);
	CHECK(hReadOk != INVALID_HANDLE_VALUE, "Read-only open failed under read-only lock");
	CloseHandle(hReadOk);

	// Signature verification on unsigned payload via hFile MUST reject
	std::string sigErr;
	CHECK(!UpdateChecker::verifyInstallerSignatureHandle(tmpPath, tmpHandle, sigErr),
	      "Unsigned temp installer unexpectedly passed verifyInstallerSignatureHandle");

	std::filesystem::path subDir = std::filesystem::path(wTmpPath).parent_path();
	UpdateChecker::cleanupTempInstaller(tmpPath, tmpHandle);
	CHECK(tmpHandle == nullptr, "cleanupTempInstaller must null handle");
	std::error_code ec;
	CHECK(!std::filesystem::exists(wTmpPath, ec) && !std::filesystem::exists(subDir, ec),
	      "cleanupTempInstaller must remove both file and random temp subdirectory");
#endif

	std::cout << "[PASS] testSenderConfigRevisionAndNvencDefaults (rev=" << SunshineApi::kCurrentConfigRevision
		  << ", M2/M3/M4/H1/L10 verified)" << std::endl;
	return true;
}
#endif

#if defined(__linux__)
bool testLinuxSecurityAndConfigInvariants()
{
	namespace fs = std::filesystem;
	fs::path tmpRoot = fs::temp_directory_path() / ("moonlight-obs-sec-test-" + std::to_string(getpid()));
	std::error_code ec;
	fs::remove_all(tmpRoot, ec);
	fs::create_directories(tmpRoot, ec);

	// 1. Verify PluginConfig writes 0700 dir and 0600 file on POSIX (M2)
	fs::path cfgDir = tmpRoot / "obs-plugin-cfg";
	fs::path cfgFile = cfgDir / "config.json";
	CHECK(PluginConfig::instance().loadFromFile(cfgFile.string()), "loadFromFile failed");
	CHECK(PluginConfig::instance().save(), "PluginConfig::save failed");
	struct stat dirSt = {};
	struct stat fileSt = {};
	CHECK(stat(cfgDir.c_str(), &dirSt) == 0 && (dirSt.st_mode & 0777) == 0700,
	      "PluginConfig dir must be mode 0700");
	CHECK(stat(cfgFile.c_str(), &fileSt) == 0 && (fileSt.st_mode & 0777) == 0600,
	      "PluginConfig config.json (containing clientKeyPem) must be mode 0600");

	// 2. Verify Linux Sender credential/settings permissions & sunshine.conf key preservation
	const char *origHome = std::getenv("HOME");
	const char *origXdg = std::getenv("XDG_CONFIG_HOME");
	std::string savedHome = origHome ? origHome : "";
	std::string savedXdg = origXdg ? origXdg : "";
	fs::path fakeHome = tmpRoot / "home";
	fs::path fakeXdg = fakeHome / ".config";
	fs::create_directories(fakeXdg / "sunshine", ec);
	setenv("HOME", fakeHome.c_str(), 1);
	setenv("XDG_CONFIG_HOME", fakeXdg.c_str(), 1);
	setenv("MOONLIGHT_OBS_TEST_NO_SERVICE_RESTART", "1", 1);

	auto restoreEnv = [&]() {
		unsetenv("MOONLIGHT_OBS_TEST_NO_SERVICE_RESTART");
		if (origHome)
			setenv("HOME", savedHome.c_str(), 1);
		else
			unsetenv("HOME");
		if (origXdg)
			setenv("XDG_CONFIG_HOME", savedXdg.c_str(), 1);
		else
			unsetenv("XDG_CONFIG_HOME");
		fs::remove_all(tmpRoot, ec);
	};

	moonlight_sender::SunshineCredentials creds{"moonlight", "SecretTestPass123!"};
	std::string err;
	if (!moonlight_sender::SunshineApi::saveCredentials(creds, false, err)) {
		restoreEnv();
		CHECK(false, "saveCredentials failed: " + err);
	}
	fs::path credsFile = fakeXdg / "moonlight-obs" / "sender-creds.json";
	struct stat cDirSt = {}, cFileSt = {};
	bool permsOk = (stat((fakeXdg / "moonlight-obs").c_str(), &cDirSt) == 0 && (cDirSt.st_mode & 0777) == 0700 &&
			stat(credsFile.c_str(), &cFileSt) == 0 && (cFileSt.st_mode & 0777) == 0600);
	if (!permsOk) {
		restoreEnv();
		CHECK(false, "Sender creds dir/file must be 0700/0600");
	}

	// Pre-populate sunshine.conf with custom user keys and confirm applyOptimalSettings preserves them (H2)
	fs::path sunConf = fakeXdg / "sunshine" / "sunshine.conf";
	{
		std::ofstream out(sunConf);
		out << "sunshine_name = MyCustomGamingRig\nmin_log_level = 1\nchannels = 2\n";
	}
	moonlight_sender::GpuInfo fakeGpu;
	fakeGpu.vendor = moonlight_sender::GpuVendor::Unknown;
	fakeGpu.name = "Test GPU";
	fakeGpu.fingerprint = "0000:0000:TestGPU";
	std::string summary;
	bool optOk = moonlight_sender::SunshineApi::applyOptimalSettings(creds, fakeGpu, "auto", false, summary, err);
	std::ifstream confIn(sunConf);
	std::string confText((std::istreambuf_iterator<char>(confIn)), std::istreambuf_iterator<char>());
	if (!optOk || confText.find("sunshine_name = MyCustomGamingRig") == std::string::npos ||
	    confText.find("min_log_level = 1") == std::string::npos ||
	    confText.find("channels = 2") == std::string::npos ||
	    confText.find("origin_web_ui_allowed = pc") == std::string::npos ||
	    confText.find("origin_pin_allowed") != std::string::npos) {
		restoreEnv();
		CHECK(false, "sunshine.conf did not preserve user keys or set origin_web_ui_allowed=pc:\n" + confText);
	}

	// 2b. Verify settings persistence for update preferences & config revision
	moonlight_sender::SenderSettings savedSt = moonlight_sender::SunshineApi::loadSettings();
	bool revStamped = (savedSt.lastOptimizedConfigRevision == moonlight_sender::SunshineApi::kCurrentConfigRevision);
	savedSt.checkUpdatesOnStartup = false;
	savedSt.dismissedUpdateVersion = "0.9.9";
	moonlight_sender::SunshineApi::saveSettings(savedSt);
	moonlight_sender::SenderSettings reloadedSt = moonlight_sender::SunshineApi::loadSettings();
	if (!revStamped || reloadedSt.checkUpdatesOnStartup || reloadedSt.dismissedUpdateVersion != "0.9.9" ||
	    reloadedSt.lastOptimizedConfigRevision != moonlight_sender::SunshineApi::kCurrentConfigRevision) {
		restoreEnv();
		CHECK(false, "SenderSettings persistence failed for configRevision/checkUpdatesOnStartup/dismissedVersion");
	}

	// 3. Verify loopback listener check rejects a non-Sunshine TCP listener bound by this test process (H1)
	test_socket_t rogue = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	sockaddr_in sin = {};
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sin.sin_port = 0;
	test_socklen_t slen = sizeof(sin);
	bool rogueBound = (rogue != kTestInvalidSocket &&
			   bind(rogue, reinterpret_cast<sockaddr *>(&sin), sizeof(sin)) == 0 &&
			   listen(rogue, 2) == 0 &&
			   getsockname(rogue, reinterpret_cast<sockaddr *>(&sin), &slen) == 0);
	uint16_t roguePort = ntohs(sin.sin_port);
	auto pollRes = moonlight_sender::SunshineApi::pollStatus(creds, roguePort);
	testCloseSocket(rogue);
	if (!rogueBound || pollRes.reachable || pollRes.errorMessage.find("Another program") == std::string::npos) {
		restoreEnv();
		CHECK(false, "Expected pollStatus to reject rogue non-Sunshine listener, got err=" +
				     pollRes.errorMessage);
	}

	// 4. Verify autostart .desktop entry creation and cleanup
	bool autoOk = moonlight_sender::SunshineApi::setAutoTuneStartupEntry(true);
	fs::path desktopPath = fakeXdg / "autostart" / "moonlight-obs-autotune.desktop";
	bool autoExists = fs::exists(desktopPath, ec);
	moonlight_sender::SunshineApi::setAutoTuneStartupEntry(false);
	restoreEnv();
	CHECK(autoOk && autoExists, "setAutoTuneStartupEntry(true) failed");

	std::cout << "[PASS] testLinuxSecurityAndConfigInvariants (0600/0700 perms + conf merge + rogue listener block)"
		  << std::endl;
	return true;
}
#elif defined(__APPLE__)
bool testMacosSecurityAndConfigInvariants()
{
	namespace fs = std::filesystem;
	fs::path tmpRoot = fs::temp_directory_path() / ("moonlight-obs-macos-sec-test-" + std::to_string(getpid()));
	std::error_code ec;
	fs::remove_all(tmpRoot, ec);
	fs::create_directories(tmpRoot, ec);

	fs::path cfgDir = tmpRoot / "obs-plugin-cfg";
	fs::path cfgFile = cfgDir / "config.json";
	CHECK(PluginConfig::instance().loadFromFile(cfgFile.string()), "loadFromFile failed");
	CHECK(PluginConfig::instance().save(), "PluginConfig::save failed");

	struct stat dirSt = {};
	struct stat fileSt = {};
	bool permsOk = (stat(cfgDir.c_str(), &dirSt) == 0 && (dirSt.st_mode & 0777) == 0700 &&
			stat(cfgFile.c_str(), &fileSt) == 0 && (fileSt.st_mode & 0777) == 0600);
	fs::remove_all(tmpRoot, ec);
	CHECK(permsOk, "PluginConfig dir/file must be mode 0700/0600 on macOS");

	std::cout << "[PASS] testMacosSecurityAndConfigInvariants (0700/0600 config.json perms)" << std::endl;
	return true;
}
#endif

bool testMultiNicStreamIpAndSelection()
{
	namespace fs = std::filesystem;
	fs::path tmpPath = fs::temp_directory_path() / "moonlight-obs-multinic-test-config.json";
	std::error_code ec;
	fs::remove(tmpPath, ec);

	// 1. OBS PluginConfig Stream IP pinning, strict lock, persistence, and live change listener
	CHECK(PluginConfig::instance().loadFromFile(tmpPath.string()), "loadFromFile failed for multi-NIC test");

	PairedHost host;
	host.uuid = "dual-nic-host-uuid";
	host.name = "DualNicRig";
	host.address = "192.168.1.50";
	host.httpPort = 47989;
	host.httpsPort = 47984;
	host.serverCertPem = "-----BEGIN CERTIFICATE-----\nTEST\n-----END CERTIFICATE-----\n";
	PluginConfig::instance().upsertHost(host);

	std::vector<std::string> notifiedUuids;
	uint64_t listenerId = PluginConfig::instance().addHostChangedListener(
		[&](const std::string &uuid) { notifiedUuids.push_back(uuid); });

	CHECK(!PluginConfig::instance().setHostStreamAddress("nonexistent-uuid", "10.10.10.2", 47989, true),
	      "setHostStreamAddress must fail for unknown UUID");
	CHECK(notifiedUuids.empty(), "Failed setHostStreamAddress must not fire listener");

	CHECK(PluginConfig::instance().setHostStreamAddress(host.uuid, "10.10.10.2", 47989, true),
	      "setHostStreamAddress strict pin failed");
	CHECK(notifiedUuids.size() == 1 && notifiedUuids.back() == host.uuid,
	      "Host changed listener did not fire for strict pin");

	auto reloaded = PluginConfig::instance().findHostByUuid(host.uuid);
	CHECK(reloaded.has_value() && reloaded->manualAddress == "10.10.10.2" && reloaded->address == "192.168.1.50" &&
		      reloaded->lockManualAddress && reloaded->httpPort == 47989,
	      "Strict Stream IP fields mismatch in memory");

	// Reload from disk to verify persistence of manualAddress + lockManualAddress
	CHECK(PluginConfig::instance().loadFromFile(tmpPath.string()), "Reload from disk failed");
	reloaded = PluginConfig::instance().findHostByUuid(host.uuid);
	CHECK(reloaded.has_value() && reloaded->manualAddress == "10.10.10.2" && reloaded->lockManualAddress &&
		      reloaded->httpPort == 47989,
	      "Strict Stream IP fields did not persist across reload");

	// Non-strict pin with custom port (e.g., direct link-local 169.254.x.x)
	CHECK(PluginConfig::instance().setHostStreamAddress(host.uuid, "169.254.10.2", 48000, false),
	      "setHostStreamAddress non-strict custom port failed");
	reloaded = PluginConfig::instance().findHostByUuid(host.uuid);
	CHECK(reloaded.has_value() && reloaded->manualAddress == "169.254.10.2" && !reloaded->lockManualAddress &&
		      reloaded->httpPort == 48000,
	      "Non-strict custom port fields mismatch");

	// Resetting to Auto (empty manualAddress) must also clear lockManualAddress
	CHECK(PluginConfig::instance().setHostStreamAddress(host.uuid, "", 47989, true),
	      "setHostStreamAddress Auto reset failed");
	reloaded = PluginConfig::instance().findHostByUuid(host.uuid);
	CHECK(reloaded.has_value() && reloaded->manualAddress.empty() && !reloaded->lockManualAddress &&
		      reloaded->httpPort == 47989,
	      "Auto reset must clear both manualAddress and lockManualAddress");

	size_t countBeforeRemove = notifiedUuids.size();
	PluginConfig::instance().removeHostChangedListener(listenerId);
	CHECK(PluginConfig::instance().setHostStreamAddress(host.uuid, "10.10.10.3", 47989, true),
	      "setHostStreamAddress after removeHostChangedListener failed");
	CHECK(notifiedUuids.size() == countBeforeRemove, "Removed listener was still invoked");

	fs::remove(tmpPath, ec);

#if defined(_WIN32) || defined(__linux__)
	// 2. Gaming PC Sender multi-NIC interface selection & preferredLanIp persistence
	using namespace moonlight_sender;
	std::vector<NetworkInterfaceInfo> synthetic = {
		{"192.168.1.50", "Ethernet", "Primary NIC", false, true, false, false, 100},
		{"192.168.1.99", "Wi-Fi", "Wireless NIC", true, true, false, false, 85},
		{"10.10.10.1", "Ethernet 2", "Dedicated Stream NIC", false, false, false, false, 80},
		{"169.254.12.34", "Direct Link", "Direct Cable NIC", false, false, true, false, 45},
	};

	bool isWifi = true;
	std::string adapter;
	CHECK(SunshineApi::selectLanIpFromInterfaces(synthetic, "", &isWifi, &adapter) == "192.168.1.50" && !isWifi &&
		      adapter == "Ethernet",
	      "Auto NIC selection must pick highest-ranked Ethernet NIC");
	CHECK(SunshineApi::selectLanIpFromInterfaces(synthetic, "10.10.10.1", &isWifi, &adapter) == "10.10.10.1" &&
		      !isWifi && adapter == "Ethernet 2",
	      "Pinned secondary NIC selection failed");
	CHECK(SunshineApi::selectLanIpFromInterfaces(synthetic, "192.168.1.99", &isWifi, &adapter) == "192.168.1.99" &&
		      isWifi && adapter == "Wi-Fi",
	      "Pinned Wi-Fi NIC selection failed");
	CHECK(SunshineApi::selectLanIpFromInterfaces(synthetic, "169.254.12.34", &isWifi, &adapter) == "169.254.12.34" &&
		      !isWifi && adapter == "Direct Link",
	      "Pinned link-local direct-cable NIC selection failed");
	CHECK(SunshineApi::selectLanIpFromInterfaces(synthetic, "10.99.99.99", &isWifi, &adapter) == "192.168.1.50" &&
		      !isWifi && adapter == "Ethernet",
	      "Missing pinned NIC must fall back cleanly to primary NIC");
	CHECK(SunshineApi::selectLanIpFromInterfaces({}, "10.10.10.1", &isWifi, &adapter).empty(),
	      "Empty interface list must return empty string");

	// Live host enumeration invariant: no loopback/0.0.0.0, sorted descending by score
	auto liveNics = SunshineApi::listLanInterfaces();
	for (size_t i = 0; i < liveNics.size(); ++i) {
		CHECK(!liveNics[i].ip.empty() && liveNics[i].ip.rfind("127.", 0) != 0 && liveNics[i].ip != "0.0.0.0",
		      "listLanInterfaces returned invalid/loopback IP: " + liveNics[i].ip);
		if (i > 0) {
			CHECK(liveNics[i - 1].score >= liveNics[i].score, "listLanInterfaces not sorted by score");
		}
	}

	// preferredLanIp serialization, machine-defaults stripping, and control-char rejection
	SenderSettings st;
	st.preferredLanIp = "10.10.10.1";
	SenderSettings parsedUser;
	CHECK(SunshineApi::parseSettingsJson(SunshineApi::serializeSettingsJson(st, false), parsedUser) &&
		      parsedUser.preferredLanIp == "10.10.10.1",
	      "preferredLanIp user JSON round-trip failed");
	SenderSettings parsedMachine;
	CHECK(SunshineApi::parseSettingsJson(SunshineApi::serializeSettingsJson(st, true), parsedMachine) &&
		      parsedMachine.preferredLanIp.empty(),
	      "Machine-defaults scope must not persist per-user preferredLanIp");
	SenderSettings parsedBad;
	CHECK(SunshineApi::parseSettingsJson(R"({"preferredLanIp":"10.10.10.1\r\nInjected"})", parsedBad) &&
		      parsedBad.preferredLanIp.empty(),
	      "Malformed preferredLanIp with control chars must be rejected");

	// Changing ONLY preferredLanIp in Advanced Settings must NOT restart Sunshine
	GpuInfo nvGpu;
	nvGpu.vendor = GpuVendor::Nvidia;
	nvGpu.name = "NVIDIA GeForce RTX 4090";
	nvGpu.fingerprint = "10DE:2684:NVIDIA GeForce RTX 4090";
	SenderSettings unopt;
	CHECK(!SunshineApi::shouldReoptimizeAfterAdvancedSave("auto", "auto", true, true, unopt, nvGpu, true),
	      "Changing preferredLanIp alone must not trigger Sunshine re-optimization");
	CHECK(SunshineApi::shouldReoptimizeAfterAdvancedSave("auto", "p5", true, true, unopt, nvGpu, true),
	      "Changing both encoder preset and preferredLanIp must still trigger re-optimization");

	// 3. Sunshine display log JSON parsing, label disambiguation, and validation guards
	const std::string sampleLog = R"(
[2026-12-08 12:38:50.271]: Info: Currently available display devices:
[
  {
    "device_id": "{09c51b93-f72e-534f-950d-d3709bb1c010}",
    "display_name": "\\\\.\\DISPLAY4",
    "friendly_name": "LG ULTRAGEAR",
    "info": {
      "primary": false,
      "refresh_rate": { "type": "rational", "value": { "denominator": 1000, "numerator": 179960 } },
      "resolution": { "height": 1440, "width": 2560 }
    }
  },
  {
    "device_id": "{7e397a66-7545-5188-94d0-8277f927e229}",
    "display_name": "\\\\.\\DISPLAY2",
    "friendly_name": "XG27AQDMES",
    "info": {
      "primary": true,
      "refresh_rate": { "type": "rational", "value": { "denominator": 1000, "numerator": 239970 } },
      "resolution": { "height": 1440, "width": 2560 }
    }
  },
  {
    "device_id": "{97449bf1-fb8e-55af-b81c-cd068a9f899f}",
    "display_name": "\\\\.\\DISPLAY3",
    "friendly_name": "LG ULTRAGEAR",
    "info": {
      "primary": false,
      "refresh_rate": { "type": "rational", "value": { "denominator": 1000, "numerator": 179960 } },
      "resolution": { "height": 1440, "width": 2560 }
    }
  }
]
)";
	auto parsedDisplays = SunshineApi::parseSunshineDisplayLogJson(sampleLog);
	CHECK(parsedDisplays.size() == 3, "Expected 3 parsed displays from Sunshine log JSON");
	CHECK(parsedDisplays[1].outputId == "{7e397a66-7545-5188-94d0-8277f927e229}" &&
		      parsedDisplays[1].deviceName == "DISPLAY2" && parsedDisplays[1].friendlyName == "XG27AQDMES" &&
		      parsedDisplays[1].isPrimary && parsedDisplays[1].width == 2560 &&
		      parsedDisplays[1].height == 1440 && parsedDisplays[1].refreshHz == 240,
	      "Primary Sunshine display fields mismatch");
	std::string lblPrimary = SunshineApi::formatDisplayOutputLabel(parsedDisplays[1], "Primary");
	std::string lblLg3 = SunshineApi::formatDisplayOutputLabel(parsedDisplays[2], "Primary");
	std::string lblLg4 = SunshineApi::formatDisplayOutputLabel(parsedDisplays[0], "Primary");
	CHECK(lblPrimary == "XG27AQDMES (2560x1440 @ 240Hz, Primary) [DISPLAY2]",
	      "Unexpected primary display label: " + lblPrimary);
	CHECK(lblLg3 != lblLg4 && lblLg3.find("[DISPLAY3]") != std::string::npos &&
		      lblLg4.find("[DISPLAY4]") != std::string::npos,
	      "Identical monitors must be disambiguated by display tag");

	std::string outErr;
	CHECK(!SunshineApi::applyOutputName(SunshineCredentials{}, "DISPLAY1\r\nInjected", false, outErr),
	      "applyOutputName must reject control characters");
	CHECK(!SunshineApi::changeCredentials(SunshineCredentials{"u", "p"}, SunshineCredentials{"u", "bad\npass"}, outErr),
	      "changeCredentials must reject control characters");
	CHECK(!SunshineApi::changeCredentials(SunshineCredentials{}, SunshineCredentials{"u", "p"}, outErr),
	      "changeCredentials must reject missing current credentials");
#endif

	std::cout << "[PASS] testMultiNicStreamIpAndSelection (OBS strict Stream IP + listener + Sender NIC selector)"
		  << std::endl;
	return true;
}

} // namespace

#ifdef _WIN32
// The codec proxy loads its sidecar with LOAD_LIBRARY_SEARCH_* flags (plugin dir, OBS exe dir, System32, and
// explicitly registered directories; never CWD or PATH). Inside OBS, FFmpeg lives next to obs64.exe. For this
// standalone test process, explicitly register the FFmpeg bin directory that build-release.ps1 puts first on PATH.
void registerFfmpegDllDirectoryFromPath()
{
	const char *backend = std::getenv("MOONLIGHT_OBS_CODEC_BACKEND");
	std::vector<std::wstring> wanted;
	if (backend && std::string(backend) == "ff7") {
		wanted = {L"avcodec-61.dll"};
	} else if (backend && std::string(backend) == "ff8") {
		wanted = {L"avcodec-62.dll"};
	} else {
		wanted = {L"avcodec-62.dll", L"avcodec-61.dll"};
	}
	std::vector<wchar_t> buf(32768);
	DWORD len = GetEnvironmentVariableW(L"PATH", buf.data(), static_cast<DWORD>(buf.size()));
	if (len == 0 || len >= buf.size()) {
		return;
	}
	std::wstringstream ss(std::wstring(buf.data(), len));
	std::wstring dir;
	while (std::getline(ss, dir, L';')) {
		if (dir.empty()) {
			continue;
		}
		for (const auto &dll : wanted) {
			std::filesystem::path candidate = std::filesystem::path(dir) / dll;
			std::error_code ec;
			if (std::filesystem::exists(candidate, ec) && std::filesystem::path(dir).is_absolute()) {
				AddDllDirectory(dir.c_str());
				std::wcout << L"  Registered FFmpeg DLL directory for tests: " << dir << std::endl;
				return;
			}
		}
	}
}
#endif

int main()
{
	std::cout << "=== moonlight-obs automated verification suite ===" << std::endl;
#ifdef _WIN32
	registerFfmpegDllDirectoryFromPath();
#endif
	// Run every test without short-circuiting so a failure in one test never hides subsequent tests
	bool ok = true;
	auto run = [&](bool res) { ok = ok && res; };
	run(testIdentityAndConfig());
	run(testCryptoPrimitives());
	run(testLoopbackPairingAndHttps());
	run(testDecoders());
	run(testFramePacer());
#ifdef _WIN32
	run(testD3D11FrameOrder());
#endif
	run(testD3D11ZeroCopyInterop());
	run(testUpdateChecker());
	run(testChunkedAndResponseCap());
	run(testHostStringSanitizationAndDiscoveryFilters());
	run(testUpdaterUrlValidation());
	run(testFractionalFpsConfig());
	run(testGpuDecodeCaps());
	run(testConnectRefusedFastFail());
	run(testLocaleParityAndCleanStrings());
	run(testMultiNicStreamIpAndSelection());
#if defined(_WIN32) || defined(__linux__)
	run(testSenderConfigRevisionAndNvencDefaults());
#endif
#if defined(__linux__)
	run(testLinuxSecurityAndConfigInvariants());
#elif defined(__APPLE__)
	run(testMacosSecurityAndConfigInvariants());
#endif
	if (!ok) {
		std::cerr << "=== TESTS FAILED ===" << std::endl;
		return 1;
	}
	std::cout << "=== ALL TESTS PASSED ===" << std::endl;
	return 0;
}
