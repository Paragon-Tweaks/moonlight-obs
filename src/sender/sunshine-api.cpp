/*
 * moonlight-obs - Moonlight OBS Sender (Gaming PC Companion & Native Pairing App)
 * Copyright (C) 2026 Tulantro LLC (Paragon Tweaks)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "sunshine-api.hpp"

#include <nlohmann/json.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <dpapi.h>
#include <dxgi.h>
#include <iphlpapi.h>
#include <shlobj.h>
#include <winhttp.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <vector>

using json = nlohmann::json;

namespace moonlight_sender {

namespace {

std::wstring utf8ToWide(const std::string &s)
{
	if (s.empty())
		return {};
	int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
	if (len <= 0)
		return {};
	std::wstring out(static_cast<size_t>(len), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
	return out;
}

std::string wideToUtf8(const std::wstring &w)
{
	if (w.empty())
		return {};
	int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
	if (len <= 0)
		return {};
	std::string out(static_cast<size_t>(len), '\0');
	WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
	return out;
}

std::string toLowerCopy(std::string s)
{
	std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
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
	std::vector<uint8_t> bytes(length);
	BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
	std::string out;
	out.reserve(length);
	for (uint8_t b : bytes) {
		out.push_back(kChars[b % (sizeof(kChars) - 1)]);
	}
	return out;
}

std::filesystem::path getProgramDataDir()
{
	wchar_t *raw = nullptr;
	std::filesystem::path dir = L"C:\\ProgramData\\MoonlightOBS";
	if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &raw)) && raw) {
		dir = std::filesystem::path(raw) / L"MoonlightOBS";
		CoTaskMemFree(raw);
	}
	return dir;
}

std::filesystem::path getLocalAppDataDir()
{
	wchar_t *raw = nullptr;
	std::filesystem::path dir;
	if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &raw)) && raw) {
		dir = std::filesystem::path(raw) / L"MoonlightOBS";
		CoTaskMemFree(raw);
	}
	return dir;
}

std::filesystem::path getProgramDataCredsPath()
{
	return getProgramDataDir() / L"sender.dat";
}

std::filesystem::path getLocalAppDataCredsPath()
{
	auto d = getLocalAppDataDir();
	return d.empty() ? std::filesystem::path() : (d / L"sender.dat");
}

bool readDpapiCredsFile(const std::filesystem::path &path, SunshineCredentials &outCreds)
{
	std::ifstream in(path, std::ios::binary);
	if (!in.is_open())
		return false;
	std::vector<uint8_t> cipher((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	if (cipher.empty())
		return false;

	DATA_BLOB inBlob = {static_cast<DWORD>(cipher.size()), cipher.data()};
	DATA_BLOB outBlob = {};
	if (!CryptUnprotectData(&inBlob, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob)) {
		return false;
	}
	std::string plain(reinterpret_cast<const char *>(outBlob.pbData), outBlob.cbData);
	SecureZeroMemory(outBlob.pbData, outBlob.cbData);
	LocalFree(outBlob.pbData);

	try {
		json j = json::parse(plain);
		outCreds.username = j.value("username", "");
		outCreds.password = j.value("password", "");
		return outCreds.valid();
	} catch (...) {
		return false;
	}
}

bool writeDpapiCredsFile(const std::filesystem::path &path, const SunshineCredentials &creds, bool machineScope,
			 std::string &outError)
{
	try {
		std::filesystem::create_directories(path.parent_path());
	} catch (const std::exception &e) {
		outError = e.what();
		return false;
	}

	json j;
	j["username"] = creds.username;
	j["password"] = creds.password;
	std::string plain = j.dump();

	DATA_BLOB inBlob = {static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE *>(plain.data())};
	DATA_BLOB outBlob = {};
	DWORD flags = CRYPTPROTECT_UI_FORBIDDEN | (machineScope ? CRYPTPROTECT_LOCAL_MACHINE : 0);
	if (!CryptProtectData(&inBlob, L"MoonlightOBSSender", nullptr, nullptr, nullptr, flags, &outBlob)) {
		outError = "DPAPI CryptProtectData failed (" + std::to_string(GetLastError()) + ")";
		return false;
	}

	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	if (!out.is_open()) {
		LocalFree(outBlob.pbData);
		outError = "Could not open credential file for writing";
		return false;
	}
	out.write(reinterpret_cast<const char *>(outBlob.pbData), outBlob.cbData);
	bool good = out.good();
	out.close();
	LocalFree(outBlob.pbData);
	if (!good) {
		outError = "Failed writing credential file";
		return false;
	}
	return true;
}

struct PersistentWinHttpSession {
	std::mutex mutex;
	HINTERNET handle = nullptr;

	HINTERNET get()
	{
		std::lock_guard<std::mutex> lock(mutex);
		if (!handle) {
			handle = WinHttpOpen(L"MoonlightOBS-Sender/0.2.0", WINHTTP_ACCESS_TYPE_NO_PROXY,
					     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
		}
		return handle;
	}

	~PersistentWinHttpSession()
	{
		std::lock_guard<std::mutex> lock(mutex);
		if (handle) {
			WinHttpCloseHandle(handle);
			handle = nullptr;
		}
	}
};

HINTERNET getSharedWinHttpSession()
{
	static PersistentWinHttpSession s_session;
	return s_session.get();
}

struct LoopbackHttpResp {
	bool connected = false;
	int statusCode = 0;
	std::string body;
	std::string error;
};

LoopbackHttpResp loopbackRequest(const wchar_t *method, const wchar_t *path, const SunshineCredentials &creds,
				 const std::string &jsonBody, uint16_t port, int timeoutMs = 4000)
{
	LoopbackHttpResp resp;
	HINTERNET hSession = getSharedWinHttpSession();
	if (!hSession) {
		resp.error = "WinHttpOpen failed";
		return resp;
	}

	HINTERNET hConnect = WinHttpConnect(hSession, L"127.0.0.1", port, 0);
	if (!hConnect) {
		resp.error = "Failed to connect to local Sunshine";
		return resp;
	}

	HINTERNET hRequest = WinHttpOpenRequest(hConnect, method, path, nullptr, WINHTTP_NO_REFERER,
						WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
	if (!hRequest) {
		WinHttpCloseHandle(hConnect);
		resp.error = "WinHttpOpenRequest failed";
		return resp;
	}

	WinHttpSetTimeouts(hRequest, timeoutMs, timeoutMs, timeoutMs, timeoutMs);

	DWORD secFlags = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID |
			 SECURITY_FLAG_IGNORE_CERT_DATE_INVALID | SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
	WinHttpSetOption(hRequest, WINHTTP_OPTION_SECURITY_FLAGS, &secFlags, sizeof(secFlags));

	std::wstring headers = L"Accept: application/json\r\n"
			       L"Origin: https://localhost:" +
			       std::to_wstring(port) +
			       L"\r\n"
			       L"Referer: https://localhost:" +
			       std::to_wstring(port) + L"/pin\r\n";
	if (!jsonBody.empty()) {
		headers += L"Content-Type: application/json\r\n";
	}
	if (creds.valid()) {
		std::string b64 = base64Encode(creds.username + ":" + creds.password);
		headers += L"Authorization: Basic " + utf8ToWide(b64) + L"\r\n";
	}

	LPVOID bodyPtr = jsonBody.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char *>(jsonBody.data());
	DWORD bodyLen = static_cast<DWORD>(jsonBody.size());

	if (WinHttpSendRequest(hRequest, headers.c_str(), static_cast<DWORD>(headers.size()), bodyPtr, bodyLen, bodyLen,
			       0) &&
	    WinHttpReceiveResponse(hRequest, nullptr)) {
		resp.connected = true;
		DWORD status = 0;
		DWORD statusSz = sizeof(status);
		if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
					WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSz, WINHTTP_NO_HEADER_INDEX)) {
			resp.statusCode = static_cast<int>(status);
		}
		char buf[8192];
		for (;;) {
			DWORD avail = 0;
			if (!WinHttpQueryDataAvailable(hRequest, &avail) || avail == 0)
				break;
			DWORD toRead = std::min<DWORD>(avail, sizeof(buf));
			DWORD bytesRead = 0;
			if (!WinHttpReadData(hRequest, buf, toRead, &bytesRead) || bytesRead == 0)
				break;
			resp.body.append(buf, bytesRead);
		}
	} else {
		DWORD err = GetLastError();
		resp.error = "Local Sunshine not responding (WinHTTP " + std::to_string(err) + ")";
	}

	WinHttpCloseHandle(hRequest);
	WinHttpCloseHandle(hConnect);
	return resp;
}

const wchar_t *kSunshineServiceNames[] = {L"SunshineService", L"sunshinesvc"};

SC_HANDLE openSunshineService(SC_HANDLE scm, DWORD desiredAccess)
{
	for (const wchar_t *svcName : kSunshineServiceNames) {
		SC_HANDLE svc = OpenServiceW(scm, svcName, desiredAccess);
		if (svc)
			return svc;
	}
	return nullptr;
}

bool runHiddenProcess(const std::wstring &exePath, const std::wstring &args, DWORD &outExitCode)
{
	std::wstring cmdLine = L"\"" + exePath + L"\" " + args;
	STARTUPINFOW si = {};
	si.cb = sizeof(si);
	si.dwFlags = STARTF_USESHOWWINDOW;
	si.wShowWindow = SW_HIDE;
	PROCESS_INFORMATION pi = {};
	std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
	cmdBuf.push_back(L'\0');

	std::filesystem::path workDir = std::filesystem::path(exePath).parent_path();
	if (!CreateProcessW(exePath.c_str(), cmdBuf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
			    workDir.c_str(), &si, &pi)) {
		return false;
	}
	WaitForSingleObject(pi.hProcess, 15000);
	GetExitCodeProcess(pi.hProcess, &outExitCode);
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	return true;
}

GpuTier classifyGpuTier(GpuVendor vendor, const std::string &name, uint64_t vramMb)
{
	std::string low = toLowerCopy(name);
	if (vendor == GpuVendor::Nvidia) {
		// RTX 4070 Ti+, RTX 4080/4090, and RTX 50-series have high-throughput / dual Ada/Blackwell NVENC
		if (low.find("5090") != std::string::npos || low.find("5080") != std::string::npos ||
		    low.find("5070") != std::string::npos || low.find("4090") != std::string::npos ||
		    low.find("4080") != std::string::npos || low.find("4070 ti") != std::string::npos ||
		    low.find("rtx 6000") != std::string::npos || low.find("rtx 5000 ada") != std::string::npos) {
			return GpuTier::ModernHighEnd;
		}
		if (low.find("rtx 50") != std::string::npos && vramMb >= 10000) {
			return GpuTier::ModernHighEnd;
		}
		return GpuTier::OlderOrSingleEnc;
	}
	if (vendor == GpuVendor::Amd) {
		// RDNA3 / RDNA4 high-end cards
		if (low.find("7900") != std::string::npos || low.find("7800") != std::string::npos ||
		    low.find("9070") != std::string::npos || low.find("9080") != std::string::npos ||
		    low.find("9090") != std::string::npos) {
			return GpuTier::ModernHighEnd;
		}
		return GpuTier::OlderOrSingleEnc;
	}
	return GpuTier::OlderOrSingleEnc;
}

// Builds the exact Sunshine config key-value map for the detected GPU and selected preset.
std::map<std::string, std::string> buildOptimalSunshineConfigMap(const GpuInfo &gpu, TuningPreset preset)
{
	std::map<std::string, std::string> cfg;

	// Always clear any stale adapter_name so swapping GPUs (e.g., NVIDIA -> AMD) works immediately!
	cfg["adapter_name"] = "";
	cfg["capture"] = "";
	cfg["controller"] = "disabled";
	cfg["keyboard"] = "disabled";
	cfg["mouse"] = "disabled";
	cfg["upnp"] = "disabled";
	cfg["system_tray"] = "disabled";
	cfg["origin_pin_allowed"] = "lan";
	cfg["fec_percentage"] = "20";
	cfg["av1_mode"] = "0";
	cfg["hevc_mode"] = "0";

	if (gpu.vendor == GpuVendor::Nvidia) {
		cfg["encoder"] = "nvenc";
		if (preset == TuningPreset::LowestDelay) {
			cfg["nvenc_preset"] = "1";
			cfg["nvenc_twopass"] = "disabled";
		} else if (gpu.tier == GpuTier::ModernHighEnd) {
			cfg["nvenc_preset"] = "4";
			cfg["nvenc_twopass"] = "quarter_res";
		} else {
			cfg["nvenc_preset"] = "3";
			cfg["nvenc_twopass"] = "quarter_res";
		}
		// Keep CUDA/3D shaders 0% touched so gaming FPS stays completely unaffected
		cfg["nvenc_spatial_aq"] = "disabled";
		cfg["nvenc_realtime_hags"] = "enabled";
		cfg["nvenc_latency_over_power"] = "enabled";
		cfg["nvenc_vbv_increase"] = "10";
	} else if (gpu.vendor == GpuVendor::Amd) {
		cfg["encoder"] = "amdvce";
		cfg["amd_usage"] = "ultralowlatency";
		cfg["amd_rc"] = "vbr_latency";
		cfg["amd_preanalysis"] = "disabled";
		cfg["amd_vbaq"] = "enabled";
		cfg["amd_enforce_hrd"] = "disabled";
		if (preset == TuningPreset::LowestDelay) {
			cfg["amd_quality"] = "speed";
		} else {
			cfg["amd_quality"] = "balanced";
		}
	} else if (gpu.vendor == GpuVendor::Intel) {
		cfg["encoder"] = "quicksync";
		cfg["qsv_preset"] = (preset == TuningPreset::LowestDelay) ? "veryfast" : "medium";
		cfg["qsv_slow_hevc"] = "disabled";
	} else {
		// Unknown GPU: let Sunshine auto-select hardware encoder
		cfg["encoder"] = "";
	}

	return cfg;
}

bool writeConfigMapToSunshineConf(const std::filesystem::path &confPath, const std::map<std::string, std::string> &updates,
				  bool overwriteExisting)
{
	std::error_code ec;
	std::filesystem::create_directories(confPath.parent_path(), ec);

	std::vector<std::string> lines;
	std::map<std::string, size_t> keyLineIndex;

	if (std::filesystem::exists(confPath)) {
		std::ifstream in(confPath);
		std::string line;
		while (std::getline(in, line)) {
			size_t idx = lines.size();
			lines.push_back(line);
			size_t eq = line.find('=');
			if (eq != std::string::npos) {
				std::string k = line.substr(0, eq);
				while (!k.empty() && std::isspace(static_cast<unsigned char>(k.front())))
					k.erase(k.begin());
				while (!k.empty() && std::isspace(static_cast<unsigned char>(k.back())))
					k.pop_back();
				if (!k.empty() && k.front() != '#') {
					keyLineIndex[toLowerCopy(k)] = idx;
				}
			}
		}
	}

	for (const auto &kv : updates) {
		std::string keyLow = toLowerCopy(kv.first);
		std::string formatted = kv.first + " = " + kv.second;
		auto it = keyLineIndex.find(keyLow);
		if (it != keyLineIndex.end()) {
			if (overwriteExisting) {
				lines[it->second] = formatted;
			}
		} else {
			lines.push_back(formatted);
		}
	}

	std::ofstream out(confPath, std::ios::trunc);
	if (!out.is_open())
		return false;
	for (const auto &l : lines) {
		out << l << "\n";
	}
	return out.good();
}

} // namespace

GpuInfo SunshineApi::detectHardware()
{
	GpuInfo info;
	bool isWifi = false;
	getPrimaryLanIp(&isWifi);
	info.primaryIsWifi = isWifi;

	DEVMODEW dm = {};
	dm.dmSize = sizeof(dm);
	if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 0) {
		info.primaryRefreshHz = dm.dmDisplayFrequency;
	}

	IDXGIFactory1 *factory = nullptr;
	if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&factory))) && factory) {
		IDXGIAdapter1 *ad = nullptr;
		uint64_t bestScore = 0;
		for (UINT i = 0; factory->EnumAdapters1(i, &ad) != DXGI_ERROR_NOT_FOUND; ++i) {
			DXGI_ADAPTER_DESC1 desc = {};
			if (SUCCEEDED(ad->GetDesc1(&desc))) {
				if (!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && desc.VendorId != 0x1414) {
					uint64_t vramMb = static_cast<uint64_t>(desc.DedicatedVideoMemory) / (1024ULL * 1024ULL);
					// Prefer discrete NVIDIA/AMD/Intel GPUs with highest dedicated VRAM
					uint64_t score = vramMb + 1;
					if (desc.VendorId == 0x10DE || desc.VendorId == 0x1002) {
						score += 1000000ULL;
					}
					if (score > bestScore) {
						bestScore = score;
						info.vendorId = desc.VendorId;
						info.deviceId = desc.DeviceId;
						info.vramMb = vramMb;
						info.name = wideToUtf8(desc.Description);
						if (desc.VendorId == 0x10DE)
							info.vendor = GpuVendor::Nvidia;
						else if (desc.VendorId == 0x1002)
							info.vendor = GpuVendor::Amd;
						else if (desc.VendorId == 0x8086)
							info.vendor = GpuVendor::Intel;
						else
							info.vendor = GpuVendor::Unknown;
					}
				}
			}
			ad->Release();
		}
		factory->Release();
	}

	info.tier = classifyGpuTier(info.vendor, info.name, info.vramMb);

	char fp[256] = {};
	std::snprintf(fp, sizeof(fp), "%04X:%04X:%s", info.vendorId, info.deviceId, info.name.c_str());
	info.fingerprint = fp;
	return info;
}

std::string SunshineApi::describeOptimalPreset(const GpuInfo &gpu, TuningPreset preset)
{
	if (gpu.vendor == GpuVendor::Nvidia) {
		if (preset == TuningPreset::LowestDelay) {
			return "NVENC P1 (fastest transfer delay, two-pass off, Spatial AQ off)";
		}
		return (gpu.tier == GpuTier::ModernHighEnd)
			       ? "NVENC P4 (sharp stream quality, quarter-res two-pass, Spatial AQ off)"
			       : "NVENC P3 (balanced quality for single-encoder GPUs, quarter-res two-pass, Spatial AQ off)";
	}
	if (gpu.vendor == GpuVendor::Amd) {
		if (preset == TuningPreset::LowestDelay) {
			return "AMD AMF Speed (fastest transfer delay, Pre-Analysis off)";
		}
		return "AMD AMF Balanced (sharp stream quality, Pre-Analysis off, VBAQ on)";
	}
	if (gpu.vendor == GpuVendor::Intel) {
		return (preset == TuningPreset::LowestDelay) ? "Intel QuickSync VeryFast (fastest transfer delay)"
							     : "Intel QuickSync Medium (sharpest stream quality)";
	}
	return "Auto Hardware Encoder";
}

std::wstring SunshineApi::findSunshineInstallDir()
{
	const wchar_t *candidates[] = {
		L"C:\\Program Files\\Sunshine",
		L"C:\\Program Files (x86)\\Sunshine",
	};
	for (const wchar_t *dir : candidates) {
		if (std::filesystem::exists(std::filesystem::path(dir) / L"sunshine.exe")) {
			return dir;
		}
	}
	return L"C:\\Program Files\\Sunshine";
}

SunshineServiceState SunshineApi::queryServiceState()
{
	SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
	if (!scm)
		return SunshineServiceState::Unknown;

	SC_HANDLE svc = openSunshineService(scm, SERVICE_QUERY_STATUS);
	if (!svc) {
		CloseServiceHandle(scm);
		return SunshineServiceState::NotInstalled;
	}

	SERVICE_STATUS_PROCESS ssp = {};
	DWORD needed = 0;
	SunshineServiceState state = SunshineServiceState::Unknown;
	if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &needed)) {
		switch (ssp.dwCurrentState) {
		case SERVICE_RUNNING:
			state = SunshineServiceState::Running;
			break;
		case SERVICE_START_PENDING:
		case SERVICE_CONTINUE_PENDING:
			state = SunshineServiceState::Starting;
			break;
		case SERVICE_STOPPED:
		case SERVICE_STOP_PENDING:
		case SERVICE_PAUSED:
			state = SunshineServiceState::Stopped;
			break;
		default:
			state = SunshineServiceState::Unknown;
			break;
		}
	}

	CloseServiceHandle(svc);
	CloseServiceHandle(scm);
	return state;
}

bool SunshineApi::startOrRestartService(bool restartIfRunning, std::string &outError)
{
	SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
	if (!scm) {
		outError = "Could not open Service Control Manager (admin rights required).";
		return false;
	}

	SC_HANDLE svc = openSunshineService(scm, SERVICE_QUERY_STATUS | SERVICE_START | SERVICE_STOP | SERVICE_CHANGE_CONFIG);
	if (!svc) {
		svc = openSunshineService(scm, SERVICE_QUERY_STATUS | SERVICE_START | SERVICE_STOP);
	}
	if (!svc) {
		DWORD err = GetLastError();
		CloseServiceHandle(scm);
		outError = (err == ERROR_ACCESS_DENIED) ? "Admin rights required to control Sunshine Service."
							: "Sunshine Service is not installed.";
		return false;
	}

	ChangeServiceConfigW(svc, SERVICE_NO_CHANGE, SERVICE_AUTO_START, SERVICE_NO_CHANGE, nullptr, nullptr, nullptr,
			     nullptr, nullptr, nullptr, nullptr);

	SERVICE_STATUS_PROCESS ssp = {};
	DWORD needed = 0;
	if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &needed)) {
		if (ssp.dwCurrentState == SERVICE_RUNNING) {
			if (!restartIfRunning) {
				CloseServiceHandle(svc);
				CloseServiceHandle(scm);
				return true;
			}
			SERVICE_STATUS stopStatus = {};
			ControlService(svc, SERVICE_CONTROL_STOP, &stopStatus);
			for (int i = 0; i < 30; ++i) {
				Sleep(200);
				if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp),
							 sizeof(ssp), &needed) &&
				    ssp.dwCurrentState == SERVICE_STOPPED) {
					break;
				}
			}
		}
	}

	BOOL started = StartServiceW(svc, 0, nullptr);
	DWORD startErr = GetLastError();
	if (!started && startErr != ERROR_SERVICE_ALREADY_RUNNING) {
		CloseServiceHandle(svc);
		CloseServiceHandle(scm);
		outError = "Failed to start Sunshine Service (error " + std::to_string(startErr) + ")";
		return false;
	}

	for (int i = 0; i < 25; ++i) {
		Sleep(200);
		if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp),
					 &needed) &&
		    ssp.dwCurrentState == SERVICE_RUNNING) {
			break;
		}
	}

	CloseServiceHandle(svc);
	CloseServiceHandle(scm);
	return true;
}

std::string SunshineApi::getPrimaryLanIp(bool *outIsWifi)
{
	if (outIsWifi)
		*outIsWifi = false;

	ULONG bufSize = 32768;
	std::vector<uint8_t> buf(bufSize);
	ULONG flags = GAA_FLAG_INCLUDE_GATEWAYS;
	ULONG ret = GetAdaptersAddresses(AF_INET, flags, nullptr,
					 reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()), &bufSize);
	if (ret == ERROR_BUFFER_OVERFLOW) {
		buf.resize(bufSize);
		ret = GetAdaptersAddresses(AF_INET, flags, nullptr,
					   reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()), &bufSize);
	}
	if (ret != NO_ERROR) {
		return "127.0.0.1";
	}

	int bestScore = -1;
	std::string bestIp;
	bool bestWifi = false;

	for (auto *ad = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()); ad; ad = ad->Next) {
		if (ad->OperStatus != IfOperStatusUp)
			continue;
		if (ad->IfType == IF_TYPE_SOFTWARE_LOOPBACK || ad->IfType == IF_TYPE_TUNNEL)
			continue;

		std::string desc = toLowerCopy(wideToUtf8(ad->Description ? ad->Description : L""));
		std::string friendly = toLowerCopy(wideToUtf8(ad->FriendlyName ? ad->FriendlyName : L""));
		std::string combined = desc + " " + friendly;

		bool isVirtual =
			(ad->PhysicalAddressLength == 6 && ad->PhysicalAddress[0] == 0x0A &&
			 ad->PhysicalAddress[1] == 0x00 && ad->PhysicalAddress[2] == 0x27) ||
			combined.find("virtualbox") != std::string::npos ||
			combined.find("vmware") != std::string::npos ||
			combined.find("hyper-v") != std::string::npos ||
			combined.find("vethernet") != std::string::npos ||
			combined.find("wsl") != std::string::npos ||
			combined.find("tailscale") != std::string::npos ||
			combined.find("zerotier") != std::string::npos ||
			combined.find("wireguard") != std::string::npos ||
			combined.find("nordlynx") != std::string::npos ||
			combined.find("wintun") != std::string::npos ||
			combined.find("tap-") != std::string::npos ||
			combined.find("hamachi") != std::string::npos ||
			combined.find("radmin") != std::string::npos ||
			combined.find("bluetooth") != std::string::npos;

		bool hasGateway = (ad->FirstGatewayAddress != nullptr);
		bool isWifi = (ad->IfType == IF_TYPE_IEEE80211);
		int score = 10;
		if (!isVirtual) {
			if (ad->IfType == IF_TYPE_ETHERNET_CSMACD) {
				score = hasGateway ? 100 : 75;
			} else if (isWifi) {
				score = hasGateway ? 85 : 60;
			} else {
				score = hasGateway ? 50 : 30;
			}
		} else {
			score = 5;
		}

		for (auto *ua = ad->FirstUnicastAddress; ua; ua = ua->Next) {
			if (!ua->Address.lpSockaddr || ua->Address.lpSockaddr->sa_family != AF_INET)
				continue;
			auto *sin = reinterpret_cast<sockaddr_in *>(ua->Address.lpSockaddr);
			char ipBuf[INET_ADDRSTRLEN] = {};
			if (!inet_ntop(AF_INET, &sin->sin_addr, ipBuf, sizeof(ipBuf)))
				continue;
			std::string ip(ipBuf);
			if (ip.rfind("127.", 0) == 0 || ip.rfind("169.254.", 0) == 0)
				continue;
			if (score > bestScore) {
				bestScore = score;
				bestIp = ip;
				bestWifi = isWifi;
			}
		}
	}

	if (outIsWifi)
		*outIsWifi = bestWifi;
	return bestIp.empty() ? "127.0.0.1" : bestIp;
}

std::string SunshineApi::getComputerNameUtf8()
{
	wchar_t buf[256] = {};
	DWORD sz = static_cast<DWORD>(sizeof(buf) / sizeof(wchar_t));
	if (GetComputerNameW(buf, &sz)) {
		return wideToUtf8(std::wstring(buf, sz));
	}
	return "Gaming PC";
}

SenderSettings SunshineApi::loadSettings()
{
	SenderSettings st;
	std::vector<std::filesystem::path> paths;
	auto localDir = getLocalAppDataDir();
	if (!localDir.empty())
		paths.push_back(localDir / L"sender-settings.json");
	paths.push_back(getProgramDataDir() / L"sender-settings.json");

	for (const auto &p : paths) {
		std::ifstream in(p);
		if (!in.is_open())
			continue;
		try {
			json j = json::parse(in);
			st.autoOptimize = j.value("autoOptimize", true);
			st.preset = (j.value("preset", 0) == 1) ? TuningPreset::LowestDelay : TuningPreset::BestQuality;
			st.lastOptimizedGpuFingerprint = j.value("lastOptimizedGpuFingerprint", "");
			return st;
		} catch (...) {
		}
	}
	return st;
}

bool SunshineApi::saveSettings(const SenderSettings &settings)
{
	json j;
	j["autoOptimize"] = settings.autoOptimize;
	j["preset"] = (settings.preset == TuningPreset::LowestDelay) ? 1 : 0;
	j["lastOptimizedGpuFingerprint"] = settings.lastOptimizedGpuFingerprint;
	std::string text = j.dump(2);

	bool savedAny = false;
	auto writeOne = [&](const std::filesystem::path &p) {
		if (p.empty())
			return;
		std::error_code ec;
		std::filesystem::create_directories(p.parent_path(), ec);
		std::ofstream out(p, std::ios::trunc);
		if (out.is_open()) {
			out << text << "\n";
			if (out.good())
				savedAny = true;
		}
	};

	auto localDir = getLocalAppDataDir();
	if (!localDir.empty())
		writeOne(localDir / L"sender-settings.json");
	// Also mirror to ProgramData if writable (when elevated during --setup-sunshine)
	writeOne(getProgramDataDir() / L"sender-settings.json");
	return savedAny;
}

bool SunshineApi::setAutoTuneStartupEntry(bool enable)
{
	HKEY hKey = nullptr;
	if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, nullptr, 0,
			    KEY_SET_VALUE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
		return false;
	}

	bool ok = false;
	if (enable) {
		wchar_t selfPath[MAX_PATH * 2] = {};
		DWORD len = GetModuleFileNameW(nullptr, selfPath, static_cast<DWORD>(sizeof(selfPath) / sizeof(wchar_t)));
		if (len > 0) {
			std::wstring cmd = L"\"" + std::wstring(selfPath, len) + L"\" --auto-tune";
			ok = (RegSetValueExW(hKey, L"MoonlightOBSAutoTune", 0, REG_SZ,
					     reinterpret_cast<const BYTE *>(cmd.c_str()),
					     static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS);
		}
	} else {
		LSTATUS st = RegDeleteValueW(hKey, L"MoonlightOBSAutoTune");
		ok = (st == ERROR_SUCCESS || st == ERROR_FILE_NOT_FOUND);
	}
	RegCloseKey(hKey);
	return ok;
}

bool SunshineApi::loadCredentials(SunshineCredentials &outCreds)
{
	auto userPath = getLocalAppDataCredsPath();
	if (!userPath.empty() && readDpapiCredsFile(userPath, outCreds)) {
		return true;
	}
	return readDpapiCredsFile(getProgramDataCredsPath(), outCreds);
}

bool SunshineApi::saveCredentials(const SunshineCredentials &creds, bool preferMachineScope, std::string &outError)
{
	if (preferMachineScope) {
		if (writeDpapiCredsFile(getProgramDataCredsPath(), creds, true, outError)) {
			std::error_code ec;
			auto userPath = getLocalAppDataCredsPath();
			if (!userPath.empty())
				std::filesystem::remove(userPath, ec);
			return true;
		}
	}
	auto userPath = getLocalAppDataCredsPath();
	if (!userPath.empty()) {
		return writeDpapiCredsFile(userPath, creds, false, outError);
	}
	return writeDpapiCredsFile(getProgramDataCredsPath(), creds, true, outError);
}

void SunshineApi::clearLocalSenderData()
{
	std::error_code ec;
	auto localDir = getLocalAppDataDir();
	if (!localDir.empty()) {
		std::filesystem::remove(localDir / L"sender.dat", ec);
		std::filesystem::remove(localDir / L"sender-settings.json", ec);
	}
	auto progDir = getProgramDataDir();
	std::filesystem::remove(progDir / L"sender.dat", ec);
	std::filesystem::remove(progDir / L"sender-settings.json", ec);
}

bool SunshineApi::applyOptimalSettings(const SunshineCredentials &creds, const GpuInfo &gpu, TuningPreset preset,
				       bool preferLiveApi, std::string &outSummary, std::string &outError,
				       uint16_t webPort)
{
	auto optimal = buildOptimalSunshineConfigMap(gpu, preset);
	bool applied = false;

	// 1. Live REST API path (works non-elevated and seamlessly for existing Sunshine installs!)
	if (preferLiveApi && creds.valid()) {
		auto curResp = loopbackRequest(L"GET", L"/api/config", creds, "", webPort, 4000);
		if (curResp.connected && curResp.statusCode == 200) {
			try {
				json cfgJson = json::parse(curResp.body);
				if (cfgJson.is_object()) {
					// Remove read-only response metadata keys
					cfgJson.erase("status");
					cfgJson.erase("platform");
					cfgJson.erase("version");
					for (const auto &kv : optimal) {
						cfgJson[kv.first] = kv.second;
					}
					auto postResp =
						loopbackRequest(L"POST", L"/api/config", creds, cfgJson.dump(), webPort, 5000);
					if (postResp.connected && postResp.statusCode == 200) {
						// Ask Sunshine to apply & restart cleanly
						loopbackRequest(L"POST", L"/api/restart", creds, "{}", webPort, 5000);
						applied = true;
					}
				}
			} catch (...) {
			}
		}
	}

	// 2. Fallback: write sunshine.conf directly & restart SunshineService (used by --setup-sunshine or offline)
	if (!applied) {
		std::filesystem::path sunshineDir = findSunshineInstallDir();
		std::filesystem::path confPath = sunshineDir / L"config" / L"sunshine.conf";
		if (!writeConfigMapToSunshineConf(confPath, optimal, true)) {
			outError = "Could not update sunshine.conf (log in above or run as Admin).";
			return false;
		}
		std::string svcErr;
		startOrRestartService(true, svcErr);
		applied = true;
	}

	SenderSettings st = loadSettings();
	st.preset = preset;
	st.lastOptimizedGpuFingerprint = gpu.fingerprint;
	saveSettings(st);

	outSummary = "Optimized for " + gpu.name + ": " + describeOptimalPreset(gpu, preset);
	return applied;
}

bool SunshineApi::setupSunshineForDualPc(std::string &outLog)
{
	std::filesystem::path sunshineDir = findSunshineInstallDir();
	std::filesystem::path sunshineExe = sunshineDir / L"sunshine.exe";
	if (!std::filesystem::exists(sunshineExe)) {
		outLog = "Sunshine is not installed at " + wideToUtf8(sunshineDir.wstring());
		return false;
	}

	std::filesystem::path configDir = sunshineDir / L"config";
	std::error_code ec;
	std::filesystem::create_directories(configDir, ec);

	// 1. Detect Gaming PC GPU & apply optimal dual-PC settings into sunshine.conf
	GpuInfo gpu = detectHardware();
	auto optimal = buildOptimalSunshineConfigMap(gpu, TuningPreset::BestQuality);
	std::filesystem::path confPath = configDir / L"sunshine.conf";
	writeConfigMapToSunshineConf(confPath, optimal, true);

	// 2. Auto-configure local credentials ONLY if Sunshine doesn't have a user login yet
	std::filesystem::path statePath = configDir / L"sunshine_state.json";
	bool hasExistingCreds = false;
	if (std::filesystem::exists(statePath)) {
		try {
			std::ifstream in(statePath);
			json j = json::parse(in);
			if (j.contains("root") && j["root"].is_object()) {
				const auto &r = j["root"];
				hasExistingCreds = !r.value("username", "").empty() && !r.value("password", "").empty();
			} else if (!j.value("username", "").empty() && !j.value("password", "").empty()) {
				hasExistingCreds = true;
			}
		} catch (...) {
		}
	}

	bool createdFreshCreds = false;
	if (!hasExistingCreds) {
		SunshineCredentials creds;
		creds.username = "moonlightobs";
		creds.password = generateRandomPassword(24);
		DWORD exitCode = 1;
		std::wstring args = L"--creds " + utf8ToWide(creds.username) + L" " + utf8ToWide(creds.password);
		if (runHiddenProcess(sunshineExe.wstring(), args, exitCode) && exitCode == 0) {
			std::string saveErr;
			saveCredentials(creds, true, saveErr);
			createdFreshCreds = true;
		}
	}

	SenderSettings st = loadSettings();
	st.autoOptimize = true;
	st.preset = TuningPreset::BestQuality;
	st.lastOptimizedGpuFingerprint = gpu.fingerprint;
	saveSettings(st);
	setAutoTuneStartupEntry(true);

	// 3. Ensure SunshineService is running with the newly tuned config
	std::string svcErr;
	bool svcOk = startOrRestartService(true, svcErr);
	if (!svcOk) {
		outLog = svcErr;
		return false;
	}

	outLog = "Optimized for " + gpu.name +
		 (createdFreshCreds ? " with auto-pairing ready." : " (existing Sunshine login preserved).");
	return true;
}

bool SunshineApi::resetSunshineLoginAndConfig(std::string &outLog)
{
	std::filesystem::path sunshineDir = findSunshineInstallDir();
	std::filesystem::path sunshineExe = sunshineDir / L"sunshine.exe";
	if (!std::filesystem::exists(sunshineExe)) {
		outLog = "Sunshine is not installed at " + wideToUtf8(sunshineDir.wstring());
		return false;
	}

	// 1. Stop SunshineService so it releases sunshine_state.json and sunshine.conf cleanly
	SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
	if (!scm) {
		outLog = "Admin rights required to reset Sunshine configuration.";
		return false;
	}
	SC_HANDLE svc = openSunshineService(scm, SERVICE_QUERY_STATUS | SERVICE_STOP);
	if (!svc) {
		DWORD err = GetLastError();
		CloseServiceHandle(scm);
		outLog = (err == ERROR_ACCESS_DENIED) ? "Admin rights required to stop Sunshine Service."
						      : "Sunshine Service is not installed.";
		return false;
	}

	SERVICE_STATUS_PROCESS ssp = {};
	DWORD needed = 0;
	if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &needed) &&
	    ssp.dwCurrentState != SERVICE_STOPPED) {
		SERVICE_STATUS stopStatus = {};
		ControlService(svc, SERVICE_CONTROL_STOP, &stopStatus);
		for (int i = 0; i < 30; ++i) {
			Sleep(200);
			if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp),
						 sizeof(ssp), &needed) &&
			    ssp.dwCurrentState == SERVICE_STOPPED) {
				break;
			}
		}
	}
	CloseServiceHandle(svc);
	CloseServiceHandle(scm);

	// 2. Clear local Sunshine config, saved password/state, and Sender local data completely
	std::error_code ec;
	std::filesystem::path configDir = sunshineDir / L"config";
	std::filesystem::remove(configDir / L"sunshine_state.json", ec);
	std::filesystem::remove(configDir / L"sunshine_state.json.bak", ec);
	std::filesystem::remove(configDir / L"sunshine.conf", ec);
	clearLocalSenderData();

	// 3. Re-initialize fresh Sunshine login, DPAPI saved credentials, optimal GPU config, and restart service
	if (!setupSunshineForDualPc(outLog)) {
		return false;
	}
	outLog = "Reset complete. Fresh Sunshine login and optimal settings applied.";
	return true;
}

bool SunshineApi::runSilentAutoTuneIfNeeded(std::string &outLog)
{
	SenderSettings st = loadSettings();
	if (!st.autoOptimize) {
		outLog = "Auto-optimize disabled.";
		return true;
	}

	GpuInfo gpu = detectHardware();
	if (!st.lastOptimizedGpuFingerprint.empty() && st.lastOptimizedGpuFingerprint == gpu.fingerprint) {
		outLog = "GPU unchanged; nothing to do.";
		return true;
	}

	// GPU changed (e.g., upgraded or switched NVIDIA <-> AMD)! Wait briefly for SunshineService on boot, then re-tune.
	SunshineCredentials creds;
	loadCredentials(creds);
	for (int i = 0; i < 10; ++i) {
		auto poll = pollStatus(creds);
		if (poll.reachable)
			break;
		Sleep(1000);
	}

	std::string summary, err;
	bool ok = applyOptimalSettings(creds, gpu, st.preset, true, summary, err);
	outLog = ok ? summary : err;
	return ok;
}

ApiPollResult SunshineApi::pollStatus(const SunshineCredentials &creds, uint16_t webPort)
{
	ApiPollResult res;
	auto pinResp = loopbackRequest(L"GET", L"/api/pin", creds, "", webPort, 3000);
	if (!pinResp.connected) {
		res.reachable = false;
		res.errorMessage = pinResp.error;
		return res;
	}
	res.reachable = true;
	if (pinResp.statusCode == 401 || pinResp.statusCode == 403) {
		res.authRequired = true;
		res.errorMessage = "Enter your existing Sunshine login to connect.";
		return res;
	}
	if (pinResp.statusCode == 200) {
		try {
			json j = json::parse(pinResp.body);
			if (j.contains("pairings") && j["pairings"].is_array()) {
				for (const auto &p : j["pairings"]) {
					PendingPairing pp;
					pp.id = p.value("id", "");
					pp.name = p.value("name", "");
					pp.address = p.value("address", "");
					if (!pp.id.empty()) {
						res.pendingPairings.push_back(std::move(pp));
					}
				}
			}
		} catch (...) {
		}
	}

	auto listResp = loopbackRequest(L"GET", L"/api/clients/list", creds, "", webPort, 3000);
	if (listResp.connected && listResp.statusCode == 200) {
		try {
			json j = json::parse(listResp.body);
			if (j.contains("named_certs") && j["named_certs"].is_array()) {
				for (const auto &c : j["named_certs"]) {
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
	return res;
}

bool SunshineApi::submitPin(const SunshineCredentials &creds, const std::string &pairingId, const std::string &pin,
			    const std::string &clientName, std::string &outError, uint16_t webPort)
{
	json body;
	body["pairing_id"] = pairingId;
	body["pin"] = pin;
	body["name"] = clientName.empty() ? "OBS Studio" : clientName;

	auto resp = loopbackRequest(L"POST", L"/api/pin", creds, body.dump(), webPort, 5000);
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
		outError = j.value("error", "PIN was not accepted. Check the 4 digits in OBS and try again.");
	} catch (...) {
		outError = "Unexpected response from Sunshine (HTTP " + std::to_string(resp.statusCode) + ").";
	}
	return false;
}

bool SunshineApi::cancelPairing(const SunshineCredentials &creds, const std::string &pairingId, std::string &outError,
				uint16_t webPort)
{
	json body;
	body["pairing_id"] = pairingId;
	auto resp = loopbackRequest(L"DELETE", L"/api/pin", creds, body.dump(), webPort, 4000);
	if (!resp.connected) {
		outError = resp.error;
		return false;
	}
	return resp.statusCode == 200;
}

bool SunshineApi::unpairClient(const SunshineCredentials &creds, const std::string &uuid, std::string &outError,
			       uint16_t webPort)
{
	json body;
	body["uuid"] = uuid;
	auto resp = loopbackRequest(L"POST", L"/api/clients/unpair", creds, body.dump(), webPort, 4000);
	if (!resp.connected) {
		outError = resp.error;
		return false;
	}
	try {
		json j = json::parse(resp.body);
		if (j.value("status", false))
			return true;
	} catch (...) {
	}
	outError = "Could not unpair device (HTTP " + std::to_string(resp.statusCode) + ").";
	return false;
}

bool SunshineApi::testCredentials(const SunshineCredentials &creds, std::string &outError, uint16_t webPort)
{
	auto resp = loopbackRequest(L"GET", L"/api/pin", creds, "", webPort, 4000);
	if (!resp.connected) {
		outError = "Local Sunshine is not running yet.";
		return false;
	}
	if (resp.statusCode == 401 || resp.statusCode == 403) {
		outError = "Wrong Sunshine username or password.";
		return false;
	}
	if (resp.statusCode == 200) {
		return true;
	}
	outError = "Sunshine returned HTTP " + std::to_string(resp.statusCode);
	return false;
}

} // namespace moonlight_sender
