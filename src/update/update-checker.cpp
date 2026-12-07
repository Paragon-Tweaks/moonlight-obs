/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 Tulantro LLC (Paragon Tweaks)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "update-checker.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>
#endif

using json = nlohmann::json;

namespace moonlight_obs {

namespace {

struct SemverParts {
	int major = 0;
	int minor = 0;
	int patch = 0;
	std::string prerelease;
	bool valid = false;
};

SemverParts parseSemver(const std::string &raw)
{
	SemverParts out;
	std::string s = UpdateChecker::normalizeVersion(raw);
	if (s.empty()) {
		return out;
	}

	// Strip build metadata (+...)
	size_t plus = s.find('+');
	if (plus != std::string::npos) {
		s.resize(plus);
	}

	// Split prerelease (-...)
	size_t dash = s.find('-');
	if (dash != std::string::npos) {
		out.prerelease = s.substr(dash + 1);
		s.resize(dash);
	}

	std::istringstream iss(s);
	std::string tok;
	std::vector<int> nums;
	while (std::getline(iss, tok, '.')) {
		if (tok.empty()) {
			return out;
		}
		for (char c : tok) {
			if (!std::isdigit(static_cast<unsigned char>(c))) {
				return out;
			}
		}
		try {
			nums.push_back(std::stoi(tok));
		} catch (...) {
			return out;
		}
	}

	if (nums.empty()) {
		return out;
	}
	out.major = nums[0];
	out.minor = nums.size() > 1 ? nums[1] : 0;
	out.patch = nums.size() > 2 ? nums[2] : 0;
	out.valid = true;
	return out;
}

std::string toLowerCopy(std::string s)
{
	std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return s;
}

bool endsWithInsensitive(const std::string &s, const std::string &suffix)
{
	if (s.size() < suffix.size()) {
		return false;
	}
	return toLowerCopy(s.substr(s.size() - suffix.size())) == toLowerCopy(suffix);
}

#ifdef _WIN32

std::wstring utf8ToWide(const std::string &s)
{
	if (s.empty()) {
		return {};
	}
	int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
	if (len <= 0) {
		return {};
	}
	std::wstring out(static_cast<size_t>(len), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
	return out;
}

bool winHttpGetToString(const std::string &url, const std::string &userAgent, int timeoutMs, int &outStatusCode,
			std::string &outBody, std::string &outError)
{
	outStatusCode = 0;
	outBody.clear();

	std::wstring wUrl = utf8ToWide(url);
	URL_COMPONENTS uc = {};
	uc.dwStructSize = sizeof(uc);
	wchar_t hostBuf[256] = {};
	wchar_t pathBuf[2048] = {};
	uc.lpszHostName = hostBuf;
	uc.dwHostNameLength = static_cast<DWORD>(sizeof(hostBuf) / sizeof(wchar_t));
	uc.lpszUrlPath = pathBuf;
	uc.dwUrlPathLength = static_cast<DWORD>(sizeof(pathBuf) / sizeof(wchar_t));

	if (!WinHttpCrackUrl(wUrl.c_str(), static_cast<DWORD>(wUrl.size()), 0, &uc)) {
		outError = "Invalid update URL";
		return false;
	}

	HINTERNET hSession = WinHttpOpen(utf8ToWide(userAgent).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
					 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	if (!hSession) {
		outError = "WinHttpOpen failed";
		return false;
	}

	WinHttpSetTimeouts(hSession, timeoutMs, timeoutMs, timeoutMs, timeoutMs);

	HINTERNET hConnect = WinHttpConnect(hSession, hostBuf, uc.nPort, 0);
	if (!hConnect) {
		WinHttpCloseHandle(hSession);
		outError = "Failed to connect to GitHub";
		return false;
	}

	DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
	HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", pathBuf, nullptr, WINHTTP_NO_REFERER,
						WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
	if (!hRequest) {
		WinHttpCloseHandle(hConnect);
		WinHttpCloseHandle(hSession);
		outError = "WinHttpOpenRequest failed";
		return false;
	}

	// Ensure GitHub API receives JSON + Accept header and follows redirects automatically
	const wchar_t *headers = L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n";
	DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
	WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

	bool ok = false;
	if (WinHttpSendRequest(hRequest, headers, static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
	    WinHttpReceiveResponse(hRequest, nullptr)) {
		DWORD status = 0;
		DWORD statusSz = sizeof(status);
		if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
					WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSz, WINHTTP_NO_HEADER_INDEX)) {
			outStatusCode = static_cast<int>(status);
		}

		char buf[8192];
		for (;;) {
			DWORD avail = 0;
			if (!WinHttpQueryDataAvailable(hRequest, &avail) || avail == 0) {
				break;
			}
			DWORD toRead = std::min<DWORD>(avail, sizeof(buf));
			DWORD bytesRead = 0;
			if (!WinHttpReadData(hRequest, buf, toRead, &bytesRead) || bytesRead == 0) {
				break;
			}
			outBody.append(buf, bytesRead);
		}
		ok = true;
	} else {
		DWORD err = GetLastError();
		outError = "Network error checking GitHub (WinHTTP error " + std::to_string(err) + ")";
	}

	WinHttpCloseHandle(hRequest);
	WinHttpCloseHandle(hConnect);
	WinHttpCloseHandle(hSession);
	return ok;
}

#endif // _WIN32

} // namespace

std::string UpdateChecker::normalizeVersion(const std::string &ver)
{
	std::string s = ver;
	while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
		s.erase(s.begin());
	}
	while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
		s.pop_back();
	}
	if (!s.empty() && (s.front() == 'v' || s.front() == 'V')) {
		s.erase(s.begin());
	}
	return s;
}

int UpdateChecker::compareSemver(const std::string &a, const std::string &b)
{
	SemverParts pa = parseSemver(a);
	SemverParts pb = parseSemver(b);
	if (!pa.valid || !pb.valid) {
		std::string na = normalizeVersion(a);
		std::string nb = normalizeVersion(b);
		if (na == nb)
			return 0;
		return na < nb ? -1 : 1;
	}
	if (pa.major != pb.major)
		return pa.major < pb.major ? -1 : 1;
	if (pa.minor != pb.minor)
		return pa.minor < pb.minor ? -1 : 1;
	if (pa.patch != pb.patch)
		return pa.patch < pb.patch ? -1 : 1;

	// Stable release > prerelease (e.g. 0.2.0 > 0.2.0-beta.1)
	if (pa.prerelease.empty() && !pb.prerelease.empty())
		return 1;
	if (!pa.prerelease.empty() && pb.prerelease.empty())
		return -1;
	if (pa.prerelease == pb.prerelease)
		return 0;
	return pa.prerelease < pb.prerelease ? -1 : 1;
}

bool UpdateChecker::shouldPromptOnStartup(const std::string &currentVersion, const std::string &latestVersion,
					  const std::string &dismissedVersion)
{
	std::string normLatest = normalizeVersion(latestVersion);
	std::string normDismissed = normalizeVersion(dismissedVersion);
	if (normLatest.empty()) {
		return false;
	}
	if (compareSemver(normLatest, currentVersion) <= 0) {
		return false;
	}
	// If user dismissed this exact version (or an even newer one), stay silent until a newer version ships.
	if (!normDismissed.empty() && compareSemver(normLatest, normDismissed) <= 0) {
		return false;
	}
	return true;
}

bool UpdateChecker::parseGitHubReleaseJson(const std::string &jsonBody, ReleaseInfo &outInfo)
{
	try {
		json j = json::parse(jsonBody);
		if (!j.is_object()) {
			return false;
		}
		if (j.value("draft", false)) {
			return false;
		}

		outInfo.tagName = j.value("tag_name", "");
		outInfo.version = normalizeVersion(outInfo.tagName);
		if (outInfo.version.empty()) {
			return false;
		}
		outInfo.title = j.value("name", "");
		if (outInfo.title.empty()) {
			outInfo.title = "Moonlight OBS " + outInfo.tagName;
		}
		outInfo.releaseNotes = j.value("body", "");
		outInfo.htmlUrl = j.value("html_url", std::string(kReleasesPageUrl));
		outInfo.installerUrl.clear();
		outInfo.installerFileName.clear();
		outInfo.installerSize = 0;

		if (j.contains("assets") && j["assets"].is_array()) {
			for (const auto &asset : j["assets"]) {
				std::string name = asset.value("name", "");
				std::string dlUrl = asset.value("browser_download_url", "");
				if (dlUrl.empty()) {
					continue;
				}
				// Prefer Windows Inno Setup .exe installer
				if (endsWithInsensitive(name, ".exe")) {
					outInfo.installerUrl = dlUrl;
					outInfo.installerFileName = name;
					outInfo.installerSize = asset.value("size", static_cast<uint64_t>(0));
					break;
				}
			}
		}
		return true;
	} catch (...) {
		return false;
	}
}

UpdateCheckResult UpdateChecker::checkForUpdates(const std::string &currentVersion, const std::string &githubRepo)
{
	UpdateCheckResult res;
	res.currentVersion = normalizeVersion(currentVersion);

#ifdef _WIN32
	std::string url = "https://api.github.com/repos/" + githubRepo + "/releases/latest";
	std::string ua = "moonlight-obs/" + res.currentVersion + " (Paragon Tweaks)";
	int statusCode = 0;
	std::string body;
	std::string err;

	if (!winHttpGetToString(url, ua, 8000, statusCode, body, err)) {
		res.status = UpdateCheckStatus::Error;
		res.errorMessage = err;
		return res;
	}

	if (statusCode == 404) {
		res.status = UpdateCheckStatus::UpToDate;
		res.errorMessage = "No published releases found yet.";
		return res;
	}
	if (statusCode != 200) {
		res.status = UpdateCheckStatus::Error;
		res.errorMessage = "GitHub returned HTTP " + std::to_string(statusCode);
		return res;
	}

	if (!parseGitHubReleaseJson(body, res.latest)) {
		res.status = UpdateCheckStatus::Error;
		res.errorMessage = "Could not parse GitHub release metadata.";
		return res;
	}

	if (compareSemver(res.latest.version, res.currentVersion) > 0) {
		res.status = UpdateCheckStatus::UpdateAvailable;
	} else {
		res.status = UpdateCheckStatus::UpToDate;
	}
	return res;
#else
	(void)githubRepo;
	res.status = UpdateCheckStatus::Error;
	res.errorMessage = "Automatic update checks are currently implemented for Windows.";
	return res;
#endif
}

bool UpdateChecker::downloadFile(const std::string &url, const std::string &destFilePath,
				 const std::string &userAgent, DownloadProgressCallback progressCb,
				 const std::atomic<bool> *cancelFlag, std::string &outError)
{
#ifdef _WIN32
	std::wstring wUrl = utf8ToWide(url);
	URL_COMPONENTS uc = {};
	uc.dwStructSize = sizeof(uc);
	wchar_t hostBuf[256] = {};
	wchar_t pathBuf[2048] = {};
	uc.lpszHostName = hostBuf;
	uc.dwHostNameLength = static_cast<DWORD>(sizeof(hostBuf) / sizeof(wchar_t));
	uc.lpszUrlPath = pathBuf;
	uc.dwUrlPathLength = static_cast<DWORD>(sizeof(pathBuf) / sizeof(wchar_t));

	if (!WinHttpCrackUrl(wUrl.c_str(), static_cast<DWORD>(wUrl.size()), 0, &uc)) {
		outError = "Invalid download URL";
		return false;
	}

	HINTERNET hSession = WinHttpOpen(utf8ToWide(userAgent).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
					 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	if (!hSession) {
		outError = "WinHttpOpen failed";
		return false;
	}
	WinHttpSetTimeouts(hSession, 15000, 15000, 30000, 30000);

	HINTERNET hConnect = WinHttpConnect(hSession, hostBuf, uc.nPort, 0);
	if (!hConnect) {
		WinHttpCloseHandle(hSession);
		outError = "Failed to connect to download host";
		return false;
	}

	DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
	HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", pathBuf, nullptr, WINHTTP_NO_REFERER,
						WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
	if (!hRequest) {
		WinHttpCloseHandle(hConnect);
		WinHttpCloseHandle(hSession);
		outError = "WinHttpOpenRequest failed";
		return false;
	}

	DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
	WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

	bool ok = false;
	if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
	    WinHttpReceiveResponse(hRequest, nullptr)) {
		DWORD status = 0;
		DWORD statusSz = sizeof(status);
		WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
				    WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSz, WINHTTP_NO_HEADER_INDEX);

		if (status != 200) {
			outError = "Download failed with HTTP " + std::to_string(status);
		} else {
			uint64_t totalSize = 0;
			wchar_t clBuf[64] = {};
			DWORD clSz = sizeof(clBuf);
			if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
						clBuf, &clSz, WINHTTP_NO_HEADER_INDEX)) {
				totalSize = _wcstoui64(clBuf, nullptr, 10);
			}

			std::ofstream out(std::filesystem::path(utf8ToWide(destFilePath)),
					  std::ios::binary | std::ios::trunc);
			if (!out.is_open()) {
				outError = "Failed to open temporary file for writing";
			} else {
				uint64_t downloaded = 0;
				char buf[16384];
				bool cancelled = false;
				bool writeErr = false;

				for (;;) {
					if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
						cancelled = true;
						break;
					}
					DWORD avail = 0;
					if (!WinHttpQueryDataAvailable(hRequest, &avail) || avail == 0) {
						break;
					}
					DWORD toRead = std::min<DWORD>(avail, sizeof(buf));
					DWORD bytesRead = 0;
					if (!WinHttpReadData(hRequest, buf, toRead, &bytesRead) || bytesRead == 0) {
						break;
					}
					out.write(buf, bytesRead);
					if (!out.good()) {
						writeErr = true;
						break;
					}
					downloaded += bytesRead;
					if (progressCb) {
						progressCb(downloaded, totalSize);
					}
				}
				out.flush();
				out.close();

				if (cancelled) {
					outError = "Download cancelled";
					std::error_code ec;
					std::filesystem::remove(std::filesystem::path(utf8ToWide(destFilePath)), ec);
				} else if (writeErr) {
					outError = "Disk write error while saving installer";
					std::error_code ec;
					std::filesystem::remove(std::filesystem::path(utf8ToWide(destFilePath)), ec);
				} else {
					ok = true;
				}
			}
		}
	} else {
		outError = "Download request failed (WinHTTP error " + std::to_string(GetLastError()) + ")";
	}

	WinHttpCloseHandle(hRequest);
	WinHttpCloseHandle(hConnect);
	WinHttpCloseHandle(hSession);
	return ok;
#else
	(void)url;
	(void)destFilePath;
	(void)userAgent;
	(void)progressCb;
	(void)cancelFlag;
	outError = "Direct installer download is supported on Windows.";
	return false;
#endif
}

} // namespace moonlight_obs
