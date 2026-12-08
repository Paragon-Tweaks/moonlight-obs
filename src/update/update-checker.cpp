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
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <aclapi.h>
#include <bcrypt.h>
#include <sddl.h>
#include <softpub.h>
#include <wincrypt.h>
#include <winhttp.h>
#include <wintrust.h>
#elif defined(MOONLIGHT_WITH_CURL)
#include <curl/curl.h>
#include <mutex>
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

std::string wideToUtf8(const std::wstring &w)
{
	if (w.empty()) {
		return {};
	}
	int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
	if (len <= 0) {
		return {};
	}
	std::string out(static_cast<size_t>(len), '\0');
	WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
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

	// Ensure GitHub API receives JSON + Accept header; follow redirects but never downgrade HTTPS -> HTTP
	const wchar_t *headers = L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n";
	DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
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
			if (outBody.size() + bytesRead > (4u * 1024u * 1024u)) {
				outError = "GitHub response too large";
				break;
			}
			outBody.append(buf, bytesRead);
		}
		ok = outError.empty();
	} else {
		DWORD err = GetLastError();
		outError = "Network error checking GitHub (WinHTTP error " + std::to_string(err) + ")";
	}

	WinHttpCloseHandle(hRequest);
	WinHttpCloseHandle(hConnect);
	WinHttpCloseHandle(hSession);
	return ok;
}

#elif defined(MOONLIGHT_WITH_CURL)

struct CurlWriteCtx {
	std::string *body = nullptr;
	bool tooLarge = false;
};

size_t curlWriteCallback(char *ptr, size_t size, size_t nmemb, void *userdata)
{
	auto *ctx = static_cast<CurlWriteCtx *>(userdata);
	if (!ctx || !ctx->body) {
		return 0;
	}
	size_t bytes = size * nmemb;
	if (ctx->body->size() + bytes > (4u * 1024u * 1024u)) {
		ctx->tooLarge = true;
		return 0;
	}
	ctx->body->append(ptr, bytes);
	return bytes;
}

bool curlHttpsGetToString(const std::string &url, const std::string &userAgent, int timeoutMs, int &outStatusCode,
			  std::string &outBody, std::string &outError)
{
	static std::once_flag s_curlInit;
	std::call_once(s_curlInit, []() { curl_global_init(CURL_GLOBAL_DEFAULT); });

	outStatusCode = 0;
	outBody.clear();

	CURL *curl = curl_easy_init();
	if (!curl) {
		outError = "curl_easy_init failed";
		return false;
	}

	struct curl_slist *headers = nullptr;
	headers = curl_slist_append(headers, "Accept: application/vnd.github+json");
	headers = curl_slist_append(headers, "X-GitHub-Api-Version: 2022-11-28");

	CurlWriteCtx writeCtx{&outBody, false};
	curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
	curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
	curl_easy_setopt(curl, CURLOPT_USERAGENT, userAgent.c_str());
	curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
	curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, static_cast<long>(timeoutMs));
	curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(timeoutMs));
	curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
#if LIBCURL_VERSION_NUM >= 0x075500
	curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "https");
#else
	curl_easy_setopt(curl, CURLOPT_PROTOCOLS, CURLPROTO_HTTPS);
	curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS, CURLPROTO_HTTPS);
#endif
	curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteCallback);
	curl_easy_setopt(curl, CURLOPT_WRITEDATA, &writeCtx);

	CURLcode rc = curl_easy_perform(curl);
	bool ok = false;
	if (rc == CURLE_OK) {
		long code = 0;
		curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
		outStatusCode = static_cast<int>(code);
		ok = true;
	} else if (writeCtx.tooLarge) {
		outError = "GitHub response too large";
	} else {
		outError = std::string("Network error checking GitHub (") + curl_easy_strerror(rc) + ")";
	}

	curl_slist_free_all(headers);
	curl_easy_cleanup(curl);
	return ok;
}

#endif // _WIN32 / MOONLIGHT_WITH_CURL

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

namespace {

bool startsWith(const std::string &s, const std::string &prefix)
{
	return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

// Rejects control chars, whitespace, backslashes, and null bytes anywhere in the URL, plus
// percent-encoded separators/dots (%2e, %2f, %5c) in the authority/path before '?' or '#'
// (query strings legitimately carry encoded MIME types such as application%2Foctet-stream on GitHub SAS URLs).
bool hasUnsafeUrlChars(const std::string &url)
{
	for (unsigned char c : url) {
		if (c <= 0x20 || c == 0x7F || c == '\\' || c == '"' || c == '<' || c == '>' || c == '`' || c == '{' ||
		    c == '}' || c == '|' || c == '^') {
			return true;
		}
	}
	std::string lowAll = toLowerCopy(url);
	if (lowAll.find("%00") != std::string::npos) {
		return true;
	}
	std::string beforeQuery = lowAll.substr(0, lowAll.find_first_of("?#"));
	return beforeQuery.find("%2e") != std::string::npos || beforeQuery.find("%2f") != std::string::npos ||
	       beforeQuery.find("%5c") != std::string::npos;
}

bool isValidRepoSlug(const std::string &repo)
{
	size_t slash = repo.find('/');
	if (repo.empty() || slash == std::string::npos || slash == 0 || slash + 1 >= repo.size() ||
	    repo.find('/', slash + 1) != std::string::npos) {
		return false;
	}
	for (char c : repo) {
		if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.' || c == '/')) {
			return false;
		}
	}
	return repo.find("..") == std::string::npos;
}

} // namespace

bool UpdateChecker::isTrustedDownloadUrl(const std::string &url)
{
	static const char *kPrefix = "https://";
	if (!startsWith(toLowerCopy(url), kPrefix) || hasUnsafeUrlChars(url)) {
		return false;
	}
	std::string rest = url.substr(std::strlen(kPrefix));
	size_t pathStart = rest.find_first_of("/?#");
	std::string authority = toLowerCopy(rest.substr(0, pathStart));
	if (authority.empty() || authority.find('@') != std::string::npos) {
		return false; // no embedded credentials / userinfo host confusion
	}
	// Only the default HTTPS port is allowed
	if (authority.size() > 4 && authority.compare(authority.size() - 4, 4, ":443") == 0) {
		authority.resize(authority.size() - 4);
	}
	if (authority.find(':') != std::string::npos) {
		return false;
	}
	static const char *kTrustedHosts[] = {
		"github.com",
		"objects.githubusercontent.com",
		"release-assets.githubusercontent.com",
		"github-releases.githubusercontent.com",
	};
	for (const char *h : kTrustedHosts) {
		if (authority == h) {
			if (pathStart == std::string::npos) {
				return true;
			}
			std::string path = rest.substr(pathStart);
			size_t q = path.find_first_of("?#");
			std::string pathOnly = path.substr(0, q);
			return pathOnly.find("/../") == std::string::npos && pathOnly.find("/./") == std::string::npos &&
			       !(pathOnly.size() >= 3 && pathOnly.compare(pathOnly.size() - 3, 3, "/..") == 0);
		}
	}
	return false;
}

bool UpdateChecker::isTrustedInstallerUrl(const std::string &url, const std::string &githubRepo)
{
	if (!isValidRepoSlug(githubRepo) || !isTrustedDownloadUrl(url)) {
		return false;
	}
	std::string prefix = "https://github.com/" + githubRepo + "/releases/download/";
	if (!startsWith(toLowerCopy(url), toLowerCopy(prefix))) {
		return false;
	}
	std::string tail = url.substr(prefix.size());
	if (tail.find_first_of("?#") != std::string::npos) {
		return false;
	}
	// Expect exactly "<tag>/<asset>.exe" with no traversal segments
	size_t slash = tail.find('/');
	if (slash == std::string::npos || slash == 0 || tail.find('/', slash + 1) != std::string::npos) {
		return false;
	}
	std::string tag = tail.substr(0, slash);
	std::string asset = tail.substr(slash + 1);
	if (tag == "." || tag == ".." || asset.empty() || asset == "." || asset == "..") {
		return false;
	}
	return endsWithInsensitive(asset, ".exe");
}

bool UpdateChecker::isTrustedReleasePageUrl(const std::string &url, const std::string &githubRepo)
{
	if (!isValidRepoSlug(githubRepo) || !isTrustedDownloadUrl(url)) {
		return false;
	}
	std::string prefix = "https://github.com/" + githubRepo;
	std::string low = toLowerCopy(url);
	std::string lowPrefix = toLowerCopy(prefix);
	return low == lowPrefix || startsWith(low, lowPrefix + "/");
}

std::string UpdateChecker::sanitizeInstallerFileName(const std::string &name)
{
	if (name.empty() || name.size() > 128 || name.front() == '.' || name.find("..") != std::string::npos ||
	    !endsWithInsensitive(name, ".exe")) {
		return kSafeInstallerFileName;
	}
	for (char c : name) {
		if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '_' || c == '-')) {
			return kSafeInstallerFileName;
		}
	}
	return name;
}

bool UpdateChecker::verifyInstallerSignature(const std::string &filePath, std::string &outError)
{
	return verifyInstallerSignatureHandle(filePath, nullptr, outError);
}

bool UpdateChecker::verifyInstallerSignatureHandle(const std::string &filePath, void *fileHandle, std::string &outError)
{
#ifdef _WIN32
	std::wstring wPath = utf8ToWide(filePath);
	if (wPath.empty()) {
		outError = "Invalid installer path";
		return false;
	}

	WINTRUST_FILE_INFO fileInfo = {};
	fileInfo.cbStruct = sizeof(fileInfo);
	fileInfo.pcwszFilePath = wPath.c_str();
	if (fileHandle && fileHandle != INVALID_HANDLE_VALUE) {
		LARGE_INTEGER zero = {};
		SetFilePointerEx(static_cast<HANDLE>(fileHandle), zero, nullptr, FILE_BEGIN);
		fileInfo.hFile = static_cast<HANDLE>(fileHandle);
	}

	GUID policy = WINTRUST_ACTION_GENERIC_VERIFY_V2;
	WINTRUST_DATA wtd = {};
	wtd.cbStruct = sizeof(wtd);
	wtd.dwUIChoice = WTD_UI_NONE;
	wtd.fdwRevocationChecks = WTD_REVOKE_WHOLECHAIN;
	wtd.dwUnionChoice = WTD_CHOICE_FILE;
	wtd.pFile = &fileInfo;
	wtd.dwStateAction = WTD_STATEACTION_VERIFY;
	wtd.dwProvFlags = WTD_REVOCATION_CHECK_CHAIN;

	LONG status = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &policy, &wtd);
	bool ok = false;
	if (status != ERROR_SUCCESS) {
		char hex[16] = {};
		std::snprintf(hex, sizeof(hex), "0x%08lX", static_cast<unsigned long>(status));
		outError = std::string("Installer signature verification failed (") + hex + ")";
	} else {
		CRYPT_PROVIDER_DATA *provData = WTHelperProvDataFromStateData(wtd.hWVTStateData);
		CRYPT_PROVIDER_SGNR *signer = provData ? WTHelperGetProvSignerFromChain(provData, 0, FALSE, 0) : nullptr;
		PCCERT_CONTEXT leaf = (signer && signer->csCertChain > 0 && signer->pasCertChain)
					      ? signer->pasCertChain[0].pCert
					      : nullptr;
		if (!leaf) {
			outError = "Installer signer certificate not found";
		} else {
			auto extractAttr = [&](const char *oid) -> std::string {
				DWORD len = CertGetNameStringW(leaf, CERT_NAME_ATTR_TYPE, 0,
							       const_cast<char *>(oid), nullptr, 0);
				if (len <= 1) {
					return {};
				}
				std::wstring wbuf(len, L'\0');
				CertGetNameStringW(leaf, CERT_NAME_ATTR_TYPE, 0, const_cast<char *>(oid),
						   wbuf.data(), len);
				wbuf.resize(len - 1);
				return wideToUtf8(wbuf);
			};

			std::string cn = extractAttr(szOID_COMMON_NAME);
			std::string org = extractAttr(szOID_ORGANIZATION_NAME);
			static const char *kTrustedSigners[] = {"London Green", "Tulantro LLC", "Paragon Tweaks"};
			for (const char *t : kTrustedSigners) {
				if (cn == t || org == t) {
					ok = true;
					break;
				}
			}
			if (!ok) {
				outError = "Installer is signed by an unexpected publisher";
			}
		}
	}

	wtd.dwStateAction = WTD_STATEACTION_CLOSE;
	WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &policy, &wtd);
	return ok;
#else
	(void)filePath;
	(void)fileHandle;
	outError = "Installer signature verification is only supported on Windows.";
	return false;
#endif
}

bool UpdateChecker::parseGitHubReleaseJson(const std::string &jsonBody, ReleaseInfo &outInfo,
					   const std::string &githubRepo)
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
		if (!isTrustedReleasePageUrl(outInfo.htmlUrl, githubRepo)) {
			outInfo.htmlUrl = isValidRepoSlug(githubRepo) ? ("https://github.com/" + githubRepo + "/releases")
								      : std::string(kReleasesPageUrl);
		}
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
				// Only accept installers served from this repo's GitHub Releases over HTTPS
				if (endsWithInsensitive(name, ".exe") && isTrustedInstallerUrl(dlUrl, githubRepo)) {
					outInfo.installerUrl = dlUrl;
					outInfo.installerFileName = sanitizeInstallerFileName(name);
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

#if defined(_WIN32) || defined(MOONLIGHT_WITH_CURL)
	std::string url = "https://api.github.com/repos/" + githubRepo + "/releases/latest";
	std::string ua = "moonlight-obs/" + res.currentVersion + " (Paragon Tweaks)";
	int statusCode = 0;
	std::string body;
	std::string err;

#ifdef _WIN32
	bool fetched = winHttpGetToString(url, ua, 8000, statusCode, body, err);
#else
	bool fetched = curlHttpsGetToString(url, ua, 8000, statusCode, body, err);
#endif
	if (!fetched) {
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

	if (!parseGitHubReleaseJson(body, res.latest, githubRepo)) {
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
	res.errorMessage = "Automatic update checks are not enabled in this build.";
	return res;
#endif
}

bool UpdateChecker::downloadFile(const std::string &url, const std::string &destFilePath,
				 const std::string &userAgent, DownloadProgressCallback progressCb,
				 const std::atomic<bool> *cancelFlag, std::string &outError)
{
#ifdef _WIN32
	if (!isTrustedDownloadUrl(url)) {
		outError = "Refusing to download update from an untrusted URL";
		return false;
	}

	HINTERNET hSession = WinHttpOpen(utf8ToWide(userAgent).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
					 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	if (!hSession) {
		outError = "WinHttpOpen failed";
		return false;
	}
	WinHttpSetTimeouts(hSession, 15000, 15000, 30000, 30000);

	// Follow redirects manually so EVERY hop is validated: HTTPS only, trusted GitHub download hosts only.
	HINTERNET hConnect = nullptr;
	HINTERNET hRequest = nullptr;
	std::string currentUrl = url;
	bool received = false;
	for (int hop = 0; hop < 8 && !received; ++hop) {
		if (!isTrustedDownloadUrl(currentUrl)) {
			outError = "Update download was redirected to an untrusted location";
			break;
		}
		std::wstring wUrl = utf8ToWide(currentUrl);
		URL_COMPONENTS uc = {};
		uc.dwStructSize = sizeof(uc);
		uc.dwSchemeLength = static_cast<DWORD>(-1);
		uc.dwHostNameLength = static_cast<DWORD>(-1);
		uc.dwUrlPathLength = static_cast<DWORD>(-1);
		uc.dwExtraInfoLength = static_cast<DWORD>(-1);
		if (!WinHttpCrackUrl(wUrl.c_str(), static_cast<DWORD>(wUrl.size()), 0, &uc) ||
		    uc.nScheme != INTERNET_SCHEME_HTTPS || !uc.lpszHostName || uc.dwHostNameLength == 0) {
			outError = "Invalid download URL";
			break;
		}
		std::wstring host(uc.lpszHostName, uc.dwHostNameLength);
		std::wstring path = (uc.lpszUrlPath && uc.dwUrlPathLength) ? std::wstring(uc.lpszUrlPath, uc.dwUrlPathLength)
									   : std::wstring(L"/");
		if (uc.lpszExtraInfo && uc.dwExtraInfoLength) {
			path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
		}

		hConnect = WinHttpConnect(hSession, host.c_str(), uc.nPort, 0);
		if (!hConnect) {
			outError = "Failed to connect to download host";
			break;
		}
		hRequest = WinHttpOpenRequest(hConnect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
					      WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
		if (!hRequest) {
			outError = "WinHttpOpenRequest failed";
			break;
		}
		DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
		WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

		if (!WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
		    !WinHttpReceiveResponse(hRequest, nullptr)) {
			outError = "Download request failed (WinHTTP error " + std::to_string(GetLastError()) + ")";
			break;
		}

		DWORD hopStatus = 0;
		DWORD hopStatusSz = sizeof(hopStatus);
		WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
				    WINHTTP_HEADER_NAME_BY_INDEX, &hopStatus, &hopStatusSz, WINHTTP_NO_HEADER_INDEX);
		if (hopStatus == 301 || hopStatus == 302 || hopStatus == 303 || hopStatus == 307 || hopStatus == 308) {
			DWORD locBytes = 0;
			WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
					    WINHTTP_NO_OUTPUT_BUFFER, &locBytes, WINHTTP_NO_HEADER_INDEX);
			std::wstring location;
			if (locBytes > 0 && locBytes < 64 * 1024) {
				location.resize(locBytes / sizeof(wchar_t) + 1);
				if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
							location.data(), &locBytes, WINHTTP_NO_HEADER_INDEX)) {
					location.resize(locBytes / sizeof(wchar_t));
					while (!location.empty() && location.back() == L'\0') {
						location.pop_back();
					}
				} else {
					location.clear();
				}
			}
			WinHttpCloseHandle(hRequest);
			WinHttpCloseHandle(hConnect);
			hRequest = nullptr;
			hConnect = nullptr;
			if (location.empty()) {
				outError = "Download redirect without a location";
				break;
			}
			// Only absolute HTTPS redirect targets are accepted (validated at the top of the next hop)
			currentUrl = wideToUtf8(location);
			continue;
		}
		received = true;
	}

	bool ok = false;
	if (received) {
		DWORD status = 0;
		DWORD statusSz = sizeof(status);
		WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
				    WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSz, WINHTTP_NO_HEADER_INDEX);

		if (status != 200) {
			outError = "Download failed with HTTP " + std::to_string(status);
		} else {
			uint64_t totalSize = 0;
			bool hasContentLength = false;
			wchar_t clBuf[64] = {};
			DWORD clSz = sizeof(clBuf);
			if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
						clBuf, &clSz, WINHTTP_NO_HEADER_INDEX) &&
			    clBuf[0] != L'\0') {
				totalSize = _wcstoui64(clBuf, nullptr, 10);
				hasContentLength = true;
			}

			if (hasContentLength && totalSize > kMaxInstallerBytes) {
				outError = "Installer download exceeds maximum allowed size";
			} else {
				std::ofstream out(std::filesystem::path(utf8ToWide(destFilePath)),
						  std::ios::binary | std::ios::trunc);
				if (!out.is_open()) {
					outError = "Failed to open temporary file for writing";
				} else {
					uint64_t downloaded = 0;
					char buf[16384];
					bool cancelled = false;
					bool writeErr = false;
					bool readErr = false;
					bool sizeExceeded = false;

					for (;;) {
						if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
							cancelled = true;
							break;
						}
						DWORD avail = 0;
						if (!WinHttpQueryDataAvailable(hRequest, &avail)) {
							readErr = true;
							break;
						}
						if (avail == 0) {
							break;
						}
						DWORD toRead = std::min<DWORD>(avail, sizeof(buf));
						DWORD bytesRead = 0;
						if (!WinHttpReadData(hRequest, buf, toRead, &bytesRead)) {
							readErr = true;
							break;
						}
						if (bytesRead == 0) {
							break;
						}
						if (downloaded + bytesRead > kMaxInstallerBytes) {
							sizeExceeded = true;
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
					} else if (sizeExceeded) {
						outError = "Installer download exceeded maximum allowed size";
						std::error_code ec;
						std::filesystem::remove(std::filesystem::path(utf8ToWide(destFilePath)), ec);
					} else if (writeErr) {
						outError = "Disk write error while saving installer";
						std::error_code ec;
						std::filesystem::remove(std::filesystem::path(utf8ToWide(destFilePath)), ec);
					} else if (readErr || downloaded == 0 ||
						   (hasContentLength && downloaded != totalSize)) {
						outError = "Download was interrupted before completing";
						std::error_code ec;
						std::filesystem::remove(std::filesystem::path(utf8ToWide(destFilePath)), ec);
					} else {
						ok = true;
					}
				}
			}
		}
	} else if (outError.empty()) {
		outError = "Too many download redirects";
	}

	if (hRequest) {
		WinHttpCloseHandle(hRequest);
	}
	if (hConnect) {
		WinHttpCloseHandle(hConnect);
	}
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

bool UpdateChecker::createLockedTempInstallerFile(std::string &outFilePath, void **outWriteHandle,
						  std::string &outError)
{
	outFilePath.clear();
	if (outWriteHandle)
		*outWriteHandle = nullptr;
#ifdef _WIN32
	if (!outWriteHandle) {
		outError = "Internal error: missing output handle";
		return false;
	}
	std::error_code tmpEc;
	std::filesystem::path tmpBase = std::filesystem::temp_directory_path(tmpEc);
	if (tmpEc || tmpBase.empty()) {
		outError = "Could not locate system temporary directory";
		return false;
	}

	// If running elevated, restrict the temp subdirectory DACL strictly to SYSTEM + Administrators (fail closed
	// if token elevation or SDDL construction fails so an elevated download never uses a default writable ACL).
	SECURITY_ATTRIBUTES sa = {};
	sa.nLength = sizeof(sa);
	PSECURITY_DESCRIPTOR sd = nullptr;
	bool useRestrictedDacl = false;
	{
		HANDLE tok = nullptr;
		if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
			outError = "Failed to query process token for temporary directory security";
			return false;
		}
		TOKEN_ELEVATION elev = {};
		DWORD sz = sizeof(elev);
		BOOL gotElev = GetTokenInformation(tok, TokenElevation, &elev, sz, &sz);
		CloseHandle(tok);
		if (!gotElev) {
			outError = "Failed to query process elevation state";
			return false;
		}
		if (elev.TokenIsElevated) {
			if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
				    L"D:P(A;OICI;GA;;;SY)(A;OICI;GA;;;BA)", SDDL_REVISION_1, &sd, nullptr)) {
				outError = "Failed to build restricted security descriptor for elevated update";
				return false;
			}
			sa.lpSecurityDescriptor = sd;
			useRestrictedDacl = true;
		}
	}

	static const wchar_t kHex[] = L"0123456789abcdef";
	bool created = false;
	for (int attempt = 0; attempt < 8; ++attempt) {
		unsigned char rnd[16] = {};
		if (BCryptGenRandom(nullptr, rnd, sizeof(rnd), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
			outError = "Secure random number generator unavailable";
			break;
		}
		std::wstring dirName = L"MoonlightOBS-Upd-";
		dirName.reserve(dirName.size() + 32);
		for (unsigned char b : rnd) {
			dirName.push_back(kHex[(b >> 4) & 0xF]);
			dirName.push_back(kHex[b & 0xF]);
		}
		std::filesystem::path subDir = tmpBase / dirName;
		if (!CreateDirectoryW(subDir.c_str(), useRestrictedDacl ? &sa : nullptr)) {
			if (GetLastError() == ERROR_ALREADY_EXISTS) {
				continue;
			}
			outError = "Failed to create temporary directory for installer";
			break;
		}
		// Reject unexpected reparse point on the freshly created directory
		DWORD dirAttr = GetFileAttributesW(subDir.c_str());
		if (dirAttr == INVALID_FILE_ATTRIBUTES || (dirAttr & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
			RemoveDirectoryW(subDir.c_str());
			outError = "Temporary directory failed safety verification";
			break;
		}
		std::filesystem::path fullPath = subDir / std::filesystem::path(kSafeInstallerFileName);
		// dwShareMode = 0 (exclusive access during download): NO other process can open the file or create
		// a writable section mapping while bytes are being written.
		HANDLE hFile = CreateFileW(fullPath.c_str(),
					   GENERIC_READ | GENERIC_WRITE | FILE_WRITE_ATTRIBUTES, 0, nullptr,
					   CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
		if (hFile == INVALID_HANDLE_VALUE) {
			RemoveDirectoryW(subDir.c_str());
			outError = "Failed to exclusively create temporary installer file";
			break;
		}
		outFilePath = wideToUtf8(fullPath.wstring());
		*outWriteHandle = static_cast<void *>(hFile);
		created = true;
		break;
	}
	if (sd) {
		LocalFree(sd);
	}
	if (!created && outError.empty()) {
		outError = "Failed to allocate unique temporary directory";
	}
	return created;
#else
	(void)outFilePath;
	(void)outWriteHandle;
	outError = "Direct installer download is supported on Windows.";
	return false;
#endif
}

bool UpdateChecker::transitionToReadOnlyLock(void *&inOutHandle, std::string &outError)
{
#ifdef _WIN32
	if (!inOutHandle || inOutHandle == INVALID_HANDLE_VALUE) {
		outError = "Invalid installer file handle";
		return false;
	}
	HANDLE hWrite = static_cast<HANDLE>(inOutHandle);
	if (!FlushFileBuffers(hWrite)) {
		outError = "Failed to flush downloaded installer to disk";
		return false;
	}

	// Capture exact file identity (volume serial + NTFS file index) and path while exclusively locked
	BY_HANDLE_FILE_INFORMATION writeInfo = {};
	if (!GetFileInformationByHandle(hWrite, &writeInfo)) {
		outError = "Failed to query downloaded installer file identity";
		return false;
	}
	std::wstring finalPath(MAX_PATH * 2, L'\0');
	DWORD pathLen = GetFinalPathNameByHandleW(hWrite, finalPath.data(), static_cast<DWORD>(finalPath.size()),
						  FILE_NAME_NORMALIZED);
	if (pathLen == 0 || pathLen >= finalPath.size()) {
		outError = "Failed to resolve downloaded installer path";
		return false;
	}
	finalPath.resize(pathLen);

	// Mark FILE_ATTRIBUTE_READONLY on the handle before dropping exclusive write access, then immediately
	// reopen GENERIC_READ + FILE_SHARE_READ (which allows ShellExecuteW / SEC_IMAGE while blocking concurrent
	// writes/deletes) and verify same NTFS file identity + no reparse point before WinVerifyTrust runs.
	FILE_BASIC_INFO basicInfo = {};
	if (!GetFileInformationByHandleEx(hWrite, FileBasicInfo, &basicInfo, sizeof(basicInfo))) {
		outError = "Failed to read installer file attributes";
		return false;
	}
	basicInfo.FileAttributes = (basicInfo.FileAttributes & ~FILE_ATTRIBUTE_NORMAL) | FILE_ATTRIBUTE_READONLY;
	if (!SetFileInformationByHandle(hWrite, FileBasicInfo, &basicInfo, sizeof(basicInfo))) {
		outError = "Failed to mark installer read-only";
		return false;
	}

	CloseHandle(hWrite);
	inOutHandle = nullptr;

	HANDLE hRead = CreateFileW(finalPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
				   FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
	if (hRead == INVALID_HANDLE_VALUE) {
		outError = "Failed to lock downloaded installer for verification";
		return false;
	}
	BY_HANDLE_FILE_INFORMATION readInfo = {};
	if (!GetFileInformationByHandle(hRead, &readInfo) ||
	    readInfo.dwVolumeSerialNumber != writeInfo.dwVolumeSerialNumber ||
	    readInfo.nFileIndexHigh != writeInfo.nFileIndexHigh ||
	    readInfo.nFileIndexLow != writeInfo.nFileIndexLow ||
	    (readInfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
	    (readInfo.dwFileAttributes & FILE_ATTRIBUTE_READONLY) == 0) {
		CloseHandle(hRead);
		outError = "Downloaded installer file identity changed before verification";
		return false;
	}
	inOutHandle = static_cast<void *>(hRead);
	return true;
#else
	(void)inOutHandle;
	outError = "Direct installer download is supported on Windows.";
	return false;
#endif
}

std::string UpdateChecker::resolveLockedLaunchPath(void *lockedHandle)
{
#ifdef _WIN32
	if (!lockedHandle || lockedHandle == INVALID_HANDLE_VALUE) {
		return {};
	}
	std::wstring buf(MAX_PATH * 2, L'\0');
	DWORD len = GetFinalPathNameByHandleW(static_cast<HANDLE>(lockedHandle), buf.data(),
					      static_cast<DWORD>(buf.size()), FILE_NAME_NORMALIZED);
	if (len >= buf.size()) {
		buf.resize(static_cast<size_t>(len) + 1);
		len = GetFinalPathNameByHandleW(static_cast<HANDLE>(lockedHandle), buf.data(),
						static_cast<DWORD>(buf.size()), FILE_NAME_NORMALIZED);
	}
	if (len == 0 || len >= buf.size()) {
		return {};
	}
	buf.resize(len);
	// Reject UNC / network paths; strip \\?\ prefix only for normal local drive paths (\\?\C:\...)
	if (buf.rfind(L"\\\\?\\UNC\\", 0) == 0 || buf.rfind(L"\\\\", 0) == 0 && buf.rfind(L"\\\\?\\", 0) != 0) {
		return {};
	}
	if (buf.rfind(L"\\\\?\\", 0) == 0 && buf.size() >= 6 && buf[5] == L':') {
		buf.erase(0, 4);
	}
	return wideToUtf8(buf);
#else
	(void)lockedHandle;
	return {};
#endif
}

void UpdateChecker::cleanupTempInstaller(const std::string &filePath, void *&lockedHandle)
{
#ifdef _WIN32
	if (lockedHandle && lockedHandle != INVALID_HANDLE_VALUE) {
		CloseHandle(static_cast<HANDLE>(lockedHandle));
		lockedHandle = nullptr;
	}
	if (!filePath.empty()) {
		std::error_code ec;
		std::wstring wPath = utf8ToWide(filePath);
		SetFileAttributesW(wPath.c_str(), FILE_ATTRIBUTE_NORMAL);
		std::filesystem::path p(wPath);
		std::filesystem::remove(p, ec);
		std::filesystem::path parent = p.parent_path();
		std::wstring parentName = parent.filename().wstring();
		if (parentName.rfind(L"MoonlightOBS-Upd-", 0) == 0) {
			std::filesystem::remove(parent, ec);
		}
	}
#else
	(void)filePath;
	lockedHandle = nullptr;
#endif
}

bool UpdateChecker::downloadInstallerLocked(const std::string &url, const std::string &userAgent,
					    DownloadProgressCallback progressCb, const std::atomic<bool> *cancelFlag,
					    std::string &outFilePath, void **outLockedHandle, std::string &outError)
{
	outFilePath.clear();
	if (outLockedHandle)
		*outLockedHandle = nullptr;
	outError.clear();
#ifdef _WIN32
	if (!outLockedHandle) {
		outError = "Internal error: missing output handle";
		return false;
	}
	if (!isTrustedInstallerUrl(url)) {
		outError = "Refusing to download installer from untrusted URL";
		return false;
	}

	HINTERNET hSession =
		WinHttpOpen(utf8ToWide(userAgent).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
			    WINHTTP_NO_PROXY_BYPASS, 0);
	if (!hSession) {
		outError = "WinHTTP init failed";
		return false;
	}
	WinHttpSetTimeouts(hSession, 10000, 10000, 30000, 30000);

	std::string currentUrl = url;
	HINTERNET hConnect = nullptr;
	HINTERNET hRequest = nullptr;
	bool received = false;

	for (int hop = 0; hop < 8 && !received; ++hop) {
		if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
			outError = "Download cancelled";
			break;
		}
		if (!isTrustedDownloadUrl(currentUrl)) {
			outError = "Blocked redirect to untrusted download host";
			break;
		}

		std::wstring wUrl = utf8ToWide(currentUrl);
		URL_COMPONENTS uc = {};
		uc.dwStructSize = sizeof(uc);
		wchar_t hostBuf[256] = {};
		std::vector<wchar_t> pathBuf(std::max<size_t>(2048, wUrl.size() + 2), L'\0');
		uc.lpszHostName = hostBuf;
		uc.dwHostNameLength = 256;
		uc.lpszUrlPath = pathBuf.data();
		uc.dwUrlPathLength = static_cast<DWORD>(pathBuf.size());
		if (!WinHttpCrackUrl(wUrl.c_str(), 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS) {
			outError = "Invalid HTTPS download URL";
			break;
		}

		hConnect = WinHttpConnect(hSession, hostBuf, uc.nPort ? uc.nPort : INTERNET_DEFAULT_HTTPS_PORT, 0);
		if (!hConnect) {
			outError = "Connection failed";
			break;
		}
		hRequest = WinHttpOpenRequest(hConnect, L"GET", pathBuf.data(), nullptr, WINHTTP_NO_REFERER,
					      WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
		if (!hRequest) {
			outError = "Request creation failed";
			break;
		}

		DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
		WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

		if (!WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
		    !WinHttpReceiveResponse(hRequest, nullptr)) {
			outError = "Failed to receive download response";
			break;
		}

		DWORD status = 0;
		DWORD statusSz = sizeof(status);
		WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
				    WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSz, WINHTTP_NO_HEADER_INDEX);

		if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
			DWORD locLen = 0;
			WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, nullptr,
					    &locLen, WINHTTP_NO_HEADER_INDEX);
			std::wstring location;
			if (locLen > sizeof(wchar_t)) {
				location.resize(locLen / sizeof(wchar_t));
				if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
							location.data(), &locLen, WINHTTP_NO_HEADER_INDEX)) {
					while (!location.empty() && location.back() == L'\0') {
						location.pop_back();
					}
				} else {
					location.clear();
				}
			}
			WinHttpCloseHandle(hRequest);
			WinHttpCloseHandle(hConnect);
			hRequest = nullptr;
			hConnect = nullptr;
			if (location.empty()) {
				outError = "Download redirect without a location";
				break;
			}
			currentUrl = wideToUtf8(location);
			continue;
		}
		received = true;
	}

	bool ok = false;
	void *fileHandle = nullptr;
	std::string tempFilePath;
	if (received) {
		DWORD status = 0;
		DWORD statusSz = sizeof(status);
		WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
				    WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSz, WINHTTP_NO_HEADER_INDEX);

		if (status != 200) {
			outError = "Download failed with HTTP " + std::to_string(status);
		} else {
			uint64_t totalSize = 0;
			bool hasContentLength = false;
			wchar_t clBuf[64] = {};
			DWORD clSz = sizeof(clBuf);
			if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
						clBuf, &clSz, WINHTTP_NO_HEADER_INDEX) &&
			    clBuf[0] != L'\0') {
				totalSize = _wcstoui64(clBuf, nullptr, 10);
				hasContentLength = true;
			}

			if (hasContentLength && totalSize > kMaxInstallerBytes) {
				outError = "Installer download exceeds maximum allowed size";
			} else if (createLockedTempInstallerFile(tempFilePath, &fileHandle, outError)) {
				HANDLE hFile = static_cast<HANDLE>(fileHandle);
				uint64_t downloaded = 0;
				char buf[16384];
				bool cancelled = false;
				bool writeErr = false;
				bool readErr = false;
				bool sizeExceeded = false;

				for (;;) {
					if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
						cancelled = true;
						break;
					}
					DWORD avail = 0;
					if (!WinHttpQueryDataAvailable(hRequest, &avail)) {
						readErr = true;
						break;
					}
					if (avail == 0) {
						break;
					}
					DWORD toRead = std::min<DWORD>(avail, sizeof(buf));
					DWORD bytesRead = 0;
					if (!WinHttpReadData(hRequest, buf, toRead, &bytesRead)) {
						readErr = true;
						break;
					}
					if (bytesRead == 0) {
						break;
					}
					if (downloaded + bytesRead > kMaxInstallerBytes) {
						sizeExceeded = true;
						break;
					}
					DWORD written = 0;
					if (!WriteFile(hFile, buf, bytesRead, &written, nullptr) || written != bytesRead) {
						writeErr = true;
						break;
					}
					downloaded += bytesRead;
					if (progressCb) {
						progressCb(downloaded, totalSize);
					}
				}

				if (cancelled || (cancelFlag && cancelFlag->load(std::memory_order_relaxed))) {
					outError = "Download cancelled";
					cleanupTempInstaller(tempFilePath, fileHandle);
				} else if (sizeExceeded) {
					outError = "Installer download exceeded maximum allowed size";
					cleanupTempInstaller(tempFilePath, fileHandle);
				} else if (writeErr) {
					outError = "Disk write error while saving installer";
					cleanupTempInstaller(tempFilePath, fileHandle);
				} else if (readErr || downloaded == 0 ||
					   (hasContentLength && downloaded != totalSize)) {
					outError = "Download was interrupted before completing";
					cleanupTempInstaller(tempFilePath, fileHandle);
				} else if (!transitionToReadOnlyLock(fileHandle, outError)) {
					cleanupTempInstaller(tempFilePath, fileHandle);
				} else {
					outFilePath = tempFilePath;
					*outLockedHandle = fileHandle;
					ok = true;
				}
			}
		}
	} else if (outError.empty()) {
		outError = "Too many download redirects";
	}

	if (hRequest) {
		WinHttpCloseHandle(hRequest);
	}
	if (hConnect) {
		WinHttpCloseHandle(hConnect);
	}
	WinHttpCloseHandle(hSession);
	return ok;
#else
	(void)url;
	(void)userAgent;
	(void)progressCb;
	(void)cancelFlag;
	outError = "Direct installer download is supported on Windows.";
	return false;
#endif
}

} // namespace moonlight_obs
