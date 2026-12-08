/*
 * moonlight-obs - Moonlight OBS Sender (Linux Gaming PC Companion & Native Pairing App)
 * Copyright (C) 2026 Tulantro LLC (Paragon Tweaks)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "sunshine-api.hpp"

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace moonlight_sender {

namespace {

std::string toLowerCopy(std::string s)
{
	std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return s;
}

std::string trimCopy(std::string s)
{
	while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
		s.erase(s.begin());
	}
	while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
		s.pop_back();
	}
	return s;
}

std::string base64Encode(const std::string &in)
{
	static const char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string out;
	out.reserve(((in.size() + 2) / 3) * 4);
	size_t i = 0;
	while (i + 2 < in.size()) {
		uint32_t v = (static_cast<uint8_t>(in[i]) << 16) | (static_cast<uint8_t>(in[i + 1]) << 8) |
			     static_cast<uint8_t>(in[i + 2]);
		out.push_back(kTable[(v >> 18) & 63]);
		out.push_back(kTable[(v >> 12) & 63]);
		out.push_back(kTable[(v >> 6) & 63]);
		out.push_back(kTable[v & 63]);
		i += 3;
	}
	if (i < in.size()) {
		uint32_t v = static_cast<uint8_t>(in[i]) << 16;
		if (i + 1 < in.size())
			v |= static_cast<uint8_t>(in[i + 1]) << 8;
		out.push_back(kTable[(v >> 18) & 63]);
		out.push_back(kTable[(v >> 12) & 63]);
		out.push_back((i + 1 < in.size()) ? kTable[(v >> 6) & 63] : '=');
		out.push_back('=');
	}
	return out;
}

std::string generateRandomPassword(size_t length)
{
	static const char kChars[] = "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789";
	constexpr size_t kAlphabet = sizeof(kChars) - 1;
	constexpr unsigned kLimit = 256u - (256u % kAlphabet);

	int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		return {};
	}
	std::string out;
	out.reserve(length);
	uint8_t buf[64] = {};
	int rounds = 0;
	while (out.size() < length && ++rounds <= 64) {
		ssize_t n = read(fd, buf, sizeof(buf));
		if (n <= 0) {
			break;
		}
		for (ssize_t i = 0; i < n && out.size() < length; ++i) {
			if (buf[i] < kLimit) {
				out.push_back(kChars[buf[i] % kAlphabet]);
			}
		}
	}
	std::memset(buf, 0, sizeof(buf));
	close(fd);
	return out.size() == length ? out : std::string();
}

fs::path getHomeDir()
{
	const char *home = std::getenv("HOME");
	if (home && home[0] != '\0') {
		return fs::path(home);
	}
	return fs::path("/tmp");
}

fs::path getConfigBaseDir()
{
	const char *xdg = std::getenv("XDG_CONFIG_HOME");
	if (xdg && xdg[0] != '\0') {
		return fs::path(xdg);
	}
	return getHomeDir() / ".config";
}

fs::path getSenderConfigDir()
{
	return getConfigBaseDir() / "moonlight-obs";
}

fs::path getSunshineConfigDir()
{
	return getConfigBaseDir() / "sunshine";
}

fs::path getSenderCredsPath()
{
	return getSenderConfigDir() / "sender-creds.json";
}

fs::path getSenderSettingsPath()
{
	return getSenderConfigDir() / "sender-settings.json";
}

bool writeSecureFile(const fs::path &path, const std::string &content, mode_t mode)
{
	std::error_code ec;
	if (path.has_parent_path()) {
		fs::create_directories(path.parent_path(), ec);
	}
	// Refuse to follow symlinks; write atomically via temp sibling in the same directory
	fs::path tmpPath = path;
	tmpPath += ".tmp";
	unlink(tmpPath.c_str());

	int fd = open(tmpPath.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, mode);
	if (fd < 0) {
		return false;
	}
	fchmod(fd, mode);

	size_t off = 0;
	bool ok = true;
	while (off < content.size()) {
		ssize_t w = write(fd, content.data() + off, content.size() - off);
		if (w <= 0) {
			ok = false;
			break;
		}
		off += static_cast<size_t>(w);
	}
	fsync(fd);
	close(fd);

	if (!ok) {
		unlink(tmpPath.c_str());
		return false;
	}

	struct stat st = {};
	if (lstat(path.c_str(), &st) == 0 && S_ISLNK(st.st_mode)) {
		unlink(tmpPath.c_str());
		return false;
	}
	if (rename(tmpPath.c_str(), path.c_str()) != 0) {
		unlink(tmpPath.c_str());
		return false;
	}
	return true;
}

std::string readTextFile(const fs::path &path, size_t maxBytes = 1024 * 1024)
{
	int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) {
		return {};
	}
	struct stat st = {};
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
	    static_cast<size_t>(st.st_size) > maxBytes) {
		close(fd);
		return {};
	}
	std::string out(static_cast<size_t>(st.st_size), '\0');
	size_t off = 0;
	while (off < out.size()) {
		ssize_t n = read(fd, out.data() + off, out.size() - off);
		if (n <= 0) {
			break;
		}
		off += static_cast<size_t>(n);
	}
	out.resize(off);
	close(fd);
	return out;
}

std::string findExecutableInPath(const std::string &name)
{
	const std::vector<std::string> extraDirs = {"/usr/bin", "/usr/local/bin", "/bin", "/snap/bin"};
	std::vector<std::string> dirs;
	if (const char *pathEnv = std::getenv("PATH")) {
		std::istringstream iss(pathEnv);
		std::string d;
		while (std::getline(iss, d, ':')) {
			if (!d.empty()) {
				dirs.push_back(d);
			}
		}
	}
	for (const auto &d : extraDirs) {
		if (std::find(dirs.begin(), dirs.end(), d) == dirs.end()) {
			dirs.push_back(d);
		}
	}
	for (const auto &d : dirs) {
		fs::path p = fs::path(d) / name;
		if (access(p.c_str(), X_OK) == 0) {
			return p.string();
		}
	}
	return {};
}

// Safely executes a binary with explicit argv (never invokes /bin/sh) and captures stdout.
int runProcessCapture(const std::vector<std::string> &argv, std::string *outStdout = nullptr, int timeoutMs = 15000)
{
	if (argv.empty()) {
		return -1;
	}
	int pipefd[2] = {-1, -1};
	if (outStdout && pipe(pipefd) != 0) {
		return -1;
	}

	pid_t pid = fork();
	if (pid < 0) {
		if (pipefd[0] >= 0) {
			close(pipefd[0]);
			close(pipefd[1]);
		}
		return -1;
	}

	if (pid == 0) {
		if (outStdout) {
			close(pipefd[0]);
			dup2(pipefd[1], STDOUT_FILENO);
			close(pipefd[1]);
		} else {
			int devNull = open("/dev/null", O_WRONLY);
			if (devNull >= 0) {
				dup2(devNull, STDOUT_FILENO);
				close(devNull);
			}
		}
		int devNullErr = open("/dev/null", O_WRONLY);
		if (devNullErr >= 0) {
			dup2(devNullErr, STDERR_FILENO);
			close(devNullErr);
		}
		std::vector<char *> cargv;
		cargv.reserve(argv.size() + 1);
		for (const auto &a : argv) {
			cargv.push_back(const_cast<char *>(a.c_str()));
		}
		cargv.push_back(nullptr);
		execvp(cargv[0], cargv.data());
		_exit(127);
	}

	if (outStdout) {
		close(pipefd[1]);
		fcntl(pipefd[0], F_SETFL, O_NONBLOCK);
	}

	auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
	int status = 0;
	bool exited = false;
	char buf[1024];

	while (std::chrono::steady_clock::now() < deadline) {
		if (outStdout) {
			for (;;) {
				ssize_t n = read(pipefd[0], buf, sizeof(buf));
				if (n > 0) {
					outStdout->append(buf, static_cast<size_t>(n));
				} else {
					break;
				}
			}
		}
		pid_t w = waitpid(pid, &status, WNOHANG);
		if (w == pid) {
			exited = true;
			break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}

	if (!exited) {
		kill(pid, SIGTERM);
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		if (waitpid(pid, &status, WNOHANG) != pid) {
			kill(pid, SIGKILL);
			waitpid(pid, &status, 0);
		}
	}

	if (outStdout) {
		for (;;) {
			ssize_t n = read(pipefd[0], buf, sizeof(buf));
			if (n > 0) {
				outStdout->append(buf, static_cast<size_t>(n));
			} else {
				break;
			}
		}
		close(pipefd[0]);
	}

	if (!exited) {
		return -1;
	}
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

bool spawnDetached(const std::vector<std::string> &argv)
{
	if (argv.empty()) {
		return false;
	}
	pid_t pid = fork();
	if (pid < 0) {
		return false;
	}
	if (pid == 0) {
		setsid();
		int devNull = open("/dev/null", O_RDWR);
		if (devNull >= 0) {
			dup2(devNull, STDIN_FILENO);
			dup2(devNull, STDOUT_FILENO);
			dup2(devNull, STDERR_FILENO);
			close(devNull);
		}
		std::vector<char *> cargv;
		cargv.reserve(argv.size() + 1);
		for (const auto &a : argv) {
			cargv.push_back(const_cast<char *>(a.c_str()));
		}
		cargv.push_back(nullptr);
		execvp(cargv[0], cargv.data());
		_exit(127);
	}
	return true;
}

// --- Process & Loopback Listener Verification (matches Windows Sender security invariant) ---

bool isPidSunshine(pid_t pid)
{
	std::string pidStr = std::to_string(pid);
	char exeBuf[512] = {};
	ssize_t len = readlink(("/proc/" + pidStr + "/exe").c_str(), exeBuf, sizeof(exeBuf) - 1);
	if (len > 0) {
		exeBuf[len] = '\0';
		std::string exePath(exeBuf);
		// Handle "(deleted)" suffix after package upgrades
		size_t sp = exePath.find(" (deleted)");
		if (sp != std::string::npos) {
			exePath.resize(sp);
		}
		std::string base = toLowerCopy(fs::path(exePath).filename().string());
		if (base == "sunshine" || base.rfind("sunshine-", 0) == 0) {
			return true;
		}
	}
	std::ifstream commFile("/proc/" + pidStr + "/comm");
	std::string comm;
	if (std::getline(commFile, comm)) {
		comm = toLowerCopy(trimCopy(comm));
		if (comm == "sunshine") {
			return true;
		}
	}
	return false;
}

std::vector<pid_t> findRunningSunshinePids()
{
	std::vector<pid_t> pids;
	DIR *dir = opendir("/proc");
	if (!dir) {
		return pids;
	}
	while (struct dirent *ent = readdir(dir)) {
		if (!ent->d_name[0] || !std::isdigit(static_cast<unsigned char>(ent->d_name[0]))) {
			continue;
		}
		pid_t pid = static_cast<pid_t>(std::strtol(ent->d_name, nullptr, 10));
		if (pid > 0 && isPidSunshine(pid)) {
			pids.push_back(pid);
		}
	}
	closedir(dir);
	return pids;
}

void collectListeningInodesFromProcTcp(const char *procPath, uint16_t targetPort, std::set<std::string> &outInodes)
{
	std::ifstream in(procPath);
	if (!in.is_open()) {
		return;
	}
	std::string line;
	std::getline(in, line); // skip header
	while (std::getline(in, line)) {
		std::istringstream iss(line);
		std::string sl, localAddr, remAddr, st, txrx, trtm, retrnsmt, uid, timeout, inode;
		if (!(iss >> sl >> localAddr >> remAddr >> st >> txrx >> trtm >> retrnsmt >> uid >> timeout >> inode)) {
			continue;
		}
		// 0A = TCP_LISTEN
		if (st != "0A") {
			continue;
		}
		size_t colon = localAddr.rfind(':');
		if (colon == std::string::npos) {
			continue;
		}
		unsigned long portVal = std::strtoul(localAddr.substr(colon + 1).c_str(), nullptr, 16);
		if (portVal == targetPort && !inode.empty() && inode != "0") {
			outInodes.insert(inode);
		}
	}
}

bool verifyLoopbackListenerIsSunshine(uint16_t port, std::string &outError)
{
	std::set<std::string> inodes;
	collectListeningInodesFromProcTcp("/proc/net/tcp", port, inodes);
	collectListeningInodesFromProcTcp("/proc/net/tcp6", port, inodes);
	if (inodes.empty()) {
		outError = "Local Sunshine is not listening yet.";
		return false;
	}

	std::set<std::string> matchedInodes;
	std::vector<pid_t> ownerPids;

	DIR *procDir = opendir("/proc");
	if (!procDir) {
		outError = "Could not inspect /proc to verify Sunshine listener.";
		return false;
	}
	while (struct dirent *ent = readdir(procDir)) {
		if (!ent->d_name[0] || !std::isdigit(static_cast<unsigned char>(ent->d_name[0]))) {
			continue;
		}
		pid_t pid = static_cast<pid_t>(std::strtol(ent->d_name, nullptr, 10));
		if (pid <= 0) {
			continue;
		}
		std::string fdDirPath = std::string("/proc/") + ent->d_name + "/fd";
		DIR *fdDir = opendir(fdDirPath.c_str());
		if (!fdDir) {
			continue;
		}
		bool pidOwnsTarget = false;
		while (struct dirent *fent = readdir(fdDir)) {
			if (fent->d_name[0] == '.') {
				continue;
			}
			char linkBuf[128] = {};
			std::string fullFd = fdDirPath + "/" + fent->d_name;
			ssize_t n = readlink(fullFd.c_str(), linkBuf, sizeof(linkBuf) - 1);
			if (n > 8 && std::strncmp(linkBuf, "socket:[", 8) == 0) {
				linkBuf[n] = '\0';
				std::string ino(linkBuf + 8);
				if (!ino.empty() && ino.back() == ']') {
					ino.pop_back();
				}
				if (inodes.count(ino)) {
					matchedInodes.insert(ino);
					pidOwnsTarget = true;
				}
			}
		}
		closedir(fdDir);
		if (pidOwnsTarget) {
			ownerPids.push_back(pid);
		}
	}
	closedir(procDir);

	if (ownerPids.empty()) {
		// If Sunshine runs as root (e.g. system systemd unit), our non-root user cannot read /proc/<root-pid>/fd,
		// so verify that a real sunshine process is running and no other accessible user process owns the socket.
		if (!findRunningSunshinePids().empty()) {
			return true;
		}
		outError = "Could not verify listener ownership on port " + std::to_string(port) + ".";
		return false;
	}

	for (pid_t pid : ownerPids) {
		if (!isPidSunshine(pid)) {
			outError = "Another program is listening on Sunshine's web port " + std::to_string(port) +
				   "; refusing to send your Sunshine login to it.";
			return false;
		}
	}
	return true;
}

// --- Loopback HTTPS via libcurl ---

struct LoopbackHttpResp {
	bool connected = false;
	bool listenerRejected = false;
	int statusCode = 0;
	std::string body;
	std::string error;
};

size_t curlWriteBody(char *ptr, size_t size, size_t nmemb, void *userdata)
{
	auto *out = static_cast<std::string *>(userdata);
	size_t bytes = size * nmemb;
	if (out->size() + bytes > (2u * 1024u * 1024u)) {
		return 0;
	}
	out->append(ptr, bytes);
	return bytes;
}

LoopbackHttpResp loopbackRequest(const char *method, const char *path, const SunshineCredentials &creds,
				 const std::string &jsonBody, uint16_t port, int timeoutMs = 4000)
{
	static std::once_flag s_curlInit;
	std::call_once(s_curlInit, []() { curl_global_init(CURL_GLOBAL_DEFAULT); });

	LoopbackHttpResp resp;
	if (creds.valid()) {
		std::string listenerErr;
		if (!verifyLoopbackListenerIsSunshine(port, listenerErr)) {
			resp.error = listenerErr;
			resp.listenerRejected = (listenerErr.find("Another program") != std::string::npos);
			return resp;
		}
	}

	CURL *curl = curl_easy_init();
	if (!curl) {
		resp.error = "curl_easy_init failed";
		return resp;
	}

	std::string url = "https://127.0.0.1:" + std::to_string(port) + path;
	struct curl_slist *headers = nullptr;
	headers = curl_slist_append(headers, "Accept: application/json");
	std::string originHdr = "Origin: https://localhost:" + std::to_string(port);
	std::string refererHdr = "Referer: https://localhost:" + std::to_string(port) + "/pin";
	headers = curl_slist_append(headers, originHdr.c_str());
	headers = curl_slist_append(headers, refererHdr.c_str());
	if (!jsonBody.empty()) {
		headers = curl_slist_append(headers, "Content-Type: application/json");
	}
	if (creds.valid()) {
		std::string authHdr = "Authorization: Basic " + base64Encode(creds.username + ":" + creds.password);
		headers = curl_slist_append(headers, authHdr.c_str());
	}

	curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
	curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
	curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, method);
	curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, static_cast<long>(timeoutMs));
	curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(timeoutMs));
	// Sunshine serves a local self-signed cert on 127.0.0.1:47990; listener PID was already verified above.
	curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
	curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
	curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
	curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteBody);
	curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp.body);

	if (!jsonBody.empty() || std::strcmp(method, "POST") == 0) {
		curl_easy_setopt(curl, CURLOPT_POSTFIELDS, jsonBody.data());
		curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(jsonBody.size()));
	}

	CURLcode rc = curl_easy_perform(curl);
	if (rc == CURLE_OK) {
		long code = 0;
		curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
		resp.connected = true;
		resp.statusCode = static_cast<int>(code);
	} else {
		resp.error = std::string("Local Sunshine not responding (") + curl_easy_strerror(rc) + ")";
	}

	curl_slist_free_all(headers);
	curl_easy_cleanup(curl);
	return resp;
}

void parsePendingPairingsJson(const std::string &body, std::vector<PendingPairing> &outPairings)
{
	outPairings.clear();
	try {
		json j = json::parse(body);
		if (j.contains("pairings") && j["pairings"].is_array()) {
			for (const auto &p : j["pairings"]) {
				PendingPairing pp;
				pp.id = p.value("id", "");
				pp.name = p.value("name", "");
				pp.address = p.value("address", "");
				if (!pp.id.empty()) {
					outPairings.push_back(std::move(pp));
				}
			}
		}
	} catch (...) {
	}
}

GpuTier classifyGpuTier(GpuVendor vendor, const std::string &name)
{
	std::string low = toLowerCopy(name);
	if (vendor == GpuVendor::Nvidia) {
		if (low.find("5090") != std::string::npos || low.find("5080") != std::string::npos ||
		    low.find("5070") != std::string::npos || low.find("4090") != std::string::npos ||
		    low.find("4080") != std::string::npos || low.find("4070 ti") != std::string::npos) {
			return GpuTier::ModernHighEnd;
		}
	} else if (vendor == GpuVendor::Amd) {
		if (low.find("7900") != std::string::npos || low.find("7800") != std::string::npos ||
		    low.find("9070") != std::string::npos) {
			return GpuTier::ModernHighEnd;
		}
	}
	return GpuTier::OlderOrSingleEnc;
}

std::string resolveNvidiaPresetNumber(const std::string &presetId)
{
	std::string p = toLowerCopy(presetId);
	if (p == "p1" || p == "1")
		return "1";
	if (p == "p2" || p == "2")
		return "2";
	if (p == "p3" || p == "3")
		return "3";
	if (p == "p4" || p == "4")
		return "4";
	if (p == "p5" || p == "5")
		return "5";
	if (p == "p6" || p == "6")
		return "6";
	return "7";
}

std::string resolveVaapiQuality(const std::string &presetId)
{
	std::string p = toLowerCopy(presetId);
	if (p == "speed")
		return "speed";
	if (p == "balanced")
		return "balanced";
	return "quality";
}

std::map<std::string, std::string> buildOptimalSunshineConfigMap(const GpuInfo &gpu, const std::string &presetId)
{
	std::map<std::string, std::string> cfg;
	cfg["adapter_name"] = "";
	cfg["capture"] = "";
	cfg["controller"] = "disabled";
	cfg["keyboard"] = "disabled";
	cfg["mouse"] = "disabled";
	cfg["upnp"] = "disabled";
	cfg["origin_pin_allowed"] = "pc";
	cfg["fec_percentage"] = "20";
	cfg["av1_mode"] = "0";
	cfg["hevc_mode"] = "0";

	if (gpu.vendor == GpuVendor::Nvidia) {
		cfg["encoder"] = "nvenc";
		std::string num = resolveNvidiaPresetNumber(presetId);
		cfg["nvenc_preset"] = num;
		cfg["nvenc_twopass"] = (num == "1" || num == "2") ? "disabled" : "quarter_res";
		cfg["nvenc_spatial_aq"] = "disabled";
		cfg["nvenc_latency_over_power"] = "enabled";
		cfg["nvenc_vbv_increase"] = "10";
	} else if (gpu.vendor == GpuVendor::Amd || gpu.vendor == GpuVendor::Intel) {
		cfg["encoder"] = "vaapi";
		cfg["vaapi_strict_rc_buffer"] = "disabled";
		(void)resolveVaapiQuality(presetId);
	} else {
		cfg["encoder"] = "";
	}
	return cfg;
}

bool writeConfigMapToSunshineConf(const fs::path &confPath, const std::map<std::string, std::string> &updates,
				  bool overwriteExisting)
{
	std::string existing = readTextFile(confPath, 4 << 20);
	std::vector<std::string> lines;
	std::vector<bool> keepLine;
	std::map<std::string, std::vector<size_t>> keyLineIndices;
	{
		std::istringstream in(existing);
		std::string line;
		while (std::getline(in, line)) {
			if (!line.empty() && line.back() == '\r') {
				line.pop_back();
			}
			size_t idx = lines.size();
			lines.push_back(line);
			keepLine.push_back(true);
			size_t eq = line.find('=');
			if (eq != std::string::npos) {
				std::string k = trimCopy(line.substr(0, eq));
				if (!k.empty() && k.front() != '#') {
					keyLineIndices[toLowerCopy(k)].push_back(idx);
				}
			}
		}
	}

	for (const auto &kv : updates) {
		std::string keyLow = toLowerCopy(kv.first);
		auto it = keyLineIndices.find(keyLow);
		if (kv.second.empty()) {
			if (it != keyLineIndices.end() && overwriteExisting) {
				for (size_t idx : it->second) {
					keepLine[idx] = false;
				}
			}
			continue;
		}
		std::string formatted = kv.first + " = " + kv.second;
		if (it != keyLineIndices.end()) {
			if (overwriteExisting) {
				lines[it->second.back()] = formatted;
				for (size_t i = 0; i + 1 < it->second.size(); ++i) {
					keepLine[it->second[i]] = false;
				}
			}
		} else {
			lines.push_back(formatted);
			keepLine.push_back(true);
		}
	}

	std::string text;
	for (size_t i = 0; i < lines.size(); ++i) {
		if (!keepLine[i]) {
			continue;
		}
		text += lines[i];
		text += "\n";
	}
	return writeSecureFile(confPath, text, 0600);
}

std::string queryLspciName(uint32_t vendorId, uint32_t deviceId)
{
	std::string lspci = findExecutableInPath("lspci");
	if (lspci.empty()) {
		return {};
	}
	char spec[32] = {};
	std::snprintf(spec, sizeof(spec), "%04x:%04x", vendorId, deviceId);
	std::string out;
	if (runProcessCapture({lspci, "-d", spec, "-mm"}, &out, 2000) != 0 || out.empty()) {
		return {};
	}
	// Format: slot "class" "vendor" "device" ...
	std::vector<std::string> fields;
	bool inQuote = false;
	std::string cur;
	for (char c : out) {
		if (c == '\n') {
			break;
		}
		if (c == '"') {
			inQuote = !inQuote;
			if (!inQuote) {
				fields.push_back(cur);
				cur.clear();
			}
		} else if (inQuote) {
			cur.push_back(c);
		}
	}
	if (fields.size() >= 3) {
		std::string dev = fields[2];
		// Extract bracketed marketing name like "NVIDIA ... [GeForce RTX 4090]" if present
		size_t lb = dev.find('[');
		size_t rb = dev.rfind(']');
		if (lb != std::string::npos && rb != std::string::npos && rb > lb + 1) {
			std::string shortName = dev.substr(lb + 1, rb - lb - 1);
			if (vendorId == 0x10de && toLowerCopy(shortName).find("nvidia") == std::string::npos) {
				return "NVIDIA " + shortName;
			}
			if (vendorId == 0x1002 && toLowerCopy(shortName).find("amd") == std::string::npos) {
				return "AMD " + shortName;
			}
			return shortName;
		}
		return dev;
	}
	return {};
}

bool isSystemdUserUnitAvailable()
{
	std::string systemctl = findExecutableInPath("systemctl");
	if (systemctl.empty()) {
		return false;
	}
	std::string out;
	int rc = runProcessCapture({systemctl, "--user", "list-unit-files", "sunshine.service"}, &out, 3000);
	return rc == 0 && out.find("sunshine.service") != std::string::npos;
}

} // namespace

GpuInfo SunshineApi::detectHardware()
{
	GpuInfo info;
	bool isWifi = false;
	getPrimaryLanIp(&isWifi);
	info.primaryIsWifi = isWifi;

	int bestRank = -1;
	std::error_code ec;
	if (fs::exists("/sys/class/drm", ec)) {
		for (const auto &entry : fs::directory_iterator("/sys/class/drm", ec)) {
			std::string name = entry.path().filename().string();
			if (name.rfind("card", 0) != 0 || name.find('-') != std::string::npos) {
				continue;
			}
			fs::path devDir = entry.path() / "device";
			std::string vStr = trimCopy(readTextFile(devDir / "vendor", 64));
			std::string dStr = trimCopy(readTextFile(devDir / "device", 64));
			if (vStr.empty() || dStr.empty()) {
				continue;
			}
			uint32_t vid = static_cast<uint32_t>(std::strtoul(vStr.c_str(), nullptr, 0));
			uint32_t did = static_cast<uint32_t>(std::strtoul(dStr.c_str(), nullptr, 0));

			GpuVendor vendor = GpuVendor::Unknown;
			int rank = 1;
			if (vid == 0x10de) {
				vendor = GpuVendor::Nvidia;
				rank = 30;
			} else if (vid == 0x1002) {
				vendor = GpuVendor::Amd;
				rank = 25;
			} else if (vid == 0x8086) {
				vendor = GpuVendor::Intel;
				rank = 15;
			}
			if (rank > bestRank) {
				bestRank = rank;
				info.vendor = vendor;
				info.vendorId = vid;
				info.deviceId = did;
				std::string friendly = queryLspciName(vid, did);
				if (friendly.empty()) {
					char hexBuf[64] = {};
					const char *vLabel = (vendor == GpuVendor::Nvidia)  ? "NVIDIA GPU"
							     : (vendor == GpuVendor::Amd)   ? "AMD Radeon GPU"
							     : (vendor == GpuVendor::Intel) ? "Intel GPU"
											    : "Linux Graphics Adapter";
					std::snprintf(hexBuf, sizeof(hexBuf), "%s (%04X:%04X)", vLabel, vid, did);
					friendly = hexBuf;
				}
				info.name = friendly;
				info.tier = classifyGpuTier(vendor, info.name);
				char fp[256] = {};
				std::snprintf(fp, sizeof(fp), "%04X:%04X:%s", vid, did, info.name.c_str());
				info.fingerprint = fp;
			}
		}
	}

	if (info.fingerprint.empty()) {
		info.name = "Linux Graphics Adapter";
		info.fingerprint = "0000:0000:Linux";
	}
	return info;
}

std::vector<EncoderPresetOption> SunshineApi::availablePresetsForGpu(const GpuInfo &gpu)
{
	if (gpu.vendor == GpuVendor::Nvidia) {
		return {
			{"auto", "Auto (Recommended - NVENC P7 Slowest)",
			 "Uses NVENC P7 with Quarter-Res 2-Pass and Spatial AQ off (0% gaming FPS impact)"},
			{"p7", "P7 - Slowest (Best Quality)", "Sharpest NVENC hardware preset; 0% 3D shader impact"},
			{"p6", "P6 - Slower", "Near-P7 sharpness with slightly faster encode times"},
			{"p5", "P5 - Slow", "Great balance for high-refresh 1440p120+ streams"},
			{"p4", "P4 - Medium", "Balanced speed and quality for 4K60+ streaming"},
			{"p3", "P3 - Fast", "Lower encode latency for very high frame rates"},
			{"p2", "P2 - Faster", "Minimal encoder latency with single-pass encode"},
			{"p1", "P1 - Fastest (Lowest Latency)", "Fastest NVENC hardware preset"},
		};
	}
	if (gpu.vendor == GpuVendor::Amd || gpu.vendor == GpuVendor::Intel) {
		return {
			{"auto", "Auto (Recommended - VA-API Hardware)",
			 "Uses Linux VA-API hardware encoder for low-latency dual-PC streaming"},
			{"quality", "Quality", "Highest visual fidelity on VA-API hardware encoder"},
			{"balanced", "Balanced", "Balanced quality and speed for high-refresh streams"},
			{"speed", "Speed (Lowest Latency)", "Fastest VA-API encode latency"},
		};
	}
	return {
		{"auto", "Auto (Sunshine Hardware Default)",
		 "Lets Sunshine automatically select the best available hardware encoder"},
	};
}

std::string SunshineApi::describeOptimalPreset(const GpuInfo &gpu, const std::string &presetId)
{
	if (gpu.vendor == GpuVendor::Nvidia) {
		return "NVENC P" + resolveNvidiaPresetNumber(presetId);
	}
	if (gpu.vendor == GpuVendor::Amd || gpu.vendor == GpuVendor::Intel) {
		return "VA-API (" + resolveVaapiQuality(presetId) + ")";
	}
	return "Auto";
}

std::wstring SunshineApi::findSunshineInstallDir()
{
	std::string bin = findExecutableInPath("sunshine");
	if (bin.empty()) {
		return {};
	}
	std::string dir = fs::path(bin).parent_path().string();
	return std::wstring(dir.begin(), dir.end());
}

SunshineServiceState SunshineApi::queryServiceState()
{
	std::string bin = findExecutableInPath("sunshine");
	if (bin.empty()) {
		return SunshineServiceState::NotInstalled;
	}
	if (!findRunningSunshinePids().empty()) {
		return SunshineServiceState::Running;
	}
	if (isSystemdUserUnitAvailable()) {
		std::string out;
		runProcessCapture({findExecutableInPath("systemctl"), "--user", "is-active", "sunshine"}, &out, 2000);
		std::string st = trimCopy(out);
		if (st == "active") {
			return SunshineServiceState::Running;
		}
		if (st == "activating") {
			return SunshineServiceState::Starting;
		}
	}
	return SunshineServiceState::Stopped;
}

bool SunshineApi::startOrRestartService(bool restartIfRunning, std::string &outError)
{
	std::string bin = findExecutableInPath("sunshine");
	if (bin.empty()) {
		outError = "Sunshine is not installed on this PC.";
		return false;
	}

	if (isSystemdUserUnitAvailable()) {
		std::string systemctl = findExecutableInPath("systemctl");
		const char *verb = restartIfRunning ? "restart" : "start";
		int rc = runProcessCapture({systemctl, "--user", verb, "sunshine"}, nullptr, 10000);
		if (rc == 0) {
			return true;
		}
	}

	auto pids = findRunningSunshinePids();
	if (!pids.empty()) {
		if (!restartIfRunning) {
			return true;
		}
		for (pid_t pid : pids) {
			kill(pid, SIGTERM);
		}
		for (int i = 0; i < 20; ++i) {
			std::this_thread::sleep_for(std::chrono::milliseconds(150));
			if (findRunningSunshinePids().empty()) {
				break;
			}
		}
	}

	if (!spawnDetached({bin})) {
		outError = "Failed to launch Sunshine process.";
		return false;
	}
	std::this_thread::sleep_for(std::chrono::milliseconds(600));
	return true;
}

std::string SunshineApi::getPrimaryLanIp(bool *outIsWifi)
{
	if (outIsWifi) {
		*outIsWifi = false;
	}
	struct ifaddrs *ifap = nullptr;
	if (getifaddrs(&ifap) != 0 || !ifap) {
		return {};
	}

	std::string bestIp;
	bool bestWifi = false;
	int bestScore = -1;

	for (struct ifaddrs *ifa = ifap; ifa != nullptr; ifa = ifa->ifa_next) {
		if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET || !ifa->ifa_name) {
			continue;
		}
		if (!(ifa->ifa_flags & IFF_UP) || (ifa->ifa_flags & IFF_LOOPBACK)) {
			continue;
		}
		std::string ifName = toLowerCopy(ifa->ifa_name);
		if (ifName.rfind("docker", 0) == 0 || ifName.rfind("veth", 0) == 0 || ifName.rfind("br-", 0) == 0 ||
		    ifName.rfind("virbr", 0) == 0 || ifName.rfind("tun", 0) == 0 || ifName.rfind("tap", 0) == 0 ||
		    ifName.rfind("wg", 0) == 0 || ifName.rfind("tailscale", 0) == 0 || ifName.rfind("zt", 0) == 0) {
			continue;
		}

		char ipBuf[INET_ADDRSTRLEN] = {};
		const auto *sin = reinterpret_cast<const struct sockaddr_in *>(ifa->ifa_addr);
		if (!inet_ntop(AF_INET, &sin->sin_addr, ipBuf, sizeof(ipBuf))) {
			continue;
		}
		std::string ip(ipBuf);
		uint32_t v = ntohl(sin->sin_addr.s_addr);
		uint8_t b0 = static_cast<uint8_t>(v >> 24);
		uint8_t b1 = static_cast<uint8_t>((v >> 16) & 0xFF);

		bool isPrivate = (b0 == 192 && b1 == 168) || (b0 == 10) || (b0 == 172 && b1 >= 16 && b1 <= 31);
		bool isLinkLocal = (b0 == 169 && b1 == 254);
		if (!isPrivate && !isLinkLocal) {
			continue;
		}

		std::error_code ec;
		bool isWifi = fs::exists(fs::path("/sys/class/net") / ifa->ifa_name / "wireless", ec) ||
			      ifName.rfind("wl", 0) == 0;
		int score = (isPrivate ? 100 : 10) + (isWifi ? 0 : 20);
		if (score > bestScore) {
			bestScore = score;
			bestIp = ip;
			bestWifi = isWifi;
		}
	}

	freeifaddrs(ifap);
	if (outIsWifi) {
		*outIsWifi = bestWifi;
	}
	return bestIp;
}

std::string SunshineApi::getComputerNameUtf8()
{
	char buf[256] = {};
	if (gethostname(buf, sizeof(buf) - 1) == 0 && buf[0] != '\0') {
		return std::string(buf);
	}
	return "Linux Gaming PC";
}

SenderSettings SunshineApi::loadSettings()
{
	SenderSettings s;
	std::string raw = readTextFile(getSenderSettingsPath(), 64 * 1024);
	if (raw.empty()) {
		return s;
	}
	try {
		json j = json::parse(raw);
		s.autoOptimize = j.value("autoOptimize", true);
		s.encoderPreset = j.value("encoderPreset", "auto");
		s.lastOptimizedGpuFingerprint = j.value("lastOptimizedGpuFingerprint", "");
	} catch (...) {
	}
	return s;
}

bool SunshineApi::saveSettings(const SenderSettings &settings)
{
	json j = {
		{"autoOptimize", settings.autoOptimize},
		{"encoderPreset", settings.encoderPreset},
		{"lastOptimizedGpuFingerprint", settings.lastOptimizedGpuFingerprint},
	};
	return writeSecureFile(getSenderSettingsPath(), j.dump(2), 0600);
}

bool SunshineApi::setAutoTuneStartupEntry(bool enable)
{
	fs::path autostartDir = getConfigBaseDir() / "autostart";
	fs::path desktopFile = autostartDir / "moonlight-obs-autotune.desktop";
	std::error_code ec;
	if (!enable) {
		fs::remove(desktopFile, ec);
		return true;
	}
	char selfBuf[1024] = {};
	ssize_t n = readlink("/proc/self/exe", selfBuf, sizeof(selfBuf) - 1);
	std::string selfPath = (n > 0) ? std::string(selfBuf, static_cast<size_t>(n)) : "moonlight-obs-sender";
	std::string content = "[Desktop Entry]\n"
			      "Type=Application\n"
			      "Name=Moonlight OBS Auto-Tune\n"
			      "Exec=\"" +
			      selfPath +
			      "\" --auto-tune\n"
			      "X-GNOME-Autostart-enabled=true\n"
			      "NoDisplay=true\n";
	return writeSecureFile(desktopFile, content, 0644);
}

bool SunshineApi::loadCredentials(SunshineCredentials &outCreds)
{
	outCreds = SunshineCredentials{};
	std::string raw = readTextFile(getSenderCredsPath(), 16 * 1024);
	if (raw.empty()) {
		return false;
	}
	try {
		json j = json::parse(raw);
		outCreds.username = j.value("username", "");
		outCreds.password = j.value("password", "");
		return outCreds.valid();
	} catch (...) {
		return false;
	}
}

bool SunshineApi::saveCredentials(const SunshineCredentials &creds, bool /*preferMachineScope*/, std::string &outError)
{
	if (!creds.valid()) {
		outError = "Credentials cannot be empty.";
		return false;
	}
	json j = {{"username", creds.username}, {"password", creds.password}};
	if (!writeSecureFile(getSenderCredsPath(), j.dump(2), 0600)) {
		outError = "Failed to save Sunshine credentials.";
		return false;
	}
	return true;
}

void SunshineApi::clearLocalSenderData()
{
	std::error_code ec;
	fs::remove(getSenderCredsPath(), ec);
}

bool SunshineApi::applyOptimalSettings(const SunshineCredentials &creds, const GpuInfo &gpu,
				       const std::string &presetId, bool preferLiveApi, std::string &outSummary,
				       std::string &outError, uint16_t webPort)
{
	auto cfgMap = buildOptimalSunshineConfigMap(gpu, presetId);
	bool appliedLive = false;

	if (preferLiveApi && creds.valid()) {
		json payload = json::object();
		for (const auto &kv : cfgMap) {
			payload[kv.first] = kv.second;
		}
		auto resp = loopbackRequest("POST", "/api/config", creds, payload.dump(), webPort, 5000);
		if (resp.connected && resp.statusCode == 200) {
			appliedLive = true;
			loopbackRequest("POST", "/api/restart", creds, "{}", webPort, 4000);
		}
	}

	if (!appliedLive) {
		fs::path confPath = getSunshineConfigDir() / "sunshine.conf";
		if (!writeConfigMapToSunshineConf(confPath, cfgMap, true)) {
			outError = "Could not write " + confPath.string();
			return false;
		}
		std::string svcErr;
		startOrRestartService(true, svcErr);
	}

	SenderSettings s = loadSettings();
	s.encoderPreset = presetId.empty() ? "auto" : presetId;
	s.lastOptimizedGpuFingerprint = gpu.fingerprint;
	saveSettings(s);

	outSummary = "Optimized for " + gpu.name + " (" + describeOptimalPreset(gpu, presetId) + ").";
	return true;
}

bool SunshineApi::setupSunshineForDualPc(std::string &outLog)
{
	std::string bin = findExecutableInPath("sunshine");
	if (bin.empty()) {
		outLog = "Sunshine is not installed.";
		return false;
	}

	GpuInfo gpu = detectHardware();
	fs::path confDir = getSunshineConfigDir();
	std::error_code ec;
	fs::create_directories(confDir, ec);

	fs::path statePath = confDir / "sunshine_state.json";
	bool hadExistingState = fs::exists(statePath, ec) && fs::file_size(statePath, ec) > 20;

	auto cfgMap = buildOptimalSunshineConfigMap(gpu, "auto");
	writeConfigMapToSunshineConf(confDir / "sunshine.conf", cfgMap, !hadExistingState);

	if (!hadExistingState) {
		SunshineCredentials creds;
		creds.username = "moonlight";
		creds.password = generateRandomPassword(20);
		if (!creds.valid()) {
			outLog = "Secure random password generation failed.";
			return false;
		}
		int rc = runProcessCapture({bin, "--creds", creds.username, creds.password}, nullptr, 10000);
		if (rc == 0) {
			std::string saveErr;
			saveCredentials(creds, false, saveErr);
		}
	}

	SenderSettings s = loadSettings();
	s.lastOptimizedGpuFingerprint = gpu.fingerprint;
	saveSettings(s);
	setAutoTuneStartupEntry(s.autoOptimize);

	std::string svcErr;
	startOrRestartService(true, svcErr);
	outLog = "Configured Sunshine for " + gpu.name + ".";
	return true;
}

bool SunshineApi::resetSunshineLoginAndConfig(std::string &outLog)
{
	std::string bin = findExecutableInPath("sunshine");
	if (bin.empty()) {
		outLog = "Sunshine is not installed.";
		return false;
	}

	// Stop Sunshine first so state files are not overwritten on shutdown
	if (isSystemdUserUnitAvailable()) {
		runProcessCapture({findExecutableInPath("systemctl"), "--user", "stop", "sunshine"}, nullptr, 8000);
	}
	for (pid_t pid : findRunningSunshinePids()) {
		kill(pid, SIGTERM);
	}
	std::this_thread::sleep_for(std::chrono::milliseconds(500));

	fs::path confDir = getSunshineConfigDir();
	std::error_code ec;
	fs::remove(confDir / "sunshine_state.json", ec);
	fs::remove(confDir / "sunshine.conf", ec);
	clearLocalSenderData();

	bool ok = setupSunshineForDualPc(outLog);
	if (ok) {
		outLog = "Sunshine reset complete. Ready to pair with OBS.";
	}
	return ok;
}

bool SunshineApi::uninstallProgramDataCleanup()
{
	clearLocalSenderData();
	std::error_code ec;
	fs::remove(getSenderSettingsPath(), ec);
	setAutoTuneStartupEntry(false);
	return true;
}

bool SunshineApi::runSilentAutoTuneIfNeeded(std::string &outLog)
{
	SenderSettings s = loadSettings();
	if (!s.autoOptimize) {
		outLog = "Auto-optimize disabled.";
		return true;
	}
	GpuInfo gpu = detectHardware();
	if (s.lastOptimizedGpuFingerprint == gpu.fingerprint) {
		outLog = "GPU unchanged.";
		return true;
	}
	SunshineCredentials creds;
	loadCredentials(creds);
	std::string summary, err;
	bool ok = applyOptimalSettings(creds, gpu, s.encoderPreset, true, summary, err);
	outLog = ok ? summary : err;
	return ok;
}

ApiPollResult SunshineApi::pollStatus(const SunshineCredentials &creds, uint16_t webPort)
{
	ApiPollResult res;
	auto clientsResp = loopbackRequest("GET", "/api/clients/list", creds, "", webPort, 3000);
	if (!clientsResp.connected) {
		res.reachable = false;
		res.errorMessage = clientsResp.error;
		return res;
	}
	res.reachable = true;
	if (clientsResp.statusCode == 401 || clientsResp.statusCode == 403) {
		res.authRequired = true;
		return res;
	}
	if (clientsResp.statusCode == 200) {
		try {
			json j = json::parse(clientsResp.body);
			const json *arr = nullptr;
			if (j.contains("named_certs") && j["named_certs"].is_array()) {
				arr = &j["named_certs"];
			} else if (j.is_array()) {
				arr = &j;
			}
			if (arr) {
				for (const auto &c : *arr) {
					PairedClient pc;
					pc.uuid = c.value("uuid", "");
					pc.name = c.value("name", "");
					if (!pc.uuid.empty()) {
						res.pairedClients.push_back(std::move(pc));
					}
				}
			}
		} catch (...) {
		}
	}

	auto pinResp = loopbackRequest("GET", "/api/pin", creds, "", webPort, 3000);
	if (pinResp.connected && pinResp.statusCode == 200) {
		parsePendingPairingsJson(pinResp.body, res.pendingPairings);
	} else if (pinResp.connected && (pinResp.statusCode == 401 || pinResp.statusCode == 403)) {
		res.authRequired = true;
	}
	return res;
}

bool SunshineApi::getPendingPairings(const SunshineCredentials &creds, std::vector<PendingPairing> &outPairings,
				     bool &outAuthRequired, std::string &outError, uint16_t webPort)
{
	outPairings.clear();
	outAuthRequired = false;
	auto resp = loopbackRequest("GET", "/api/pin", creds, "", webPort, 3000);
	if (!resp.connected) {
		outError = resp.error;
		return false;
	}
	if (resp.statusCode == 401 || resp.statusCode == 403) {
		outAuthRequired = true;
		outError = "Sunshine login required.";
		return false;
	}
	if (resp.statusCode != 200) {
		outError = "Sunshine returned HTTP " + std::to_string(resp.statusCode);
		return false;
	}
	parsePendingPairingsJson(resp.body, outPairings);
	return true;
}

bool SunshineApi::submitPin(const SunshineCredentials &creds, const std::string &pairingId, const std::string &pin,
			    const std::string &clientName, std::string &outError, uint16_t webPort)
{
	json body;
	body["pairing_id"] = pairingId;
	body["pin"] = pin;
	body["name"] = clientName.empty() ? "OBS Studio" : clientName;

	auto resp = loopbackRequest("POST", "/api/pin", creds, body.dump(), webPort, 5000);
	if (!resp.connected) {
		outError = resp.error;
		return false;
	}
	if (resp.statusCode == 401 || resp.statusCode == 403) {
		outError = "Sunshine rejected login credentials.";
		return false;
	}
	try {
		json j = json::parse(resp.body);
		if (j.value("status", false)) {
			return true;
		}
		std::string msg = j.value("error", j.value("message", ""));
		if (!msg.empty()) {
			outError = msg;
			return false;
		}
	} catch (...) {
	}
	outError = "Unexpected response from Sunshine (HTTP " + std::to_string(resp.statusCode) + ").";
	return false;
}

bool SunshineApi::cancelPairing(const SunshineCredentials &creds, const std::string &pairingId, std::string &outError,
				uint16_t webPort)
{
	json body;
	body["pairing_id"] = pairingId;
	auto resp = loopbackRequest("DELETE", "/api/pin", creds, body.dump(), webPort, 4000);
	if (!resp.connected) {
		outError = resp.error;
		return false;
	}
	if (resp.statusCode == 200) {
		return true;
	}
	outError = "Cancel failed (HTTP " + std::to_string(resp.statusCode) + ").";
	return false;
}

bool SunshineApi::unpairClient(const SunshineCredentials &creds, const std::string &uuid, std::string &outError,
			       uint16_t webPort)
{
	json body = {{"uuid", uuid}};
	auto resp = loopbackRequest("POST", "/api/clients/unpair", creds, body.dump(), webPort, 4000);
	if (!resp.connected) {
		outError = resp.error;
		return false;
	}
	if (resp.statusCode == 200) {
		return true;
	}
	outError = "Unpair failed (HTTP " + std::to_string(resp.statusCode) + ").";
	return false;
}

bool SunshineApi::testCredentials(const SunshineCredentials &creds, std::string &outError, uint16_t webPort)
{
	auto resp = loopbackRequest("GET", "/api/clients/list", creds, "", webPort, 4000);
	if (!resp.connected) {
		outError = resp.error;
		return false;
	}
	if (resp.statusCode == 200) {
		return true;
	}
	if (resp.statusCode == 401 || resp.statusCode == 403) {
		outError = "Invalid Sunshine username or password.";
		return false;
	}
	outError = "Sunshine returned HTTP " + std::to_string(resp.statusCode);
	return false;
}

} // namespace moonlight_sender
