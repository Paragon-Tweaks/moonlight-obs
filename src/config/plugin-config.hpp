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
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace moonlight_obs {

struct PairedHost {
	std::string uuid;
	std::string name;
	std::string address;          // Last known active IP/hostname
	std::string manualAddress;    // Optional user-entered IP/hostname (preferred if set)
	bool lockManualAddress = false; // If true and manualAddress is set, never fall back to other NIC IPs
	uint16_t httpPort = 47989;
	uint16_t httpsPort = 47984;
	std::string macAddress;     // "AA:BB:CC:DD:EE:FF" for WoL
	std::string serverCertPem;  // Pinned PEM server certificate
	std::string appVersion;     // e.g. "7.1.431.-1"
	std::string gfeVersion;
	bool isNvidiaServerSoftware = false;
	int serverCodecModeSupport = 0;

	bool isPaired() const { return !serverCertPem.empty() && !uuid.empty(); }
};

class PluginConfig {
public:
	static PluginConfig &instance();

	// Initialize with explicit config file path (called from obs_module_load or unit tests)
	bool loadFromFile(const std::string &filePath);
	bool save() const;

	std::string configPath() const;

	// Client identity fields
	std::string clientName() const;
	void setClientName(const std::string &name);

	std::string uniqueId() const;
	std::string clientCertPem() const;
	std::string clientKeyPem() const;
	void setIdentity(const std::string &uniqueId, const std::string &certPem, const std::string &keyPem);

	// Update checker preferences
	bool autoCheckUpdates() const;
	void setAutoCheckUpdates(bool enabled);
	std::string dismissedUpdateVersion() const;
	void setDismissedUpdateVersion(const std::string &version);

	// Paired hosts management
	std::vector<PairedHost> hosts() const;
	std::optional<PairedHost> findHostByUuid(const std::string &uuid) const;
	std::optional<PairedHost> findHostByAddress(const std::string &address, uint16_t httpPort) const;
	void upsertHost(const PairedHost &host);
	bool removeHost(const std::string &uuid);

	// Update host's cached IP/ports without overwriting user manual address or cert
	void updateHostNetworkInfo(const std::string &uuid, const std::string &address, uint16_t httpPort,
				   uint16_t httpsPort, const std::string &name, const std::string &macAddress,
				   const std::string &appVersion, const std::string &gfeVersion,
				   bool isNvidiaServerSoftware, int serverCodecModeSupport);

	// Set or clear a paired host's preferred/pinned stream IP (empty manualAddress = Auto LAN discovery).
	// If httpPort is non-zero, updates httpPort too. Notifies active SessionSupervisors immediately.
	bool setHostStreamAddress(const std::string &uuid, const std::string &manualAddress, uint16_t httpPort,
				  bool lockManualAddress);

	using HostChangedCallback = std::function<void(const std::string &uuid)>;
	uint64_t addHostChangedListener(HostChangedCallback cb);
	void removeHostChangedListener(uint64_t id);

private:
	PluginConfig() = default;
	bool saveLocked() const;
	static std::string defaultClientName();

	mutable std::mutex mutex_;
	std::string filePath_;
	std::string clientName_;
	std::string uniqueId_;
	std::string clientCertPem_;
	std::string clientKeyPem_;
	bool autoCheckUpdates_ = true;
	std::string dismissedUpdateVersion_;
	std::vector<PairedHost> hosts_;
	uint64_t nextHostListenerId_ = 1;
	std::unordered_map<uint64_t, HostChangedCallback> hostListeners_;
};

} // namespace moonlight_obs
