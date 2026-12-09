/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 moonlight-obs contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "host-discovery.hpp"
#include "config/plugin-config.hpp"
#include "nv-http.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <mdns.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <set>

namespace moonlight_obs {

namespace {

constexpr const char *kServiceName = "_nvstream._tcp.local.";
constexpr int kScanIntervalMs = 3000;
constexpr int kStreamingScanIntervalMs = 30000;
constexpr int kHostStaleMs = 15000;
constexpr int kStreamingHostStaleMs = 45000;

struct MdnsCandidate {
	std::string ip;
	uint16_t port = 47989;
};

struct MdnsParseState {
	std::set<std::string> serviceInstances;
	std::unordered_map<std::string, std::pair<std::string, uint16_t>> srvTargets; // instance -> (host, port)
	std::unordered_map<std::string, std::set<std::string>> hostIps;               // host -> all ipv4s (multi-NIC)
	std::vector<MdnsCandidate> directCandidates;
};

std::string toLowerCopy(std::string s)
{
	std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return s;
}

std::string ipFromSockaddr(const struct sockaddr *addr)
{
	char buf[INET6_ADDRSTRLEN] = {};
	if (addr->sa_family == AF_INET) {
		const auto *sin = reinterpret_cast<const struct sockaddr_in *>(addr);
		if (inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf))) {
			return std::string(buf);
		}
	} else if (addr->sa_family == AF_INET6) {
		const auto *sin6 = reinterpret_cast<const struct sockaddr_in6 *>(addr);
		if (inet_ntop(AF_INET6, &sin6->sin6_addr, buf, sizeof(buf))) {
			return std::string(buf);
		}
	}
	return {};
}

int mdnsQueryCallback(int /*sock*/, const struct sockaddr *from, size_t /*addrlen*/, mdns_entry_type_t /*entry*/,
		      uint16_t /*query_id*/, uint16_t rtype, uint16_t /*rclass*/, uint32_t /*ttl*/, const void *data,
		      size_t size, size_t name_offset, size_t /*name_length*/, size_t record_offset,
		      size_t record_length, void *user_data)
{
	auto *state = static_cast<MdnsParseState *>(user_data);
	char nameBuf[256] = {};
	size_t off = name_offset;
	mdns_string_t entryName = mdns_string_extract(data, size, &off, nameBuf, sizeof(nameBuf));
	std::string entryStr = toLowerCopy(std::string(entryName.str, entryName.length));

	if (rtype == MDNS_RECORDTYPE_PTR) {
		// Strictly filter to _nvstream._tcp.local. to avoid printer/IPP false positives
		if (entryStr.find("_nvstream._tcp") == std::string::npos) {
			return 0;
		}
		char ptrBuf[256] = {};
		mdns_string_t ptr = mdns_record_parse_ptr(data, size, record_offset, record_length, ptrBuf,
							  sizeof(ptrBuf));
		if (ptr.length > 0) {
			state->serviceInstances.insert(toLowerCopy(std::string(ptr.str, ptr.length)));
			std::string senderIp = ipFromSockaddr(from);
			if (HostDiscovery::isPrivateLanIpv4(senderIp)) {
				state->directCandidates.push_back({senderIp, 47989});
			}
		}
	} else if (rtype == MDNS_RECORDTYPE_SRV) {
		if (entryStr.find("_nvstream._tcp") == std::string::npos) {
			return 0;
		}
		char srvBuf[256] = {};
		mdns_record_srv_t srv = mdns_record_parse_srv(data, size, record_offset, record_length, srvBuf,
							      sizeof(srvBuf));
		if (srv.name.length > 0) {
			std::string targetHost = toLowerCopy(std::string(srv.name.str, srv.name.length));
			uint16_t port = srv.port ? srv.port : 47989;
			state->srvTargets[entryStr] = {targetHost, port};
			std::string senderIp = ipFromSockaddr(from);
			if (HostDiscovery::isPrivateLanIpv4(senderIp)) {
				state->directCandidates.push_back({senderIp, port});
			}
		}
	} else if (rtype == MDNS_RECORDTYPE_A) {
		struct sockaddr_in addr = {};
		mdns_record_parse_a(data, size, record_offset, record_length, &addr);
		char ipBuf[INET_ADDRSTRLEN] = {};
		if (inet_ntop(AF_INET, &addr.sin_addr, ipBuf, sizeof(ipBuf)) &&
		    HostDiscovery::isPrivateLanIpv4(std::string(ipBuf))) {
			state->hostIps[entryStr].insert(std::string(ipBuf));
		}
	}
	return 0;
}

bool parseMacBytes(const std::string &macStr, uint8_t out[6])
{
	std::string hexOnly;
	for (char c : macStr) {
		if (std::isxdigit(static_cast<unsigned char>(c))) {
			hexOnly.push_back(c);
		}
	}
	if (hexOnly.size() != 12) {
		return false;
	}
	for (int i = 0; i < 6; ++i) {
		unsigned int val = 0;
		if (std::sscanf(hexOnly.c_str() + i * 2, "%2x", &val) != 1) {
			return false;
		}
		out[i] = static_cast<uint8_t>(val);
	}
	return true;
}

} // namespace

HostDiscovery &HostDiscovery::instance()
{
	static HostDiscovery inst;
	return inst;
}

HostDiscovery::~HostDiscovery()
{
	stop();
}

void HostDiscovery::start()
{
	if (running_.exchange(true)) {
		return;
	}
	cancelFlag_.store(false);
	NvHttp::ensureSocketsInitialized();
	scanRequested_.store(true);
	thread_ = std::thread(&HostDiscovery::runLoop, this);
}

void HostDiscovery::stop()
{
	if (!running_.exchange(false)) {
		return;
	}
	cancelFlag_.store(true);
	if (thread_.joinable()) {
		thread_.join();
	}
}

void HostDiscovery::triggerImmediateScan()
{
	scanRequested_.store(true);
}

void HostDiscovery::setStreamingActive(bool active)
{
	if (active) {
		activeStreams_.fetch_add(1, std::memory_order_relaxed);
	} else {
		int prev = activeStreams_.load(std::memory_order_relaxed);
		while (prev > 0 && !activeStreams_.compare_exchange_weak(prev, prev - 1, std::memory_order_relaxed)) {
		}
	}
}

std::vector<DiscoveredHost> HostDiscovery::discoveredHosts() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	std::vector<DiscoveredHost> out;
	out.reserve(hostsByUuid_.size());
	for (const auto &kv : hostsByUuid_) {
		out.push_back(kv.second);
	}
	std::sort(out.begin(), out.end(),
		  [](const DiscoveredHost &a, const DiscoveredHost &b) { return a.name < b.name; });
	return out;
}

std::optional<DiscoveredHost> HostDiscovery::findByUuid(const std::string &uuid) const
{
	std::lock_guard<std::mutex> lock(mutex_);
	auto it = hostsByUuid_.find(uuid);
	if (it != hostsByUuid_.end()) {
		return it->second;
	}
	return std::nullopt;
}

uint64_t HostDiscovery::addListener(HostUpdatedCallback cb)
{
	std::lock_guard<std::mutex> lock(mutex_);
	uint64_t id = nextListenerId_++;
	listeners_[id] = std::move(cb);
	return id;
}

void HostDiscovery::removeListener(uint64_t id)
{
	std::lock_guard<std::mutex> lock(mutex_);
	listeners_.erase(id);
}

void HostDiscovery::runLoop()
{
	auto lastScan = std::chrono::steady_clock::now() - std::chrono::milliseconds(kScanIntervalMs);
	while (running_.load(std::memory_order_relaxed)) {
		auto now = std::chrono::steady_clock::now();
		int intervalMs = (activeStreams_.load(std::memory_order_relaxed) > 0) ? kStreamingScanIntervalMs
										      : kScanIntervalMs;
		bool due = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastScan).count() >= intervalMs;
		if (due || scanRequested_.exchange(false)) {
			// Never let a malformed network reply escape this worker thread and terminate OBS.
			try {
				queryOnce();
			} catch (...) {
			}
			lastScan = std::chrono::steady_clock::now();
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(150));
	}
}

void HostDiscovery::queryOnce()
{
	int sockets[16] = {};
	int numSockets = 0;

#ifdef _WIN32
	// Open one mDNS client socket per active IPv4 adapter so multi-NIC setups (e.g. Ethernet + VPN) all discover LAN hosts!
	ULONG bufLen = 15000;
	std::vector<uint8_t> adapterBuf(bufLen);
	auto *adapters = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(adapterBuf.data());
	ULONG ret = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr,
					 adapters, &bufLen);
	if (ret == ERROR_BUFFER_OVERFLOW) {
		adapterBuf.resize(bufLen);
		adapters = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(adapterBuf.data());
		ret = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr,
					   adapters, &bufLen);
	}
	if (ret == NO_ERROR) {
		for (auto *a = adapters; a != nullptr && numSockets < 16; a = a->Next) {
			if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
				continue;
			}
			for (auto *ua = a->FirstUnicastAddress; ua != nullptr && numSockets < 16; ua = ua->Next) {
				if (ua->Address.lpSockaddr && ua->Address.lpSockaddr->sa_family == AF_INET) {
					auto *sin = reinterpret_cast<struct sockaddr_in *>(ua->Address.lpSockaddr);
					int s = mdns_socket_open_ipv4(sin);
					if (s >= 0) {
						sockets[numSockets++] = s;
					}
				}
			}
		}
	}
#else
	// POSIX multi-NIC mDNS discovery via getifaddrs() so multi-interface Linux hosts discover LAN Gaming PCs cleanly
	struct ifaddrs *ifap = nullptr;
	if (getifaddrs(&ifap) == 0 && ifap) {
		for (struct ifaddrs *ifa = ifap; ifa != nullptr && numSockets < 16; ifa = ifa->ifa_next) {
			if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) {
				continue;
			}
			if (!(ifa->ifa_flags & IFF_UP) || (ifa->ifa_flags & IFF_LOOPBACK)) {
				continue;
			}
			auto *sin = reinterpret_cast<struct sockaddr_in *>(ifa->ifa_addr);
			int s = mdns_socket_open_ipv4(sin);
			if (s >= 0) {
				sockets[numSockets++] = s;
			}
		}
		freeifaddrs(ifap);
	}
#endif

	if (numSockets == 0) {
		int s = mdns_socket_open_ipv4(nullptr);
		if (s >= 0) {
			sockets[numSockets++] = s;
		}
	}

	if (numSockets == 0) {
		return;
	}

	std::vector<uint8_t> buffer(4096);
	MdnsParseState state;
	for (int i = 0; i < numSockets; ++i) {
		mdns_query_send(sockets[i], MDNS_RECORDTYPE_PTR, kServiceName, std::strlen(kServiceName), buffer.data(),
				buffer.size(), 0);
	}

	// Collect replies for up to 750ms across all sockets
	auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(750);
	while (running_.load(std::memory_order_relaxed) && std::chrono::steady_clock::now() < deadline) {
#ifdef _WIN32
		fd_set readfs;
		FD_ZERO(&readfs);
		int maxFd = 0;
		for (int i = 0; i < numSockets; ++i) {
			FD_SET(sockets[i], &readfs);
			if (sockets[i] > maxFd) {
				maxFd = sockets[i];
			}
		}
		timeval tv;
		tv.tv_sec = 0;
		tv.tv_usec = 100000;
		int rc = select(maxFd + 1, &readfs, nullptr, nullptr, &tv);
		if (rc > 0) {
			for (int i = 0; i < numSockets; ++i) {
				if (FD_ISSET(sockets[i], &readfs)) {
					mdns_query_recv(sockets[i], buffer.data(), buffer.size(), mdnsQueryCallback,
							&state, 0);
				}
			}
		}
#else
		struct pollfd pfds[16] = {};
		for (int i = 0; i < numSockets; ++i) {
			pfds[i].fd = sockets[i];
			pfds[i].events = POLLIN;
		}
		int rc = poll(pfds, static_cast<nfds_t>(numSockets), 100);
		if (rc > 0) {
			for (int i = 0; i < numSockets; ++i) {
				if (pfds[i].revents & POLLIN) {
					mdns_query_recv(sockets[i], buffer.data(), buffer.size(), mdnsQueryCallback,
							&state, 0);
				}
			}
		}
#endif
	}

	for (int i = 0; i < numSockets; ++i) {
		mdns_socket_close(sockets[i]);
	}

	// Deduplicate resolved (ip, port) pairs; prioritize saved paired/manual hosts first and cap mDNS flood
	constexpr size_t kMaxCandidatesPerScan = 32;
	std::vector<std::pair<std::string, uint16_t>> orderedCandidates;
	std::set<std::pair<std::string, uint16_t>> seenCandidates;
	auto addCandidate = [&](const std::string &ip, uint16_t port) {
		if (orderedCandidates.size() >= kMaxCandidatesPerScan) {
			return;
		}
		auto key = std::make_pair(ip, port);
		if (seenCandidates.insert(key).second) {
			orderedCandidates.push_back(std::move(key));
		}
	};

	// Probe saved paired/manual hosts first so cross-subnet / VLAN / multi-NIC hosts stay live and cannot be starved by mDNS
	for (const auto &saved : PluginConfig::instance().hosts()) {
		uint16_t p = saved.httpPort ? saved.httpPort : 47989;
		if (!saved.manualAddress.empty()) {
			addCandidate(saved.manualAddress, p);
		}
		if (!saved.address.empty() && saved.address != saved.manualAddress) {
			addCandidate(saved.address, p);
		}
	}
	for (const auto &kv : state.srvTargets) {
		auto ipIt = state.hostIps.find(kv.second.first);
		if (ipIt != state.hostIps.end()) {
			for (const auto &ip : ipIt->second) {
				if (isPrivateLanIpv4(ip)) {
					addCandidate(ip, kv.second.second);
				}
			}
		}
	}
	for (const auto &c : state.directCandidates) {
		if (isPrivateLanIpv4(c.ip)) {
			addCandidate(c.ip, c.port);
		}
	}

	for (const auto &cand : orderedCandidates) {
		if (!running_.load(std::memory_order_relaxed)) {
			break;
		}
		probeCandidate(cand.first, cand.second);
	}

	// Evict hosts that stopped responding so offline status updates automatically
	auto now = std::chrono::steady_clock::now();
	int staleMs = (activeStreams_.load(std::memory_order_relaxed) > 0) ? kStreamingHostStaleMs : kHostStaleMs;
	std::lock_guard<std::mutex> lock(mutex_);
	for (auto it = hostsByUuid_.begin(); it != hostsByUuid_.end();) {
		auto ageMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - it->second.lastSeen).count();
		if (ageMs > staleMs) {
			it = hostsByUuid_.erase(it);
		} else {
			++it;
		}
	}
}

void HostDiscovery::probeCandidate(const std::string &ip, uint16_t port)
{
	// Check if we already have a paired host matching this address so we can query HTTPS PairStatus
	auto existing = PluginConfig::instance().findHostByAddress(ip, port);
	std::string certPem = existing ? existing->serverCertPem : "";
	uint16_t httpsPort = existing ? existing->httpsPort : 0;

	NvHttp http(ip, port, httpsPort, certPem, existing ? !existing->isNvidiaServerSoftware : true);
	ServerInfo info;
	if (!http.getServerInfo(info, true, &cancelFlag_).ok() || info.uuid.empty()) {
		return;
	}

	// If we didn't find by IP (DHCP changed!), check by UUID so we keep paired metadata updated
	auto byUuid = PluginConfig::instance().findHostByUuid(info.uuid);
	bool entryVerified = false;
	if (byUuid && byUuid->isPaired()) {
		// A paired host's saved record (address/ports/name/MAC) may ONLY be updated from a reply that proved
		// the host's identity over mutual TLS with the pinned server certificate.
		// If pinned TLS fails (e.g. user reset Sunshine), NEVER modify the saved record, and only surface an
		// unverified paired=false entry for the UI's "Needs Re-pair" flow when no fresh verified entry exists.
		bool verified = info.verifiedTls && existing && existing->uuid == byUuid->uuid;
		if (!verified) {
			NvHttp httpsCheck(ip, port, info.httpsPort, byUuid->serverCertPem, !byUuid->isNvidiaServerSoftware);
			ServerInfo httpsInfo;
			if (httpsCheck.getServerInfo(httpsInfo, true, &cancelFlag_).ok() && httpsInfo.verifiedTls &&
			    httpsInfo.uuid == byUuid->uuid) {
				info = httpsInfo;
				verified = true;
			}
		}
		if (verified) {
			entryVerified = true;
			PluginConfig::instance().updateHostNetworkInfo(info.uuid, ip, port, info.httpsPort,
								       info.hostname, info.macAddress, info.appVersion,
								       info.gfeVersion, info.isNvidiaServerSoftware,
								       info.serverCodecModeSupport);
		} else {
			info.paired = false;
		}
	}

	DiscoveredHost dh;
	dh.uuid = info.uuid;
	dh.name = info.hostname.empty() ? ip : info.hostname;
	dh.address = ip;
	dh.addresses.push_back(ip);
	dh.httpPort = port;
	dh.httpsPort = info.httpsPort;
	dh.macAddress = info.macAddress;
	dh.paired = info.paired;
	dh.verified = entryVerified;
	dh.lastSeen = std::chrono::steady_clock::now();

	std::vector<HostUpdatedCallback> cbs;
	bool published = false;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		auto it = hostsByUuid_.find(dh.uuid);
		if (it != hostsByUuid_.end()) {
			auto ageMs = std::chrono::duration_cast<std::chrono::milliseconds>(dh.lastSeen -
													   it->second.lastSeen)
					     .count();
			if (it->second.verified && !dh.verified && ageMs <= kHostStaleMs) {
				// Keep the fresh TLS-verified entry; never let an unverified peer overwrite it
				return;
			}
			// Preserve all verified (or unpaired) multi-NIC IPs seen within the freshness window
			if (ageMs <= kHostStaleMs && it->second.verified == dh.verified) {
				std::vector<std::string> merged = it->second.addresses;
				if (std::find(merged.begin(), merged.end(), ip) == merged.end() && merged.size() < 8) {
					merged.push_back(ip);
				}
				dh.addresses = std::move(merged);
				// Keep the preferred/manual IP as primary address if already present
				if (byUuid && !byUuid->manualAddress.empty() &&
				    std::find(dh.addresses.begin(), dh.addresses.end(), byUuid->manualAddress) !=
					    dh.addresses.end()) {
					dh.address = byUuid->manualAddress;
				}
			}
		}
		hostsByUuid_[dh.uuid] = dh;
		published = true;
		cbs.reserve(listeners_.size());
		for (const auto &kv : listeners_) {
			cbs.push_back(kv.second);
		}
	}

	if (published && (!byUuid || entryVerified)) {
		for (const auto &cb : cbs) {
			cb(dh);
		}
	}
}

bool HostDiscovery::isPrivateLanIpv4(const std::string &ip)
{
	if (ip.empty()) {
		return false;
	}
	struct in_addr a = {};
	if (inet_pton(AF_INET, ip.c_str(), &a) != 1) {
		return false;
	}
	uint32_t v = ntohl(a.s_addr);
	uint8_t b0 = static_cast<uint8_t>(v >> 24);
	uint8_t b1 = static_cast<uint8_t>((v >> 16) & 0xFF);
	if (b0 == 10) {
		return true;
	}
	if (b0 == 172 && b1 >= 16 && b1 <= 31) {
		return true;
	}
	if (b0 == 192 && b1 == 168) {
		return true;
	}
	if (b0 == 169 && b1 == 254) {
		return true;
	}
	return false;
}

bool HostDiscovery::sendWakeOnLan(const std::string &macAddress, const std::string &lastIp, uint16_t httpPort)
{
	uint8_t mac[6] = {};
	if (!parseMacBytes(macAddress, mac)) {
		return false;
	}

	NvHttp::ensureSocketsInitialized();

	// 102-byte WoL magic packet: 6x 0xFF followed by 16x MAC
	uint8_t packet[102];
	std::memset(packet, 0xFF, 6);
	for (int i = 0; i < 16; ++i) {
		std::memcpy(packet + 6 + i * 6, mac, 6);
	}

	uint16_t basePort = httpPort ? httpPort : 47989;
	std::vector<uint16_t> ports = {
		9,
		47009,
		static_cast<uint16_t>((47998 - 47989) + basePort),
		static_cast<uint16_t>((47999 - 47989) + basePort),
		static_cast<uint16_t>((48000 - 47989) + basePort),
		static_cast<uint16_t>((48002 - 47989) + basePort),
		static_cast<uint16_t>((48010 - 47989) + basePort),
	};

	std::vector<std::string> targets = {"255.255.255.255"};
	if (!lastIp.empty()) {
		targets.push_back(lastIp);
	}

#ifdef _WIN32
	SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (sock == INVALID_SOCKET) {
		return false;
	}
#else
	int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (sock < 0) {
		return false;
	}
#endif

	int bcast = 1;
	setsockopt(sock, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char *>(&bcast), sizeof(bcast));

	bool sentAny = false;
	for (const auto &ip : targets) {
		struct sockaddr_in dst = {};
		dst.sin_family = AF_INET;
		if (inet_pton(AF_INET, ip.c_str(), &dst.sin_addr) != 1) {
			continue;
		}
		for (uint16_t p : ports) {
			dst.sin_port = htons(p);
			int rc = sendto(sock, reinterpret_cast<const char *>(packet), sizeof(packet), 0,
					reinterpret_cast<const struct sockaddr *>(&dst), sizeof(dst));
			if (rc == static_cast<int>(sizeof(packet))) {
				sentAny = true;
			}
		}
	}

#ifdef _WIN32
	closesocket(sock);
#else
	close(sock);
#endif
	return sentAny;
}

} // namespace moonlight_obs
