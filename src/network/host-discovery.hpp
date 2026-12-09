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

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace moonlight_obs {

struct DiscoveredHost {
	std::string uuid;
	std::string name;
	std::string address;
	std::vector<std::string> addresses; // All reachable LAN IPs observed for this host (multi-NIC support)
	uint16_t httpPort = 47989;
	uint16_t httpsPort = 47984;
	std::string macAddress;
	bool paired = false;
	bool verified = false;
	std::chrono::steady_clock::time_point lastSeen;
};

class HostDiscovery {
public:
	using HostUpdatedCallback = std::function<void(const DiscoveredHost &)>;

	static HostDiscovery &instance();

	void start();
	void stop();
	void triggerImmediateScan();
	void setStreamingActive(bool active);

	std::vector<DiscoveredHost> discoveredHosts() const;
	std::optional<DiscoveredHost> findByUuid(const std::string &uuid) const;

	// Subscribe to host appearance / IP-change events (returns token id)
	uint64_t addListener(HostUpdatedCallback cb);
	void removeListener(uint64_t id);

	// Sends Wake-on-LAN magic packets to broadcast + known IP on standard & Sunshine ports.
	static bool sendWakeOnLan(const std::string &macAddress, const std::string &lastIp = "",
				  uint16_t httpPort = 47989);

	// True only for RFC1918 private (10/8, 172.16/12, 192.168/16) and link-local (169.254/16) IPv4 literals.
	// mDNS-advertised addresses outside these ranges are ignored so a rogue reply cannot aim probes elsewhere.
	static bool isPrivateLanIpv4(const std::string &ip);

private:
	HostDiscovery() = default;
	~HostDiscovery();

	void runLoop();
	void queryOnce();
	void probeCandidate(const std::string &ip, uint16_t port);

	mutable std::mutex mutex_;
	std::atomic<bool> running_{false};
	std::atomic<bool> cancelFlag_{false};
	std::atomic<bool> scanRequested_{false};
	std::atomic<int> activeStreams_{0};
	std::thread thread_;

	std::unordered_map<std::string, DiscoveredHost> hostsByUuid_;
	uint64_t nextListenerId_ = 1;
	std::unordered_map<uint64_t, HostUpdatedCallback> listeners_;
};

} // namespace moonlight_obs
