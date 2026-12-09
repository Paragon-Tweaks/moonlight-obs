/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 moonlight-obs contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "plugin-config.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
#endif

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace moonlight_obs {

namespace {

json hostToJson(const PairedHost &h)
{
	return json{
		{"uuid", h.uuid},
		{"name", h.name},
		{"address", h.address},
		{"manualAddress", h.manualAddress},
		{"lockManualAddress", h.lockManualAddress},
		{"httpPort", h.httpPort},
		{"httpsPort", h.httpsPort},
		{"macAddress", h.macAddress},
		{"serverCertPem", h.serverCertPem},
		{"appVersion", h.appVersion},
		{"gfeVersion", h.gfeVersion},
		{"isNvidiaServerSoftware", h.isNvidiaServerSoftware},
		{"serverCodecModeSupport", h.serverCodecModeSupport},
	};
}

PairedHost hostFromJson(const json &j)
{
	PairedHost h;
	h.uuid = j.value("uuid", "");
	h.name = j.value("name", "");
	h.address = j.value("address", "");
	h.manualAddress = j.value("manualAddress", "");
	h.lockManualAddress = j.value("lockManualAddress", false);
	h.httpPort = j.value("httpPort", static_cast<uint16_t>(47989));
	h.httpsPort = j.value("httpsPort", static_cast<uint16_t>(47984));
	h.macAddress = j.value("macAddress", "");
	h.serverCertPem = j.value("serverCertPem", "");
	h.appVersion = j.value("appVersion", "");
	h.gfeVersion = j.value("gfeVersion", "");
	h.isNvidiaServerSoftware = j.value("isNvidiaServerSoftware", false);
	h.serverCodecModeSupport = j.value("serverCodecModeSupport", 0);
	return h;
}

} // namespace

PluginConfig &PluginConfig::instance()
{
	static PluginConfig inst;
	return inst;
}

std::string PluginConfig::defaultClientName()
{
	char hostBuf[256] = {};
#ifdef _WIN32
	DWORD sz = static_cast<DWORD>(sizeof(hostBuf) - 1);
	if (GetComputerNameA(hostBuf, &sz) && sz > 0) {
		return std::string("OBS Studio (") + hostBuf + ")";
	}
#else
	if (gethostname(hostBuf, sizeof(hostBuf) - 1) == 0 && hostBuf[0] != '\0') {
		return std::string("OBS Studio (") + hostBuf + ")";
	}
#endif
	return "OBS Studio";
}

bool PluginConfig::loadFromFile(const std::string &filePath)
{
	std::lock_guard<std::mutex> lock(mutex_);
	filePath_ = filePath;
	clientName_ = defaultClientName();
	uniqueId_.clear();
	clientCertPem_.clear();
	clientKeyPem_.clear();
	autoCheckUpdates_ = true;
	dismissedUpdateVersion_.clear();
	hosts_.clear();

	std::error_code ec;
	fs::path p(filePath_);
	if (p.has_parent_path()) {
		fs::create_directories(p.parent_path(), ec);
	}

	if (!fs::exists(p, ec)) {
		return true; // Fresh config is valid
	}

	try {
		std::ifstream in(p, std::ios::binary);
		if (!in.is_open()) {
			return false;
		}
		json root = json::parse(in);
		if (root.contains("clientName") && root["clientName"].is_string()) {
			auto cn = root["clientName"].get<std::string>();
			if (!cn.empty()) {
				clientName_ = cn;
			}
		}
		uniqueId_ = root.value("uniqueId", "");
		clientCertPem_ = root.value("clientCertPem", "");
		clientKeyPem_ = root.value("clientKeyPem", "");
		autoCheckUpdates_ = root.value("autoCheckUpdates", true);
		dismissedUpdateVersion_ = root.value("dismissedUpdateVersion", "");

		if (root.contains("hosts") && root["hosts"].is_array()) {
			for (const auto &hj : root["hosts"]) {
				PairedHost h = hostFromJson(hj);
				if (!h.uuid.empty()) {
					// Sanitize persisted host display names so legacy/poisoned entries never inject markup
					std::string cleanName;
					cleanName.reserve(std::min<size_t>(h.name.size(), 128));
					for (unsigned char c : h.name) {
						if (cleanName.size() >= 128)
							break;
						if (c < 0x20 || c == 0x7F || c == '<' || c == '>' || c == '&')
							continue;
						cleanName.push_back(static_cast<char>(c));
					}
					h.name = std::move(cleanName);
					hosts_.push_back(std::move(h));
				}
			}
		}
		return true;
	} catch (...) {
		return false;
	}
}

bool PluginConfig::save() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return saveLocked();
}

bool PluginConfig::saveLocked() const
{
	if (filePath_.empty()) {
		return false;
	}

	std::error_code ec;
	fs::path p(filePath_);
	if (p.has_parent_path()) {
		fs::create_directories(p.parent_path(), ec);
	}

	json root;
	root["version"] = 1;
	root["clientName"] = clientName_.empty() ? defaultClientName() : clientName_;
	root["uniqueId"] = uniqueId_;
	root["clientCertPem"] = clientCertPem_;
	root["clientKeyPem"] = clientKeyPem_;
	root["autoCheckUpdates"] = autoCheckUpdates_;
	root["dismissedUpdateVersion"] = dismissedUpdateVersion_;

	json hostsArr = json::array();
	for (const auto &h : hosts_) {
		hostsArr.push_back(hostToJson(h));
	}
	root["hosts"] = std::move(hostsArr);

	std::string payload = root.dump(2);

#ifndef _WIN32
	if (p.has_parent_path()) {
		struct stat dirSt = {};
		if (lstat(p.parent_path().c_str(), &dirSt) != 0 || !S_ISDIR(dirSt.st_mode) || S_ISLNK(dirSt.st_mode)) {
			return false;
		}
		chmod(p.parent_path().c_str(), 0700);
	}
	struct stat targetSt = {};
	if (lstat(p.c_str(), &targetSt) == 0 && S_ISLNK(targetSt.st_mode)) {
		return false;
	}
	std::string tmpl = p.string() + ".tmp.XXXXXX";
	std::vector<char> tmplBuf(tmpl.begin(), tmpl.end());
	tmplBuf.push_back('\0');
	int fd = mkstemp(tmplBuf.data());
	if (fd < 0) {
		return false;
	}
	fcntl(fd, F_SETFD, FD_CLOEXEC);
	fchmod(fd, 0600);
	size_t off = 0;
	bool writeOk = true;
	while (off < payload.size()) {
		ssize_t w = write(fd, payload.data() + off, payload.size() - off);
		if (w < 0 && errno == EINTR) {
			continue;
		}
		if (w <= 0) {
			writeOk = false;
			break;
		}
		off += static_cast<size_t>(w);
	}
	fsync(fd);
	close(fd);
	if (!writeOk) {
		unlink(tmplBuf.data());
		return false;
	}
	if (lstat(p.c_str(), &targetSt) == 0 && S_ISLNK(targetSt.st_mode)) {
		unlink(tmplBuf.data());
		return false;
	}
	if (rename(tmplBuf.data(), p.c_str()) != 0) {
		unlink(tmplBuf.data());
		return false;
	}
	return true;
#else
	fs::path tmpPath = p;
	tmpPath += ".tmp";

	{
		std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
		if (!out.is_open()) {
			return false;
		}
		out << payload;
		out.flush();
		if (!out.good()) {
			return false;
		}
	}

	fs::rename(tmpPath, p, ec);
	if (ec) {
		// On Windows, rename fails if target exists in some stdlib versions; replace explicitly
		fs::remove(p, ec);
		ec.clear();
		fs::rename(tmpPath, p, ec);
		if (ec) {
			return false;
		}
	}
	return true;
#endif
}

std::string PluginConfig::configPath() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return filePath_;
}

std::string PluginConfig::clientName() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return clientName_.empty() ? defaultClientName() : clientName_;
}

void PluginConfig::setClientName(const std::string &name)
{
	std::lock_guard<std::mutex> lock(mutex_);
	clientName_ = name.empty() ? defaultClientName() : name;
	saveLocked();
}

std::string PluginConfig::uniqueId() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return uniqueId_;
}

std::string PluginConfig::clientCertPem() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return clientCertPem_;
}

std::string PluginConfig::clientKeyPem() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return clientKeyPem_;
}

void PluginConfig::setIdentity(const std::string &uniqueId, const std::string &certPem, const std::string &keyPem)
{
	std::lock_guard<std::mutex> lock(mutex_);
	uniqueId_ = uniqueId;
	clientCertPem_ = certPem;
	clientKeyPem_ = keyPem;
	saveLocked();
}

bool PluginConfig::autoCheckUpdates() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return autoCheckUpdates_;
}

void PluginConfig::setAutoCheckUpdates(bool enabled)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (autoCheckUpdates_ != enabled) {
		autoCheckUpdates_ = enabled;
		saveLocked();
	}
}

std::string PluginConfig::dismissedUpdateVersion() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return dismissedUpdateVersion_;
}

void PluginConfig::setDismissedUpdateVersion(const std::string &version)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (dismissedUpdateVersion_ != version) {
		dismissedUpdateVersion_ = version;
		saveLocked();
	}
}

std::vector<PairedHost> PluginConfig::hosts() const
{
	std::lock_guard<std::mutex> lock(mutex_);
	return hosts_;
}

std::optional<PairedHost> PluginConfig::findHostByUuid(const std::string &uuid) const
{
	std::lock_guard<std::mutex> lock(mutex_);
	for (const auto &h : hosts_) {
		if (h.uuid == uuid) {
			return h;
		}
	}
	return std::nullopt;
}

std::optional<PairedHost> PluginConfig::findHostByAddress(const std::string &address, uint16_t httpPort) const
{
	std::lock_guard<std::mutex> lock(mutex_);
	for (const auto &h : hosts_) {
		if ((h.address == address || h.manualAddress == address) && h.httpPort == httpPort) {
			return h;
		}
	}
	return std::nullopt;
}

void PluginConfig::upsertHost(const PairedHost &host)
{
	std::lock_guard<std::mutex> lock(mutex_);
	auto it = std::find_if(hosts_.begin(), hosts_.end(),
			       [&](const PairedHost &h) { return h.uuid == host.uuid; });
	if (it != hosts_.end()) {
		*it = host;
	} else {
		hosts_.push_back(host);
	}
	saveLocked();
}

bool PluginConfig::removeHost(const std::string &uuid)
{
	std::lock_guard<std::mutex> lock(mutex_);
	auto oldSize = hosts_.size();
	hosts_.erase(std::remove_if(hosts_.begin(), hosts_.end(),
				    [&](const PairedHost &h) { return h.uuid == uuid; }),
		     hosts_.end());
	if (hosts_.size() != oldSize) {
		saveLocked();
		return true;
	}
	return false;
}

void PluginConfig::updateHostNetworkInfo(const std::string &uuid, const std::string &address, uint16_t httpPort,
					 uint16_t httpsPort, const std::string &name, const std::string &macAddress,
					 const std::string &appVersion, const std::string &gfeVersion,
					 bool isNvidiaServerSoftware, int serverCodecModeSupport)
{
	std::lock_guard<std::mutex> lock(mutex_);
	for (auto &h : hosts_) {
		if (h.uuid == uuid) {
			bool changed = false;
			if (!address.empty() && h.address != address) {
				h.address = address;
				changed = true;
			}
			if (httpPort != 0 && h.httpPort != httpPort) {
				h.httpPort = httpPort;
				changed = true;
			}
			if (httpsPort != 0 && h.httpsPort != httpsPort) {
				h.httpsPort = httpsPort;
				changed = true;
			}
			if (!name.empty() && h.name != name) {
				h.name = name;
				changed = true;
			}
			if (!macAddress.empty() && h.macAddress != macAddress) {
				h.macAddress = macAddress;
				changed = true;
			}
			if (!appVersion.empty() && h.appVersion != appVersion) {
				h.appVersion = appVersion;
				changed = true;
			}
			if (!gfeVersion.empty() && h.gfeVersion != gfeVersion) {
				h.gfeVersion = gfeVersion;
				changed = true;
			}
			if (h.isNvidiaServerSoftware != isNvidiaServerSoftware) {
				h.isNvidiaServerSoftware = isNvidiaServerSoftware;
				changed = true;
			}
			if (serverCodecModeSupport != 0 && h.serverCodecModeSupport != serverCodecModeSupport) {
				h.serverCodecModeSupport = serverCodecModeSupport;
				changed = true;
			}
			if (changed) {
				saveLocked();
			}
			return;
		}
	}
}

bool PluginConfig::setHostStreamAddress(const std::string &uuid, const std::string &manualAddress, uint16_t httpPort,
					bool lockManualAddress)
{
	std::vector<HostChangedCallback> listeners;
	bool found = false;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		for (auto &h : hosts_) {
			if (h.uuid == uuid) {
				h.manualAddress = manualAddress;
				h.lockManualAddress = !manualAddress.empty() && lockManualAddress;
				if (httpPort != 0) {
					h.httpPort = httpPort;
				}
				saveLocked();
				found = true;
				break;
			}
		}
		if (found) {
			listeners.reserve(hostListeners_.size());
			for (const auto &kv : hostListeners_) {
				listeners.push_back(kv.second);
			}
		}
	}
	if (found) {
		for (const auto &cb : listeners) {
			if (cb) {
				cb(uuid);
			}
		}
	}
	return found;
}

uint64_t PluginConfig::addHostChangedListener(HostChangedCallback cb)
{
	std::lock_guard<std::mutex> lock(mutex_);
	uint64_t id = nextHostListenerId_++;
	hostListeners_[id] = std::move(cb);
	return id;
}

void PluginConfig::removeHostChangedListener(uint64_t id)
{
	std::lock_guard<std::mutex> lock(mutex_);
	hostListeners_.erase(id);
}

} // namespace moonlight_obs
