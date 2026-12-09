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
#include <aclapi.h>
#include <bcrypt.h>
#include <dpapi.h>
#include <dxgi.h>
#include <iphlpapi.h>
#include <sddl.h>
#include <shlobj.h>
#include <tcpmib.h>
#include <tlhelp32.h>
#include <winhttp.h>
#include <wtsapi32.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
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

// Returns an EMPTY string (fail closed) if the system RNG fails; never a predictable "AAAA..." password.
std::string generateRandomPassword(size_t length)
{
	static const char kChars[] = "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789";
	constexpr size_t kAlphabet = sizeof(kChars) - 1;
	constexpr unsigned kLimit = 256u - (256u % kAlphabet); // rejection sampling: no modulo bias
	std::string out;
	out.reserve(length);
	std::vector<uint8_t> bytes(64);
	int rounds = 0;
	while (out.size() < length) {
		if (++rounds > 64 || !BCRYPT_SUCCESS(BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()),
								      BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
			SecureZeroMemory(bytes.data(), bytes.size());
			return {};
		}
		for (uint8_t b : bytes) {
			if (out.size() >= length)
				break;
			if (b < kLimit)
				out.push_back(kChars[b % kAlphabet]);
		}
	}
	SecureZeroMemory(bytes.data(), bytes.size());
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

// ------------------------------------------------------------------------------------------------------------
// Secure ProgramData / Sunshine config file handling (H1 + M4)
//
// - Non-elevated code only READS %ProgramData%\MoonlightOBS files, and only when the directory and file are plain
//   (no reparse point / junction / symlink / extra hard links) AND owned by SYSTEM, Administrators or TrustedInstaller
//   (another standard user can never plant such a file).
// - Elevated code (--setup-sunshine / --reset-sunshine) takes ownership of the directory, replaces any planted
//   junction, applies an explicit PROTECTED DACL (SYSTEM + Administrators full control, the interactive desktop
//   user read-only, inheritance from %ProgramData% disabled), and never writes/deletes through a reparse point.
// ------------------------------------------------------------------------------------------------------------

constexpr const wchar_t *kTrustedInstallerSid = L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464";

bool isProcessElevated()
{
	HANDLE tok = nullptr;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok))
		return false;
	TOKEN_ELEVATION elev = {};
	DWORD sz = 0;
	bool elevated = GetTokenInformation(tok, TokenElevation, &elev, sizeof(elev), &sz) && elev.TokenIsElevated != 0;
	CloseHandle(tok);
	return elevated;
}

void enablePrivilege(const wchar_t *name)
{
	HANDLE tok = nullptr;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok))
		return;
	TOKEN_PRIVILEGES tp = {};
	tp.PrivilegeCount = 1;
	tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
	if (LookupPrivilegeValueW(nullptr, name, &tp.Privileges[0].Luid)) {
		AdjustTokenPrivileges(tok, FALSE, &tp, sizeof(tp), nullptr, nullptr);
	}
	CloseHandle(tok);
}

std::wstring sidToString(PSID sid)
{
	if (!sid || !IsValidSid(sid))
		return {};
	LPWSTR str = nullptr;
	if (!ConvertSidToStringSidW(sid, &str) || !str)
		return {};
	std::wstring out(str);
	LocalFree(str);
	return out;
}

std::wstring tokenUserSidString(HANDLE tok)
{
	DWORD needed = 0;
	GetTokenInformation(tok, TokenUser, nullptr, 0, &needed);
	if (needed == 0)
		return {};
	std::vector<uint8_t> buf(needed);
	if (!GetTokenInformation(tok, TokenUser, buf.data(), needed, &needed))
		return {};
	return sidToString(reinterpret_cast<TOKEN_USER *>(buf.data())->User.Sid);
}

bool isUsableUserSid(const std::wstring &sid)
{
	// Only real user accounts (S-1-5-21-... domain/local, S-1-12-1-... Azure AD); never SYSTEM, groups, or services.
	return sid.rfind(L"S-1-5-21-", 0) == 0 || sid.rfind(L"S-1-12-1-", 0) == 0;
}

// The Windows account that owns the interactive desktop (the gamer), even when this process was elevated with
// another administrator's credentials ("over-the-shoulder" UAC).
std::wstring getInteractiveUserSidString()
{
	std::wstring sid;
	enablePrivilege(SE_DEBUG_NAME);

	// 1. The shell (explorer.exe) of the desktop this process runs on
	if (HWND shell = GetShellWindow()) {
		DWORD pid = 0;
		GetWindowThreadProcessId(shell, &pid);
		if (pid != 0) {
			if (HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
				HANDLE tok = nullptr;
				if (OpenProcessToken(proc, TOKEN_QUERY, &tok)) {
					sid = tokenUserSidString(tok);
					CloseHandle(tok);
				}
				CloseHandle(proc);
			}
		}
	}

	// 2. Active console session user (works when running as SYSTEM)
	if (!isUsableUserSid(sid)) {
		DWORD session = WTSGetActiveConsoleSessionId();
		HANDLE tok = nullptr;
		if (session != 0xFFFFFFFF && WTSQueryUserToken(session, &tok)) {
			sid = tokenUserSidString(tok);
			CloseHandle(tok);
		}
	}

	// 3. This process's own user (UAC split token: elevated as the same gamer account)
	if (!isUsableUserSid(sid)) {
		HANDLE tok = nullptr;
		if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
			sid = tokenUserSidString(tok);
			CloseHandle(tok);
		}
	}
	return isUsableUserSid(sid) ? sid : std::wstring();
}

// Owner = Administrators, PROTECTED DACL: SYSTEM + Administrators full control, interactive user read-only.
struct SecureSecurityDescriptor {
	PSECURITY_DESCRIPTOR sd = nullptr;

	explicit SecureSecurityDescriptor(bool forDirectory)
	{
		std::wstring userSid = getInteractiveUserSidString();
		const wchar_t *inherit = forDirectory ? L"OICI" : L"";
		std::wstring sddl = std::wstring(L"O:BAD:P") + L"(A;" + inherit + L";FA;;;SY)" + L"(A;" + inherit +
				    L";FA;;;BA)";
		if (!userSid.empty()) {
			sddl += std::wstring(L"(A;") + inherit + L";FRFX;;;" + userSid + L")";
		}
		if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr)) {
			sd = nullptr;
		}
	}
	~SecureSecurityDescriptor()
	{
		if (sd)
			LocalFree(sd);
	}
	SecureSecurityDescriptor(const SecureSecurityDescriptor &) = delete;
	SecureSecurityDescriptor &operator=(const SecureSecurityDescriptor &) = delete;
};

bool isTrustedOwnerSid(PSID owner)
{
	if (!owner || !IsValidSid(owner))
		return false;
	if (IsWellKnownSid(owner, WinLocalSystemSid) || IsWellKnownSid(owner, WinBuiltinAdministratorsSid))
		return true;
	return sidToString(owner) == kTrustedInstallerSid;
}

// Verifies an open handle is a plain (non-reparse) file/directory, single hard link for files, and optionally
// owned by SYSTEM / Administrators / TrustedInstaller.
bool handleIsSafe(HANDLE h, bool expectDirectory, bool requireTrustedOwner)
{
	BY_HANDLE_FILE_INFORMATION info = {};
	if (!GetFileInformationByHandle(h, &info))
		return false;
	if (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
		return false;
	bool isDir = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
	if (isDir != expectDirectory)
		return false;
	if (!expectDirectory && info.nNumberOfLinks != 1)
		return false;
	if (requireTrustedOwner) {
		PSID owner = nullptr;
		PSECURITY_DESCRIPTOR sd = nullptr;
		if (GetSecurityInfo(h, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr, nullptr,
				    &sd) != ERROR_SUCCESS) {
			return false;
		}
		bool trusted = isTrustedOwnerSid(owner);
		LocalFree(sd);
		if (!trusted)
			return false;
	}
	return true;
}

// Existing directory that is NOT a junction/symlink and is owned by SYSTEM / Administrators / TrustedInstaller.
bool isTrustedDirectory(const std::filesystem::path &dir)
{
	HANDLE h = CreateFileW(dir.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES,
			       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
			       FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
	if (h == INVALID_HANDLE_VALUE)
		return false;
	bool ok = handleIsSafe(h, true, true);
	CloseHandle(h);
	return ok;
}

// Reads a file only if it AND its parent directory are plain and owned by SYSTEM / Administrators / TrustedInstaller.
bool readTrustedFile(const std::filesystem::path &path, std::string &out, FILETIME *outWriteTime = nullptr)
{
	out.clear();
	if (!isTrustedDirectory(path.parent_path()))
		return false;
	HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | READ_CONTROL,
			       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
			       FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
	if (h == INVALID_HANDLE_VALUE)
		return false;
	bool ok = handleIsSafe(h, false, true);
	if (ok && outWriteTime) {
		ok = GetFileTime(h, nullptr, nullptr, outWriteTime) != FALSE;
	}
	if (ok) {
		LARGE_INTEGER size = {};
		ok = GetFileSizeEx(h, &size) && size.QuadPart >= 0 && size.QuadPart <= (1 << 20);
		if (ok && size.QuadPart > 0) {
			out.resize(static_cast<size_t>(size.QuadPart));
			DWORD read = 0;
			ok = ReadFile(h, out.data(), static_cast<DWORD>(out.size()), &read, nullptr) &&
			     read == static_cast<DWORD>(out.size());
		}
	}
	CloseHandle(h);
	if (!ok)
		out.clear();
	return ok;
}

// Removes a reparse point (junction / symlink) or stray file sitting where a directory is expected.
bool removePlantedEntry(const std::filesystem::path &path, DWORD attrs)
{
	if (attrs & FILE_ATTRIBUTE_DIRECTORY) {
		// RemoveDirectoryW on a junction/directory symlink removes the link itself, never the target's contents.
		return RemoveDirectoryW(path.c_str()) != FALSE;
	}
	// DeleteFileW never follows a symlink; it deletes the link (or this hard link name) only.
	SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
	return DeleteFileW(path.c_str()) != FALSE;
}

// ELEVATED ONLY: create or repair %ProgramData%\MoonlightOBS with an explicit protected DACL.
bool ensureSecureProgramDataDir(std::string &outError)
{
	if (!isProcessElevated()) {
		outError = "Administrator rights required to update shared Sender data.";
		return false;
	}
	enablePrivilege(SE_RESTORE_NAME);
	enablePrivilege(SE_TAKE_OWNERSHIP_NAME);
	enablePrivilege(SE_BACKUP_NAME);

	std::filesystem::path dir = getProgramDataDir();
	SecureSecurityDescriptor secure(true);
	if (!secure.sd) {
		outError = "Could not build secure ProgramData permissions.";
		return false;
	}

	DWORD attrs = GetFileAttributesW(dir.c_str());
	if (attrs != INVALID_FILE_ATTRIBUTES &&
	    ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) || !(attrs & FILE_ATTRIBUTE_DIRECTORY))) {
		if (!removePlantedEntry(dir, attrs)) {
			outError = "Refusing to use ProgramData\\MoonlightOBS: it is a junction/link that could not be removed.";
			return false;
		}
		attrs = INVALID_FILE_ATTRIBUTES;
	}
	if (attrs == INVALID_FILE_ATTRIBUTES) {
		SECURITY_ATTRIBUTES sa = {sizeof(sa), secure.sd, FALSE};
		if (!CreateDirectoryW(dir.c_str(), &sa) && GetLastError() != ERROR_ALREADY_EXISTS) {
			outError = "Could not create ProgramData\\MoonlightOBS (" + std::to_string(GetLastError()) + ")";
			return false;
		}
	}

	// Open WITHOUT following reparse points and verify it is a real directory.
	// Never adopt a pre-existing directory owned by an untrusted user (prevents handle-held rename/junction swaps!).
	HANDLE h = CreateFileW(dir.c_str(), READ_CONTROL | WRITE_DAC | WRITE_OWNER | FILE_READ_ATTRIBUTES,
			       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
			       FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
	if (h == INVALID_HANDLE_VALUE) {
		outError = "Could not open ProgramData\\MoonlightOBS (" + std::to_string(GetLastError()) + ")";
		return false;
	}
	if (!handleIsSafe(h, true, true)) {
		CloseHandle(h);
		// Pre-existing directory is not owned by SYSTEM/Administrators (or is a reparse point):
		// refuse to adopt it. Remove it only if empty and recreate cleanly with protected DACL.
		if (!RemoveDirectoryW(dir.c_str())) {
			outError = "Refusing to adopt untrusted ProgramData\\MoonlightOBS directory.";
			return false;
		}
		SECURITY_ATTRIBUTES sa = {sizeof(sa), secure.sd, FALSE};
		if (!CreateDirectoryW(dir.c_str(), &sa)) {
			outError = "Could not recreate secure ProgramData\\MoonlightOBS (" +
				   std::to_string(GetLastError()) + ")";
			return false;
		}
		h = CreateFileW(dir.c_str(), READ_CONTROL | WRITE_DAC | WRITE_OWNER | FILE_READ_ATTRIBUTES,
				FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
				FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
		if (h == INVALID_HANDLE_VALUE || !handleIsSafe(h, true, true)) {
			if (h != INVALID_HANDLE_VALUE)
				CloseHandle(h);
			outError = "Recreated ProgramData\\MoonlightOBS failed trust check.";
			return false;
		}
	}
	BOOL present = FALSE, defaulted = FALSE;
	PACL dacl = nullptr;
	PSID owner = nullptr;
	GetSecurityDescriptorDacl(secure.sd, &present, &dacl, &defaulted);
	GetSecurityDescriptorOwner(secure.sd, &owner, &defaulted);
	DWORD rc = SetSecurityInfo(h, SE_FILE_OBJECT,
				   OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION |
					   PROTECTED_DACL_SECURITY_INFORMATION,
				   owner, nullptr, dacl, nullptr);
	bool ok = (rc == ERROR_SUCCESS) && handleIsSafe(h, true, true);
	CloseHandle(h);
	if (!ok) {
		outError = "Could not secure ProgramData\\MoonlightOBS permissions (" + std::to_string(rc) + ")";
		return false;
	}
	return true;
}

// ELEVATED ONLY: delete a file inside the secured ProgramData directory without following links.
void deleteProgramDataFile(const wchar_t *name)
{
	std::filesystem::path dir = getProgramDataDir();
	DWORD dirAttrs = GetFileAttributesW(dir.c_str());
	if (dirAttrs == INVALID_FILE_ATTRIBUTES)
		return;
	std::string err;
	if (!ensureSecureProgramDataDir(err))
		return;
	std::filesystem::path p = dir / name;
	DWORD attrs = GetFileAttributesW(p.c_str());
	if (attrs != INVALID_FILE_ATTRIBUTES) {
		removePlantedEntry(p, attrs);
	}
}

// ELEVATED ONLY: atomically (re)create a file in the secured ProgramData directory with an explicit DACL.
bool writeSecureProgramDataFile(const wchar_t *name, const void *data, size_t len, std::string &outError)
{
	if (!ensureSecureProgramDataDir(outError))
		return false;
	std::filesystem::path p = getProgramDataDir() / name;
	DWORD attrs = GetFileAttributesW(p.c_str());
	if (attrs != INVALID_FILE_ATTRIBUTES && !removePlantedEntry(p, attrs)) {
		outError = "Could not replace existing " + std::filesystem::path(name).string();
		return false;
	}
	SecureSecurityDescriptor secure(false);
	if (!secure.sd) {
		outError = "Could not build secure file permissions.";
		return false;
	}
	SECURITY_ATTRIBUTES sa = {sizeof(sa), secure.sd, FALSE};
	// CREATE_NEW never opens an existing file/link that may have been raced in.
	HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, &sa, CREATE_NEW,
			       FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
	if (h == INVALID_HANDLE_VALUE) {
		outError = "Could not create secure file (" + std::to_string(GetLastError()) + ")";
		return false;
	}
	DWORD written = 0;
	bool ok = WriteFile(h, data, static_cast<DWORD>(len), &written, nullptr) && written == len;
	CloseHandle(h);
	if (!ok) {
		DeleteFileW(p.c_str());
		outError = "Failed writing secure file";
	}
	return ok;
}

// Sunshine's install + config directories must be plain directories owned by SYSTEM / Administrators /
// TrustedInstaller before anything elevated reads, writes or deletes inside them.
bool isSafeSunshineConfigDir(const std::filesystem::path &configDir)
{
	return isTrustedDirectory(configDir.parent_path()) && isTrustedDirectory(configDir);
}

// Deletes a file inside Sunshine's config directory without following junctions/symlinks.
void deleteSunshineConfigFile(const std::filesystem::path &configDir, const wchar_t *name)
{
	if (!isSafeSunshineConfigDir(configDir))
		return;
	std::filesystem::path p = configDir / name;
	DWORD attrs = GetFileAttributesW(p.c_str());
	if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
		removePlantedEntry(p, attrs);
	}
}

bool decryptCredsBlob(const std::string &cipherText, SunshineCredentials &outCreds)
{
	if (cipherText.empty())
		return false;
	std::vector<uint8_t> cipher(cipherText.begin(), cipherText.end());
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
		SecureZeroMemory(plain.data(), plain.size());
		outCreds.username = j.value("username", "");
		outCreds.password = j.value("password", "");
		return outCreds.valid();
	} catch (...) {
		SecureZeroMemory(plain.data(), plain.size());
		return false;
	}
}

// Per-user (%LOCALAPPDATA%) credentials: the directory is private to the current user.
bool readUserCredsFile(const std::filesystem::path &path, SunshineCredentials &outCreds)
{
	std::ifstream in(path, std::ios::binary);
	if (!in.is_open())
		return false;
	std::string cipher((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	return decryptCredsBlob(cipher, outCreds);
}

bool encryptCredsBlob(const SunshineCredentials &creds, bool machineScope, std::string &outCipher,
		      std::string &outError)
{
	json j;
	j["username"] = creds.username;
	j["password"] = creds.password;
	std::string plain = j.dump();

	DATA_BLOB inBlob = {static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE *>(plain.data())};
	DATA_BLOB outBlob = {};
	DWORD flags = CRYPTPROTECT_UI_FORBIDDEN | (machineScope ? CRYPTPROTECT_LOCAL_MACHINE : 0);
	BOOL ok = CryptProtectData(&inBlob, L"MoonlightOBSSender", nullptr, nullptr, nullptr, flags, &outBlob);
	SecureZeroMemory(plain.data(), plain.size());
	if (!ok) {
		outError = "DPAPI CryptProtectData failed (" + std::to_string(GetLastError()) + ")";
		return false;
	}
	outCipher.assign(reinterpret_cast<const char *>(outBlob.pbData), outBlob.cbData);
	LocalFree(outBlob.pbData);
	return true;
}

// Per-user DPAPI (flags = 0) into %LOCALAPPDATA%\MoonlightOBS\sender.dat
bool writeUserCredsFile(const std::filesystem::path &path, const SunshineCredentials &creds, std::string &outError)
{
	try {
		std::filesystem::create_directories(path.parent_path());
	} catch (const std::exception &e) {
		outError = e.what();
		return false;
	}
	std::string cipher;
	if (!encryptCredsBlob(creds, false, cipher, outError))
		return false;
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	if (!out.is_open()) {
		outError = "Could not open credential file for writing";
		return false;
	}
	out.write(cipher.data(), static_cast<std::streamsize>(cipher.size()));
	bool good = out.good();
	out.close();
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
			handle = WinHttpOpen(L"MoonlightOBS-Sender/0.3.2", WINHTTP_ACCESS_TYPE_NO_PROXY,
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
	bool listenerRejected = false; // port 47990 is owned by something other than SunshineService
	int statusCode = 0;
	std::string body;
	std::string error;
};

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

// PID of the running SunshineService process (0 if not running / not installed).
DWORD querySunshineServicePid()
{
	SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
	if (!scm)
		return 0;
	DWORD pid = 0;
	if (SC_HANDLE svc = openSunshineService(scm, SERVICE_QUERY_STATUS)) {
		SERVICE_STATUS_PROCESS ssp = {};
		DWORD needed = 0;
		if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp),
					 &needed) &&
		    ssp.dwCurrentState == SERVICE_RUNNING) {
			pid = ssp.dwProcessId;
		}
		CloseServiceHandle(svc);
	}
	CloseServiceHandle(scm);
	return pid;
}

// PIDs of every process LISTENING on the given local TCP port (IPv4 + IPv6).
std::vector<DWORD> findTcpListenerPids(uint16_t port)
{
	std::vector<DWORD> pids;
	auto collect = [&](ULONG family) {
		DWORD size = 0;
		DWORD rc = GetExtendedTcpTable(nullptr, &size, FALSE, family, TCP_TABLE_OWNER_PID_LISTENER, 0);
		for (int attempt = 0; attempt < 4 && rc == ERROR_INSUFFICIENT_BUFFER; ++attempt) {
			std::vector<uint8_t> buf(size + 4096);
			size = static_cast<DWORD>(buf.size());
			rc = GetExtendedTcpTable(buf.data(), &size, FALSE, family, TCP_TABLE_OWNER_PID_LISTENER, 0);
			if (rc != NO_ERROR)
				continue;
			if (family == AF_INET) {
				auto *table = reinterpret_cast<MIB_TCPTABLE_OWNER_PID *>(buf.data());
				for (DWORD i = 0; i < table->dwNumEntries; ++i) {
					if (ntohs(static_cast<u_short>(table->table[i].dwLocalPort)) == port)
						pids.push_back(table->table[i].dwOwningPid);
				}
			} else {
				auto *table = reinterpret_cast<MIB_TCP6TABLE_OWNER_PID *>(buf.data());
				for (DWORD i = 0; i < table->dwNumEntries; ++i) {
					if (ntohs(static_cast<u_short>(table->table[i].dwLocalPort)) == port)
						pids.push_back(table->table[i].dwOwningPid);
				}
			}
		}
	};
	collect(AF_INET);
	collect(AF_INET6);
	return pids;
}

// True if pid is SunshineService itself, or a DIRECT child of it whose image is sunshine.exe (the service spawns
// sunshine.exe into the user session). Parent PIDs cannot be spoofed by a standard user against a SYSTEM service.
bool isSunshineOwnedPid(DWORD pid, DWORD servicePid)
{
	if (pid == 0 || servicePid == 0)
		return false;
	if (pid == servicePid)
		return true;
	bool ok = false;
	HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snap == INVALID_HANDLE_VALUE)
		return false;
	PROCESSENTRY32W pe = {};
	pe.dwSize = sizeof(pe);
	if (Process32FirstW(snap, &pe)) {
		do {
			if (pe.th32ProcessID == pid) {
				ok = (pe.th32ParentProcessID == servicePid) && (_wcsicmp(pe.szExeFile, L"sunshine.exe") == 0);
				break;
			}
		} while (Process32NextW(snap, &pe));
	}
	CloseHandle(snap);
	if (!ok)
		return false;

	// Extra check when we are allowed to query the image path: it must be the installed Sunshine binary.
	if (HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
		wchar_t imageBuf[MAX_PATH * 2] = {};
		DWORD len = static_cast<DWORD>(sizeof(imageBuf) / sizeof(wchar_t));
		if (QueryFullProcessImageNameW(proc, 0, imageBuf, &len)) {
			std::wstring expected = SunshineApi::findSunshineInstallDir() + L"\\sunshine.exe";
			ok = (_wcsicmp(imageBuf, expected.c_str()) == 0);
		}
		CloseHandle(proc);
	}
	return ok;
}

// Before sending Basic Auth to 127.0.0.1:<port>, make sure EVERY listener on that port is Sunshine.
bool verifyLoopbackListenerIsSunshine(uint16_t port, std::string &outError)
{
	DWORD servicePid = querySunshineServicePid();
	if (servicePid == 0) {
		outError = "Sunshine service is not running.";
		return false;
	}
	std::vector<DWORD> pids = findTcpListenerPids(port);
	if (pids.empty()) {
		outError = "Local Sunshine is not listening yet.";
		return false;
	}
	for (DWORD pid : pids) {
		if (!isSunshineOwnedPid(pid, servicePid)) {
			outError = "Another program is listening on Sunshine's web port " + std::to_string(port) +
				   "; refusing to send your Sunshine login to it.";
			return false;
		}
	}
	return true;
}

LoopbackHttpResp loopbackRequestOnce(const wchar_t *method, const wchar_t *path, const SunshineCredentials &creds,
				     const std::string &jsonBody, uint16_t port, int timeoutMs, bool disableKeepAlive,
				     DWORD *outWinHttpErr = nullptr)
{
	LoopbackHttpResp resp;
	if (outWinHttpErr) {
		*outWinHttpErr = 0;
	}
	if (creds.valid()) {
		std::string listenerErr;
		if (!verifyLoopbackListenerIsSunshine(port, listenerErr)) {
			resp.error = listenerErr;
			resp.listenerRejected = (listenerErr.find("Another program") != std::string::npos);
			return resp;
		}
	}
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

	if (disableKeepAlive) {
		DWORD disableFeat = WINHTTP_DISABLE_KEEP_ALIVE;
		WinHttpSetOption(hRequest, WINHTTP_OPTION_DISABLE_FEATURE, &disableFeat, sizeof(disableFeat));
	}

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
		if (outWinHttpErr) {
			*outWinHttpErr = err;
		}
		resp.error = "Local Sunshine not responding (WinHTTP " + std::to_string(err) + ")";
	}

	WinHttpCloseHandle(hRequest);
	WinHttpCloseHandle(hConnect);
	return resp;
}

LoopbackHttpResp loopbackRequest(const wchar_t *method, const wchar_t *path, const SunshineCredentials &creds,
				 const std::string &jsonBody, uint16_t port, int timeoutMs = 4000)
{
	DWORD winErr = 0;
	LoopbackHttpResp resp = loopbackRequestOnce(method, path, creds, jsonBody, port, timeoutMs, false, &winErr);
	// On idempotent GETs, retry once with a fresh socket if a pooled keep-alive socket died during a
	// Sunshine restart. loopbackRequestOnce() re-verifies the port listener PID before sending credentials.
	if (!resp.connected && !resp.listenerRejected && wcscmp(method, L"GET") == 0 &&
	    (winErr == ERROR_WINHTTP_CONNECTION_ERROR || winErr == ERROR_WINHTTP_INVALID_SERVER_RESPONSE)) {
		resp = loopbackRequestOnce(method, path, creds, jsonBody, port, timeoutMs, true, &winErr);
	}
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
	// Default ("auto" or "p7"): slowest NVENC hardware preset (0% CUDA/3D gaming impact with Spatial AQ off)
	return "7";
}

std::string resolveAmdQuality(const std::string &presetId)
{
	std::string p = toLowerCopy(presetId);
	if (p == "speed")
		return "speed";
	if (p == "balanced")
		return "balanced";
	return "quality";
}

std::string resolveIntelQsvPreset(const std::string &presetId)
{
	std::string p = toLowerCopy(presetId);
	if (p == "veryfast" || p == "faster" || p == "fast" || p == "medium" || p == "slow")
		return p;
	return "slow";
}

// Builds the exact Sunshine config key-value map for the detected GPU and selected preset.
std::map<std::string, std::string> buildOptimalSunshineConfigMap(const GpuInfo &gpu, const std::string &presetId)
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
	cfg["origin_web_ui_allowed"] = "pc"; // Lock down Web/PIN UI to loopback even on upgraded older Sunshine installs
	cfg["fec_percentage"] = "20";
	cfg["av1_mode"] = "0";
	cfg["hevc_mode"] = "0";

	if (gpu.vendor == GpuVendor::Nvidia) {
		cfg["encoder"] = "nvenc";
		std::string num = resolveNvidiaPresetNumber(presetId);
		cfg["nvenc_preset"] = num;
		cfg["nvenc_twopass"] = (num == "1" || num == "2") ? "disabled" : "quarter_res";
		// Keep CUDA/3D shaders 0% touched so gaming FPS stays completely unaffected across P1-P7,
		// and disable realtime HAGS GPU preemption so Sunshine never preempts the game's GPU queue.
		cfg["nvenc_spatial_aq"] = "disabled";
		cfg["nvenc_realtime_hags"] = "disabled";
		cfg["nvenc_latency_over_power"] = "enabled";
		cfg["nvenc_vbv_increase"] = "10";
	} else if (gpu.vendor == GpuVendor::Amd) {
		cfg["encoder"] = "amdvce";
		cfg["amd_usage"] = "ultralowlatency";
		cfg["amd_rc"] = "vbr_latency";
		cfg["amd_preanalysis"] = "disabled";
		cfg["amd_vbaq"] = "enabled";
		cfg["amd_enforce_hrd"] = "disabled";
		cfg["amd_quality"] = resolveAmdQuality(presetId);
	} else if (gpu.vendor == GpuVendor::Intel) {
		cfg["encoder"] = "quicksync";
		cfg["qsv_preset"] = resolveIntelQsvPreset(presetId);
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
	std::filesystem::path configDir = confPath.parent_path();
	if (!std::filesystem::exists(configDir, ec)) {
		std::filesystem::create_directories(configDir, ec);
	}
	// Never read or write through a junction/symlink planted in place of Sunshine's folders
	if (!isSafeSunshineConfigDir(configDir))
		return false;

	// Open the config WITHOUT following reparse points and refuse symlinks / hard links to other files
	HANDLE h = CreateFileW(confPath.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
			       nullptr, OPEN_ALWAYS,
			       FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
	if (h == INVALID_HANDLE_VALUE)
		return false;
	if (!handleIsSafe(h, false, false)) {
		CloseHandle(h);
		return false;
	}

	std::string existing;
	LARGE_INTEGER size = {};
	if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart <= (4 << 20)) {
		existing.resize(static_cast<size_t>(size.QuadPart));
		DWORD read = 0;
		if (!ReadFile(h, existing.data(), static_cast<DWORD>(existing.size()), &read, nullptr)) {
			CloseHandle(h);
			return false;
		}
		existing.resize(read);
	}

	std::vector<std::string> lines;
	std::vector<bool> keepLine;
	std::map<std::string, std::vector<size_t>> keyLineIndices;
	{
		std::istringstream in(existing);
		std::string line;
		while (std::getline(in, line)) {
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			size_t idx = lines.size();
			lines.push_back(line);
			keepLine.push_back(true);
			size_t eq = line.find('=');
			if (eq != std::string::npos) {
				std::string k = line.substr(0, eq);
				while (!k.empty() && std::isspace(static_cast<unsigned char>(k.front())))
					k.erase(k.begin());
				while (!k.empty() && std::isspace(static_cast<unsigned char>(k.back())))
					k.pop_back();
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
			// Empty value means "reset to Sunshine default": remove any stale line instead of
			// writing "key = ", which Sunshine parses as a literal single-space string " "!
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
		if (!keepLine[i])
			continue;
		text += lines[i];
		text += "\r\n";
	}

	LARGE_INTEGER zero = {};
	bool ok = SetFilePointerEx(h, zero, nullptr, FILE_BEGIN) && SetEndOfFile(h);
	if (ok && !text.empty()) {
		DWORD written = 0;
		ok = WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) &&
		     written == static_cast<DWORD>(text.size());
	}
	CloseHandle(h);
	return ok;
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

std::vector<EncoderPresetOption> SunshineApi::availablePresetsForGpu(const GpuInfo &gpu)
{
	if (gpu.vendor == GpuVendor::Nvidia) {
		return {
			{"auto", "Auto (Recommended - P7 Slowest)",
			 "NVENC P7 (highest quality, quarter-res two-pass, Spatial AQ off)"},
			{"p7", "P7 - Slowest (Highest Quality)",
			 "NVENC P7 (quarter-res two-pass, Spatial AQ off, VBV +10%)"},
			{"p6", "P6 - Slower (Better Quality)",
			 "NVENC P6 (quarter-res two-pass, Spatial AQ off, VBV +10%)"},
			{"p5", "P5 - Slow (High Quality)",
			 "NVENC P5 (quarter-res two-pass, Spatial AQ off, VBV +10%)"},
			{"p4", "P4 - Medium (Balanced)",
			 "NVENC P4 (quarter-res two-pass, Spatial AQ off, VBV +10%)"},
			{"p3", "P3 - Fast (Low Latency)",
			 "NVENC P3 (quarter-res two-pass, Spatial AQ off, VBV +10%)"},
			{"p2", "P2 - Faster (Lower Latency)",
			 "NVENC P2 (two-pass off, Spatial AQ off, VBV +10%)"},
			{"p1", "P1 - Fastest (Lowest Transfer Delay)",
			 "NVENC P1 (two-pass off, Spatial AQ off, VBV +10%)"},
		};
	}
	if (gpu.vendor == GpuVendor::Amd) {
		return {
			{"auto", "Auto (Recommended - Quality)",
			 "AMD AMF Quality (highest quality, Pre-Analysis off, VBAQ on)"},
			{"quality", "Quality (Highest Quality)",
			 "AMD AMF Quality (Ultra-Low Latency, Pre-Analysis off, VBAQ on)"},
			{"balanced", "Balanced",
			 "AMD AMF Balanced (Ultra-Low Latency, Pre-Analysis off, VBAQ on)"},
			{"speed", "Speed (Lowest Transfer Delay)",
			 "AMD AMF Speed (Ultra-Low Latency, Pre-Analysis off, VBAQ on)"},
		};
	}
	if (gpu.vendor == GpuVendor::Intel) {
		return {
			{"auto", "Auto (Recommended - Slow)",
			 "Intel QuickSync Slow (highest quality, dedicated media engine)"},
			{"slow", "Slow (Highest Quality)", "Intel QuickSync Slow (dedicated media engine)"},
			{"medium", "Medium (Balanced)", "Intel QuickSync Medium (dedicated media engine)"},
			{"fast", "Fast", "Intel QuickSync Fast (dedicated media engine)"},
			{"faster", "Faster", "Intel QuickSync Faster (dedicated media engine)"},
			{"veryfast", "VeryFast (Lowest Transfer Delay)",
			 "Intel QuickSync VeryFast (lowest transfer delay)"},
		};
	}
	return {
		{"auto", "Auto (Let Sunshine Choose)", "Lets Sunshine choose the best available encoder"},
	};
}

std::string SunshineApi::describeOptimalPreset(const GpuInfo &gpu, const std::string &presetId)
{
	std::string low = toLowerCopy(presetId);
	if (low.empty())
		low = "auto";
	auto opts = availablePresetsForGpu(gpu);
	for (const auto &o : opts) {
		if (o.id == low)
			return o.detail;
	}
	return opts.empty() ? "Auto Hardware Encoder" : opts.front().detail;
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

std::vector<NetworkInterfaceInfo> SunshineApi::listLanInterfaces()
{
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
		return {};
	}

	std::map<std::string, NetworkInterfaceInfo> physicalByIp;
	std::map<std::string, NetworkInterfaceInfo> virtualByIp;

	for (auto *ad = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()); ad; ad = ad->Next) {
		if (ad->OperStatus != IfOperStatusUp)
			continue;
		if (ad->IfType == IF_TYPE_SOFTWARE_LOOPBACK || ad->IfType == IF_TYPE_TUNNEL)
			continue;

		std::string descOrig = wideToUtf8(ad->Description ? ad->Description : L"");
		std::string friendlyOrig = wideToUtf8(ad->FriendlyName ? ad->FriendlyName : L"");
		std::string combined = toLowerCopy(descOrig) + " " + toLowerCopy(friendlyOrig);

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
			combined.find("bluetooth") != std::string::npos ||
			combined.find("npcap") != std::string::npos;

		bool hasGateway = (ad->FirstGatewayAddress != nullptr);
		bool isWifi = (ad->IfType == IF_TYPE_IEEE80211);
		bool isEthernet = (ad->IfType == IF_TYPE_ETHERNET_CSMACD);

		for (auto *ua = ad->FirstUnicastAddress; ua; ua = ua->Next) {
			if (!ua->Address.lpSockaddr || ua->Address.lpSockaddr->sa_family != AF_INET)
				continue;
			auto *sin = reinterpret_cast<sockaddr_in *>(ua->Address.lpSockaddr);
			char ipBuf[INET_ADDRSTRLEN] = {};
			if (!inet_ntop(AF_INET, &sin->sin_addr, ipBuf, sizeof(ipBuf)))
				continue;
			std::string ip(ipBuf);
			if (ip.rfind("127.", 0) == 0 || ip == "0.0.0.0")
				continue;

			bool isLinkLocal = (ip.rfind("169.254.", 0) == 0);
			if (isVirtual && isLinkLocal)
				continue;

			uint32_t v = ntohl(sin->sin_addr.s_addr);
			uint8_t b0 = static_cast<uint8_t>(v >> 24);
			uint8_t b1 = static_cast<uint8_t>((v >> 16) & 0xFF);
			bool isPrivate = (b0 == 192 && b1 == 168) || (b0 == 10) || (b0 == 172 && b1 >= 16 && b1 <= 31);

			int score = 10;
			if (!isVirtual) {
				if (!isLinkLocal) {
					if (isEthernet) {
						score = hasGateway ? 100 : 80;
					} else if (isWifi) {
						score = hasGateway ? 85 : 65;
					} else {
						score = hasGateway ? 50 : 35;
					}
					if (!isPrivate) {
						score = std::max(10, score - 15);
					}
				} else {
					score = isEthernet ? 45 : (isWifi ? 25 : 15);
				}
			} else {
				score = 5;
			}

			NetworkInterfaceInfo info;
			info.ip = ip;
			info.name = !friendlyOrig.empty() ? friendlyOrig : descOrig;
			info.description = descOrig;
			info.isWifi = isWifi;
			info.hasGateway = hasGateway;
			info.isLinkLocal = isLinkLocal;
			info.isVirtual = isVirtual;
			info.score = score;

			auto &bucket = isVirtual ? virtualByIp : physicalByIp;
			auto it = bucket.find(ip);
			if (it == bucket.end() || info.score > it->second.score) {
				bucket[ip] = std::move(info);
			}
		}
	}

	const auto &chosen = !physicalByIp.empty() ? physicalByIp : virtualByIp;
	std::vector<NetworkInterfaceInfo> result;
	result.reserve(chosen.size());
	for (const auto &kv : chosen) {
		result.push_back(kv.second);
	}
	std::sort(result.begin(), result.end(), [](const NetworkInterfaceInfo &a, const NetworkInterfaceInfo &b) {
		if (a.score != b.score)
			return a.score > b.score;
		if (a.hasGateway != b.hasGateway)
			return a.hasGateway && !b.hasGateway;
		return a.ip < b.ip;
	});
	return result;
}

std::string SunshineApi::selectLanIpFromInterfaces(const std::vector<NetworkInterfaceInfo> &ifaces,
						   const std::string &preferredIp, bool *outIsWifi,
						   std::string *outAdapterName)
{
	if (outIsWifi)
		*outIsWifi = false;
	if (outAdapterName)
		outAdapterName->clear();
	if (ifaces.empty())
		return {};

	if (!preferredIp.empty()) {
		for (const auto &nic : ifaces) {
			if (nic.ip == preferredIp) {
				if (outIsWifi)
					*outIsWifi = nic.isWifi;
				if (outAdapterName)
					*outAdapterName = nic.name;
				return nic.ip;
			}
		}
	}

	const auto &primary = ifaces.front();
	if (outIsWifi)
		*outIsWifi = primary.isWifi;
	if (outAdapterName)
		*outAdapterName = primary.name;
	return primary.ip;
}

std::string SunshineApi::resolveSelectedLanIp(const std::string &preferredIp, bool *outIsWifi,
					      std::string *outAdapterName)
{
	auto ifaces = listLanInterfaces();
	std::string ip = selectLanIpFromInterfaces(ifaces, preferredIp, outIsWifi, outAdapterName);
	return ip.empty() ? "127.0.0.1" : ip;
}

std::string SunshineApi::getPrimaryLanIp(bool *outIsWifi)
{
	return resolveSelectedLanIp("", outIsWifi, nullptr);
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

namespace {
std::mutex g_settingsMutex;

SenderSettings loadSettingsLocked()
{
	SenderSettings st;
	// 1. Per-user settings (private %LOCALAPPDATA%)
	auto localDir = getLocalAppDataDir();
	if (!localDir.empty()) {
		std::ifstream in(localDir / L"sender-settings.json", std::ios::binary);
		if (in.is_open()) {
			std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			if (SunshineApi::parseSettingsJson(text, st))
				return st;
		}
	}
	// 2. Shared defaults written by the elevated installer (only if owned by SYSTEM/Administrators, no links)
	std::string shared;
	if (readTrustedFile(getProgramDataDir() / L"sender-settings.json", shared)) {
		SunshineApi::parseSettingsJson(shared, st);
	}
	return st;
}

bool saveSettingsLocked(const SenderSettings &settings)
{
	std::string userText = SunshineApi::serializeSettingsJson(settings, false);

	bool savedAny = false;
	auto writeOne = [&](const std::filesystem::path &p, const std::string &text) {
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
		writeOne(localDir / L"sender-settings.json", userText);
	// Mirror to the locked-down ProgramData folder ONLY when elevated (--setup-sunshine), never through links,
	// and strip per-user update dismissal/opt-out preferences so they never leak to other Windows accounts.
	if (isProcessElevated()) {
		std::string err;
		std::string machineLine = SunshineApi::serializeSettingsJson(settings, true) + "\n";
		if (writeSecureProgramDataFile(L"sender-settings.json", machineLine.data(), machineLine.size(), err))
			savedAny = true;
	}
	return savedAny;
}
} // namespace

std::string SunshineApi::serializeSettingsJson(const SenderSettings &settings, bool machineDefaultsScope)
{
	json j;
	j["autoOptimize"] = settings.autoOptimize;
	j["encoderPreset"] = settings.encoderPreset.empty() ? "auto" : settings.encoderPreset;
	j["lastOptimizedGpuFingerprint"] = settings.lastOptimizedGpuFingerprint;
	j["lastOptimizedConfigRevision"] = settings.lastOptimizedConfigRevision;
	j["checkUpdatesOnStartup"] = machineDefaultsScope ? true : settings.checkUpdatesOnStartup;
	j["dismissedUpdateVersion"] = machineDefaultsScope ? std::string() : settings.dismissedUpdateVersion;
	j["preferredLanIp"] = machineDefaultsScope ? std::string() : settings.preferredLanIp;
	return j.dump(2);
}

bool SunshineApi::parseSettingsJson(const std::string &text, SenderSettings &outSettings)
{
	try {
		json j = json::parse(text);
		if (!j.is_object())
			return false;
		SenderSettings st;
		if (j.contains("autoOptimize") && j["autoOptimize"].is_boolean()) {
			st.autoOptimize = j["autoOptimize"].get<bool>();
		}
		if (j.contains("encoderPreset") && j["encoderPreset"].is_string()) {
			std::string p = toLowerCopy(j["encoderPreset"].get<std::string>());
			st.encoderPreset = p.empty() ? "auto" : p;
		} else {
			// Backwards compatibility with older numeric preset (0 = auto, 1 = fastest)
			st.encoderPreset = (j.value("preset", 0) == 1) ? "p1" : "auto";
		}
		if (j.contains("lastOptimizedGpuFingerprint") && j["lastOptimizedGpuFingerprint"].is_string()) {
			st.lastOptimizedGpuFingerprint = j["lastOptimizedGpuFingerprint"].get<std::string>();
		}
		if (j.contains("lastOptimizedConfigRevision") && j["lastOptimizedConfigRevision"].is_number_integer()) {
			st.lastOptimizedConfigRevision = j["lastOptimizedConfigRevision"].get<int>();
		}
		if (j.contains("checkUpdatesOnStartup") && j["checkUpdatesOnStartup"].is_boolean()) {
			st.checkUpdatesOnStartup = j["checkUpdatesOnStartup"].get<bool>();
		}
		if (j.contains("dismissedUpdateVersion") && j["dismissedUpdateVersion"].is_string()) {
			st.dismissedUpdateVersion = j["dismissedUpdateVersion"].get<std::string>();
		}
		if (j.contains("preferredLanIp") && j["preferredLanIp"].is_string()) {
			std::string ip = j["preferredLanIp"].get<std::string>();
			while (!ip.empty() && std::isspace(static_cast<unsigned char>(ip.front())))
				ip.erase(ip.begin());
			while (!ip.empty() && std::isspace(static_cast<unsigned char>(ip.back())))
				ip.pop_back();
			bool validChars = ip.size() <= 64 && std::all_of(ip.begin(), ip.end(), [](unsigned char c) {
						  return c > 0x20 && c < 0x7F;
					  });
			if (validChars) {
				st.preferredLanIp = std::move(ip);
			}
		}
		outSettings = std::move(st);
		return true;
	} catch (...) {
		return false;
	}
}

SenderSettings SunshineApi::loadSettings()
{
	std::lock_guard<std::mutex> lock(g_settingsMutex);
	return loadSettingsLocked();
}

bool SunshineApi::saveSettings(const SenderSettings &settings)
{
	std::lock_guard<std::mutex> lock(g_settingsMutex);
	return saveSettingsLocked(settings);
}

bool SunshineApi::setAutoTuneStartupEntry(bool enable)
{
	static const wchar_t *kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
	static const wchar_t *kValueName = L"MoonlightOBSAutoTune";

	auto deleteValue = [](HKEY root) -> bool {
		HKEY hKey = nullptr;
		LSTATUS st = RegOpenKeyExW(root, kRunKey, 0, KEY_SET_VALUE, &hKey);
		if (st == ERROR_FILE_NOT_FOUND)
			return true;
		if (st != ERROR_SUCCESS)
			return false;
		st = RegDeleteValueW(hKey, kValueName);
		RegCloseKey(hKey);
		return st == ERROR_SUCCESS || st == ERROR_FILE_NOT_FOUND;
	};
	auto valueExists = [](HKEY root) -> bool {
		HKEY hKey = nullptr;
		if (RegOpenKeyExW(root, kRunKey, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
			return false;
		LSTATUS st = RegQueryValueExW(hKey, kValueName, nullptr, nullptr, nullptr, nullptr);
		RegCloseKey(hKey);
		return st == ERROR_SUCCESS;
	};

	const bool elevated = isProcessElevated();
	if (!enable) {
		bool ok = deleteValue(HKEY_CURRENT_USER);
		// Clean the machine-wide entry too (only possible when elevated; --auto-tune also honors autoOptimize=false)
		bool machineOk = deleteValue(HKEY_LOCAL_MACHINE);
		return ok && (machineOk || !elevated);
	}

	// Machine-wide registration already present (installed elevated): avoid a duplicate per-user entry.
	if (!elevated && valueExists(HKEY_LOCAL_MACHINE))
		return true;

	wchar_t selfPath[MAX_PATH * 2] = {};
	DWORD len = GetModuleFileNameW(nullptr, selfPath, static_cast<DWORD>(sizeof(selfPath) / sizeof(wchar_t)));
	if (len == 0 || len >= static_cast<DWORD>(sizeof(selfPath) / sizeof(wchar_t)))
		return false;
	std::wstring cmd = L"\"" + std::wstring(selfPath, len) + L"\" --auto-tune";

	// Elevated (installer / over-the-shoulder admin): HKLM so auto-tune runs for the actual gamer account.
	HKEY root = elevated ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
	HKEY hKey = nullptr;
	if (RegCreateKeyExW(root, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
		return false;
	}
	bool ok = (RegSetValueExW(hKey, kValueName, 0, REG_SZ, reinterpret_cast<const BYTE *>(cmd.c_str()),
				  static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS);
	RegCloseKey(hKey);
	if (ok && elevated) {
		deleteValue(HKEY_CURRENT_USER); // the admin's own HKCU copy would duplicate the machine-wide entry
	}
	return ok;
}

bool SunshineApi::loadCredentials(SunshineCredentials &outCreds)
{
	// 1. Per-user DPAPI credentials (%LOCALAPPDATA%, user scope)
	SunshineCredentials userCreds;
	FILETIME userTime = {};
	bool haveUser = false;
	auto userPath = getLocalAppDataCredsPath();
	if (!userPath.empty() && readUserCredsFile(userPath, userCreds)) {
		haveUser = true;
		WIN32_FILE_ATTRIBUTE_DATA fad = {};
		if (GetFileAttributesExW(userPath.c_str(), GetFileExInfoStandard, &fad))
			userTime = fad.ftLastWriteTime;
	}

	// 2. Installer-provisioned machine credentials (%ProgramData%), ONLY if the file and folder are plain and
	//    owned by SYSTEM/Administrators (a file planted by another standard user is ignored).
	SunshineCredentials sharedCreds;
	FILETIME sharedTime = {};
	std::string sharedCipher;
	bool haveShared = readTrustedFile(getProgramDataCredsPath(), sharedCipher, &sharedTime) &&
			  decryptCredsBlob(sharedCipher, sharedCreds);

	if (haveShared && (!haveUser || CompareFileTime(&sharedTime, &userTime) > 0)) {
		// Newer installer-provisioned login (fresh install / reset): migrate it into per-user DPAPI so future
		// launches use the current user's own encrypted copy.
		if (!isProcessElevated() && !userPath.empty() &&
		    (!haveUser || userCreds.username != sharedCreds.username ||
		     userCreds.password != sharedCreds.password)) {
			std::string err;
			writeUserCredsFile(userPath, sharedCreds, err);
		}
		outCreds = std::move(sharedCreds);
		return true;
	}
	if (haveUser) {
		outCreds = std::move(userCreds);
		return true;
	}
	return false;
}

bool SunshineApi::saveCredentials(const SunshineCredentials &creds, bool preferMachineScope, std::string &outError)
{
	if (preferMachineScope && isProcessElevated()) {
		std::string cipher;
		if (encryptCredsBlob(creds, true, cipher, outError) &&
		    writeSecureProgramDataFile(L"sender.dat", cipher.data(), cipher.size(), outError)) {
			std::error_code ec;
			auto userPath = getLocalAppDataCredsPath();
			if (!userPath.empty())
				std::filesystem::remove(userPath, ec);
			return true;
		}
	}
	auto userPath = getLocalAppDataCredsPath();
	if (userPath.empty()) {
		if (outError.empty())
			outError = "Could not locate %LOCALAPPDATA% to save credentials";
		return false;
	}
	outError.clear();
	return writeUserCredsFile(userPath, creds, outError);
}

void SunshineApi::clearLocalSenderData()
{
	// Non-elevated safe: only the current user's own %LOCALAPPDATA% data. ProgramData is only touched by the
	// elevated --reset-sunshine path (after junction/owner checks).
	std::error_code ec;
	auto localDir = getLocalAppDataDir();
	if (!localDir.empty()) {
		std::filesystem::remove(localDir / L"sender.dat", ec);
		std::filesystem::remove(localDir / L"sender-settings.json", ec);
	}
}

std::map<std::string, std::string> SunshineApi::recommendedConfigForGpu(const GpuInfo &gpu, const std::string &presetId)
{
	return buildOptimalSunshineConfigMap(gpu, presetId);
}

bool SunshineApi::needsOptimization(const SenderSettings &settings, const GpuInfo &gpu)
{
	return settings.lastOptimizedGpuFingerprint.empty() ||
	       settings.lastOptimizedGpuFingerprint != gpu.fingerprint ||
	       settings.lastOptimizedConfigRevision < kCurrentConfigRevision;
}

bool SunshineApi::shouldReoptimizeAfterAdvancedSave(const std::string &oldPreset, const std::string &newPreset,
						    bool oldStartupUpdates, bool newStartupUpdates,
						    const SenderSettings &settings, const GpuInfo &gpu,
						    bool nonEncoderSettingChanged)
{
	bool presetChanged = (newPreset != oldPreset);
	bool otherChanged = (newStartupUpdates != oldStartupUpdates) || nonEncoderSettingChanged;
	return presetChanged || (!otherChanged && needsOptimization(settings, gpu));
}

bool SunshineApi::applyOptimalSettings(const SunshineCredentials &creds, const GpuInfo &gpu,
				       const std::string &presetId, bool preferLiveApi, std::string &outSummary,
				       std::string &outError, uint16_t webPort)
{
	const std::string effectivePreset = presetId.empty() ? "auto" : toLowerCopy(presetId);
	auto optimal = buildOptimalSunshineConfigMap(gpu, effectivePreset);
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
					json origJson = cfgJson;
					for (const auto &kv : optimal) {
						if (kv.second.empty()) {
							cfgJson.erase(kv.first);
						} else {
							cfgJson[kv.first] = kv.second;
						}
					}
					if (cfgJson == origJson) {
						// Already matches all recommended keys: skip POST and restart so
						// active streams are never interrupted for a no-op.
						applied = true;
					} else {
						auto postResp = loopbackRequest(L"POST", L"/api/config", creds,
										cfgJson.dump(), webPort, 5000);
						if (postResp.connected && postResp.statusCode == 200) {
							// Ask Sunshine to apply & restart cleanly
							loopbackRequest(L"POST", L"/api/restart", creds, "{}", webPort,
									5000);
							applied = true;
						}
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
		std::string beforeConf;
		bool hadBefore = readTrustedFile(confPath, beforeConf);
		if (!writeConfigMapToSunshineConf(confPath, optimal, true)) {
			outError = "Could not update sunshine.conf (log in above or run as Admin).";
			return false;
		}
		std::string afterConf;
		bool unchanged = hadBefore && readTrustedFile(confPath, afterConf) && (beforeConf == afterConf);
		std::string svcErr;
		// Start Sunshine if stopped; only restart an already-running Sunshine when config actually changed
		startOrRestartService(!unchanged, svcErr);
		applied = true;
	}

	{
		std::lock_guard<std::mutex> lock(g_settingsMutex);
		SenderSettings st = loadSettingsLocked();
		st.encoderPreset = effectivePreset;
		st.lastOptimizedGpuFingerprint = gpu.fingerprint;
		st.lastOptimizedConfigRevision = kCurrentConfigRevision;
		saveSettingsLocked(st);
	}

	outSummary = "Optimized for " + gpu.name + ": " + describeOptimalPreset(gpu, effectivePreset);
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
	if (!isSafeSunshineConfigDir(configDir)) {
		outLog = "Refusing to modify Sunshine config: folder is a link or has an untrusted owner.";
		return false;
	}

	// 1. Detect Gaming PC GPU & apply optimal dual-PC settings into sunshine.conf
	GpuInfo gpu = detectHardware();
	SenderSettings existingSt = loadSettings();
	auto optimal = buildOptimalSunshineConfigMap(gpu, existingSt.encoderPreset);
	std::filesystem::path confPath = configDir / L"sunshine.conf";
	if (!writeConfigMapToSunshineConf(confPath, optimal, true)) {
		outLog = "Could not write Sunshine configuration.";
		return false;
	}

	// 2. Auto-configure local credentials ONLY if Sunshine doesn't have a user login yet
	std::filesystem::path statePath = configDir / L"sunshine_state.json";
	bool hasExistingCreds = false;
	std::string stateText;
	if (readTrustedFile(statePath, stateText)) {
		try {
			json j = json::parse(stateText);
			if (j.contains("root") && j["root"].is_object()) {
				const auto &r = j["root"];
				hasExistingCreds = !r.value("username", "").empty() && !r.value("password", "").empty();
			} else if (!j.value("username", "").empty() && !j.value("password", "").empty()) {
				hasExistingCreds = true;
			}
		} catch (...) {
		}
	} else if (GetFileAttributesW(statePath.c_str()) != INVALID_FILE_ATTRIBUTES) {
		// State file exists but is a link / untrusted / unreadable: never overwrite the user's Sunshine login.
		hasExistingCreds = true;
	}

	bool createdFreshCreds = false;
	if (!hasExistingCreds) {
		SunshineCredentials creds;
		creds.username = "moonlightobs";
		creds.password = generateRandomPassword(24);
		if (creds.password.size() != 24) {
			// Fail closed: never provision a predictable Sunshine password
			outLog = "Secure random number generator unavailable; Sunshine login was not created.";
			return false;
		}
		DWORD exitCode = 1;
		std::wstring args = L"--creds " + utf8ToWide(creds.username) + L" " + utf8ToWide(creds.password);
		if (runHiddenProcess(sunshineExe.wstring(), args, exitCode) && exitCode == 0) {
			std::string saveErr;
			saveCredentials(creds, true, saveErr);
			createdFreshCreds = true;
		}
	}

	{
		std::lock_guard<std::mutex> lock(g_settingsMutex);
		SenderSettings st = loadSettingsLocked();
		st.autoOptimize = true;
		if (st.encoderPreset.empty())
			st.encoderPreset = "auto";
		st.lastOptimizedGpuFingerprint = gpu.fingerprint;
		st.lastOptimizedConfigRevision = kCurrentConfigRevision;
		saveSettingsLocked(st);
	}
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

	// 2. Clear local Sunshine config, saved password/state, and Sender data completely (never through links)
	std::filesystem::path configDir = sunshineDir / L"config";
	if (!isSafeSunshineConfigDir(configDir)) {
		outLog = "Refusing to reset Sunshine config: folder is a link or has an untrusted owner.";
		return false;
	}
	deleteSunshineConfigFile(configDir, L"sunshine_state.json");
	deleteSunshineConfigFile(configDir, L"sunshine_state.json.bak");
	deleteSunshineConfigFile(configDir, L"sunshine.conf");
	clearLocalSenderData();
	if (isProcessElevated()) {
		deleteProgramDataFile(L"sender.dat");
		deleteProgramDataFile(L"sender-settings.json");
	}

	// 3. Re-initialize fresh Sunshine login, DPAPI saved credentials, optimal GPU config, and restart service
	if (!setupSunshineForDualPc(outLog)) {
		return false;
	}
	outLog = "Reset complete. Fresh Sunshine login and optimal settings applied.";
	return true;
}

bool SunshineApi::uninstallProgramDataCleanup()
{
	if (!isProcessElevated()) {
		return false;
	}
	std::filesystem::path dir = getProgramDataDir();
	// Only ever clean up a genuine admin-owned directory (never follow a planted junction or symlink)
	if (!isTrustedDirectory(dir)) {
		return false;
	}
	deleteProgramDataFile(L"sender.dat");
	deleteProgramDataFile(L"sender-settings.json");
	RemoveDirectoryW(dir.c_str()); // succeeds only if empty, never follows junctions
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
	if (!needsOptimization(st, gpu)) {
		outLog = "GPU and tuning profile unchanged; nothing to do.";
		return true;
	}

	// GPU changed or recommended Sunshine tuning profile updated! Wait briefly for SunshineService on boot, then re-tune.
	SunshineCredentials creds;
	loadCredentials(creds);
	for (int i = 0; i < 10; ++i) {
		// Never send the Sunshine login anywhere until SunshineService is actually running
		if (queryServiceState() == SunshineServiceState::Running) {
			auto poll = pollStatus(creds);
			if (poll.reachable)
				break;
		}
		Sleep(1000);
	}

	std::string summary, err;
	bool ok = applyOptimalSettings(creds, gpu, st.encoderPreset, true, summary, err);
	outLog = ok ? summary : err;
	return ok;
}

bool SunshineApi::getPendingPairings(const SunshineCredentials &creds, std::vector<PendingPairing> &outPairings,
				     bool &outAuthRequired, std::string &outError, uint16_t webPort)
{
	outPairings.clear();
	outAuthRequired = false;
	outError.clear();
	auto pinResp = loopbackRequest(L"GET", L"/api/pin", creds, "", webPort, 3000);
	if (!pinResp.connected) {
		outError = pinResp.error;
		return false;
	}
	if (pinResp.statusCode == 401 || pinResp.statusCode == 403) {
		outAuthRequired = true;
		outError = "Sunshine rejected login credentials.";
		return false;
	}
	if (pinResp.statusCode != 200) {
		outError = "Unexpected response from Sunshine (HTTP " + std::to_string(pinResp.statusCode) + ").";
		return false;
	}
	parsePendingPairingsJson(pinResp.body, outPairings);
	return true;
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
		parsePendingPairingsJson(pinResp.body, res.pendingPairings);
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
		outError = resp.listenerRejected ? resp.error : "Local Sunshine is not running yet.";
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

bool SunshineApi::changeCredentials(const SunshineCredentials &currentCreds, const SunshineCredentials &newCreds,
				    std::string &outError, uint16_t webPort)
{
	if (!currentCreds.valid()) {
		outError = "Not signed in to Sunshine.";
		return false;
	}
	if (!newCreds.valid()) {
		outError = "New username and password cannot be empty.";
		return false;
	}
	auto hasControl = [](const std::string &s) {
		return std::any_of(s.begin(), s.end(), [](unsigned char c) { return c < 0x20 || c == 0x7F; });
	};
	if (hasControl(newCreds.username) || hasControl(newCreds.password)) {
		outError = "Username and password cannot contain control characters.";
		return false;
	}

	json body;
	body["currentUsername"] = currentCreds.username;
	body["currentPassword"] = currentCreds.password;
	body["newUsername"] = newCreds.username;
	body["newPassword"] = newCreds.password;
	body["confirmNewPassword"] = newCreds.password;

	auto resp = loopbackRequest(L"POST", L"/api/password", currentCreds, body.dump(), webPort, 5000);
	if (!resp.connected) {
		outError = resp.listenerRejected ? resp.error : "Could not reach local Sunshine.";
		return false;
	}
	if (resp.statusCode == 401 || resp.statusCode == 403) {
		outError = "Sunshine rejected the current credentials.";
		return false;
	}
	try {
		json j = json::parse(resp.body);
		if (resp.statusCode == 200 && j.value("status", false)) {
			std::string saveErr;
			saveCredentials(newCreds, false, saveErr);
			return true;
		}
		std::string errMsg = j.value("error", "");
		if (!errMsg.empty()) {
			outError = errMsg;
			return false;
		}
	} catch (...) {
	}
	outError = "Failed to update Sunshine login (HTTP " + std::to_string(resp.statusCode) + ").";
	return false;
}

namespace {

std::string shortWindowsDisplayName(const std::string &raw)
{
	if (raw.rfind("\\\\.\\", 0) == 0) {
		return raw.substr(4);
	}
	return raw;
}

int parseDisplayOrdinal(const std::string &devName)
{
	size_t pos = devName.find_last_not_of("0123456789");
	if (pos != std::string::npos && pos + 1 < devName.size()) {
		try {
			return std::stoi(devName.substr(pos + 1));
		} catch (...) {
		}
	}
	return 9999;
}

std::string readConfKeyValue(const std::filesystem::path &confPath, const std::string &keyLower)
{
	std::string text;
	if (!readTrustedFile(confPath, text)) {
		// Fallback for readable config file even if non-elevated user reads Program Files\Sunshine\config\sunshine.conf
		std::ifstream in(confPath, std::ios::binary);
		if (!in.is_open()) {
			return {};
		}
		text.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	}
	std::istringstream iss(text);
	std::string line;
	std::string found;
	while (std::getline(iss, line)) {
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		size_t eq = line.find('=');
		if (eq == std::string::npos)
			continue;
		std::string k = line.substr(0, eq);
		while (!k.empty() && std::isspace(static_cast<unsigned char>(k.front())))
			k.erase(k.begin());
		while (!k.empty() && std::isspace(static_cast<unsigned char>(k.back())))
			k.pop_back();
		if (toLowerCopy(k) == keyLower) {
			std::string v = line.substr(eq + 1);
			while (!v.empty() && std::isspace(static_cast<unsigned char>(v.front())))
				v.erase(v.begin());
			while (!v.empty() && std::isspace(static_cast<unsigned char>(v.back())))
				v.pop_back();
			found = v;
		}
	}
	return found;
}

std::map<std::string, std::string> queryWin32MonitorFriendlyNames()
{
	std::map<std::string, std::string> out;
	UINT32 numPaths = 0, numModes = 0;
	if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &numPaths, &numModes) != ERROR_SUCCESS || numPaths == 0) {
		return out;
	}
	std::vector<DISPLAYCONFIG_PATH_INFO> paths(numPaths);
	std::vector<DISPLAYCONFIG_MODE_INFO> modes(numModes);
	if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &numPaths, paths.data(), &numModes, modes.data(), nullptr) !=
	    ERROR_SUCCESS) {
		return out;
	}
	for (UINT32 i = 0; i < numPaths; ++i) {
		DISPLAYCONFIG_SOURCE_DEVICE_NAME src = {};
		src.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
		src.header.size = sizeof(src);
		src.header.adapterId = paths[i].sourceInfo.adapterId;
		src.header.id = paths[i].sourceInfo.id;
		if (DisplayConfigGetDeviceInfo(&src.header) != ERROR_SUCCESS)
			continue;

		DISPLAYCONFIG_TARGET_DEVICE_NAME tgt = {};
		tgt.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
		tgt.header.size = sizeof(tgt);
		tgt.header.adapterId = paths[i].targetInfo.adapterId;
		tgt.header.id = paths[i].targetInfo.id;
		if (DisplayConfigGetDeviceInfo(&tgt.header) != ERROR_SUCCESS)
			continue;

		std::string gdiName = toLowerCopy(wideToUtf8(src.viewGdiDeviceName));
		std::string friendly = wideToUtf8(tgt.monitorFriendlyDeviceName);
		if (!gdiName.empty() && !friendly.empty()) {
			out[gdiName] = friendly;
		}
	}
	return out;
}

} // namespace

std::vector<DisplayOutputInfo> SunshineApi::parseSunshineDisplayLogJson(const std::string &logText)
{
	std::vector<DisplayOutputInfo> result;
	const std::string marker = "Currently available display devices:";
	size_t pos = logText.rfind(marker);
	if (pos == std::string::npos) {
		return result;
	}
	size_t arrStart = logText.find('[', pos + marker.size());
	if (arrStart == std::string::npos) {
		return result;
	}
	int depth = 0;
	bool inStr = false;
	bool escaped = false;
	size_t arrEnd = std::string::npos;
	for (size_t i = arrStart; i < logText.size(); ++i) {
		char c = logText[i];
		if (inStr) {
			if (escaped) {
				escaped = false;
			} else if (c == '\\') {
				escaped = true;
			} else if (c == '"') {
				inStr = false;
			}
			continue;
		}
		if (c == '"') {
			inStr = true;
		} else if (c == '[') {
			++depth;
		} else if (c == ']') {
			--depth;
			if (depth == 0) {
				arrEnd = i;
				break;
			}
		}
	}
	if (arrEnd == std::string::npos) {
		return result;
	}
	try {
		json arr = json::parse(logText.substr(arrStart, arrEnd - arrStart + 1));
		if (!arr.is_array()) {
			return result;
		}
		for (const auto &item : arr) {
			if (!item.is_object())
				continue;
			std::string deviceId = item.value("device_id", "");
			std::string displayName = item.value("display_name", "");
			std::string friendly = item.value("friendly_name", "");
			if (deviceId.empty() && displayName.empty())
				continue;

			DisplayOutputInfo info;
			info.outputId = !deviceId.empty() ? deviceId : displayName;
			info.deviceName = shortWindowsDisplayName(displayName);
			info.friendlyName = friendly;
			if (item.contains("info") && item["info"].is_object()) {
				const auto &inf = item["info"];
				info.isPrimary = inf.value("primary", false);
				if (inf.contains("resolution") && inf["resolution"].is_object()) {
					info.width = inf["resolution"].value("width", 0);
					info.height = inf["resolution"].value("height", 0);
				}
				if (inf.contains("refresh_rate") && inf["refresh_rate"].is_object() &&
				    inf["refresh_rate"].contains("value") && inf["refresh_rate"]["value"].is_object()) {
					const auto &val = inf["refresh_rate"]["value"];
					int64_t num = val.value("numerator", 0LL);
					int64_t den = val.value("denominator", 0LL);
					if (num > 0 && den > 0) {
						info.refreshHz = static_cast<int>((num + den / 2) / den);
					}
				}
			}
			result.push_back(std::move(info));
		}
	} catch (...) {
	}
	return result;
}

std::string SunshineApi::formatDisplayOutputLabel(const DisplayOutputInfo &disp, const std::string &primaryTag)
{
	std::string name = !disp.friendlyName.empty() ? disp.friendlyName
						      : (!disp.deviceName.empty() ? disp.deviceName : disp.outputId);
	std::string details;
	if (disp.width > 0 && disp.height > 0) {
		details = std::to_string(disp.width) + "x" + std::to_string(disp.height);
		if (disp.refreshHz > 0) {
			details += " @ " + std::to_string(disp.refreshHz) + "Hz";
		}
	}
	if (disp.isPrimary && !primaryTag.empty()) {
		if (!details.empty())
			details += ", ";
		details += primaryTag;
	}

	std::string label = name;
	if (!details.empty()) {
		label += " (" + details + ")";
	}
	if (!disp.deviceName.empty() && disp.deviceName != name) {
		label += " [" + disp.deviceName + "]";
	}
	return label;
}

std::vector<DisplayOutputInfo> SunshineApi::listDisplayOutputs(const SunshineCredentials &creds, uint16_t webPort)
{
	// 1. Pull Sunshine's own persistent {GUID} map from /api/logs or sunshine.log
	std::string logText;
	if (creds.valid()) {
		auto resp = loopbackRequest(L"GET", L"/api/logs", creds, "", webPort, 2000);
		if (resp.connected && resp.statusCode == 200 && !resp.body.empty()) {
			logText = std::move(resp.body);
		}
	}
	if (logText.empty()) {
		std::filesystem::path logPath =
			std::filesystem::path(findSunshineInstallDir()) / L"config" / L"sunshine.log";
		std::ifstream in(logPath, std::ios::binary);
		if (in.is_open()) {
			in.seekg(0, std::ios::end);
			std::streamoff sz = in.tellg();
			constexpr std::streamoff kMaxTail = 512 * 1024;
			if (sz > kMaxTail) {
				in.seekg(sz - kMaxTail, std::ios::beg);
			} else {
				in.seekg(0, std::ios::beg);
			}
			logText.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		}
	}

	auto logDisplays = parseSunshineDisplayLogJson(logText);
	std::map<std::string, DisplayOutputInfo> logByShortName;
	for (const auto &d : logDisplays) {
		if (!d.deviceName.empty()) {
			logByShortName[toLowerCopy(d.deviceName)] = d;
		}
	}

	// 2. Enumerate live active Windows displays and attach Sunshine's persistent {GUID} when available
	auto friendlyByGdi = queryWin32MonitorFriendlyNames();
	std::vector<DisplayOutputInfo> result;

	DISPLAY_DEVICEW dd = {};
	dd.cb = sizeof(dd);
	for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); ++i) {
		if (!(dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP))
			continue;
		std::string rawGdi = wideToUtf8(dd.DeviceName);
		if (rawGdi.empty())
			continue;

		DEVMODEW dm = {};
		dm.dmSize = sizeof(dm);
		if (!EnumDisplaySettingsW(dd.DeviceName, ENUM_CURRENT_SETTINGS, &dm))
			continue;

		DisplayOutputInfo info;
		info.deviceName = shortWindowsDisplayName(rawGdi);
		info.outputId = rawGdi;
		info.width = static_cast<int>(dm.dmPelsWidth);
		info.height = static_cast<int>(dm.dmPelsHeight);
		info.refreshHz = static_cast<int>(dm.dmDisplayFrequency);
		info.isPrimary = (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) != 0;

		auto fIt = friendlyByGdi.find(toLowerCopy(rawGdi));
		if (fIt != friendlyByGdi.end()) {
			info.friendlyName = fIt->second;
		}

		auto logIt = logByShortName.find(toLowerCopy(info.deviceName));
		if (logIt != logByShortName.end()) {
			if (!logIt->second.outputId.empty()) {
				info.outputId = logIt->second.outputId;
			}
			if (info.friendlyName.empty() && !logIt->second.friendlyName.empty()) {
				info.friendlyName = logIt->second.friendlyName;
			}
			if (logIt->second.refreshHz > 0 && std::abs(logIt->second.refreshHz - info.refreshHz) <= 1) {
				info.refreshHz = logIt->second.refreshHz;
			}
		}

		result.push_back(std::move(info));
	}

	if (result.empty()) {
		result = std::move(logDisplays);
	}

	std::sort(result.begin(), result.end(), [](const DisplayOutputInfo &a, const DisplayOutputInfo &b) {
		if (a.isPrimary != b.isPrimary)
			return a.isPrimary && !b.isPrimary;
		int oa = parseDisplayOrdinal(a.deviceName);
		int ob = parseDisplayOrdinal(b.deviceName);
		if (oa != ob)
			return oa < ob;
		return a.deviceName < b.deviceName;
	});
	return result;
}

std::string SunshineApi::getCurrentOutputName(const SunshineCredentials &creds, uint16_t webPort)
{
	if (creds.valid()) {
		auto resp = loopbackRequest(L"GET", L"/api/config", creds, "", webPort, 2500);
		if (resp.connected && resp.statusCode == 200) {
			try {
				json j = json::parse(resp.body);
				if (j.is_object() && j.contains("output_name") && j["output_name"].is_string()) {
					std::string v = j["output_name"].get<std::string>();
					while (!v.empty() && std::isspace(static_cast<unsigned char>(v.front())))
						v.erase(v.begin());
					while (!v.empty() && std::isspace(static_cast<unsigned char>(v.back())))
						v.pop_back();
					return v;
				}
				if (j.is_object()) {
					return {};
				}
			} catch (...) {
			}
		}
	}
	return readConfKeyValue(std::filesystem::path(findSunshineInstallDir()) / L"config" / L"sunshine.conf",
				"output_name");
}

bool SunshineApi::applyOutputName(const SunshineCredentials &creds, const std::string &outputName, bool restartSunshine,
				  std::string &outError, uint16_t webPort)
{
	std::string clean = outputName;
	while (!clean.empty() && std::isspace(static_cast<unsigned char>(clean.front())))
		clean.erase(clean.begin());
	while (!clean.empty() && std::isspace(static_cast<unsigned char>(clean.back())))
		clean.pop_back();
	if (clean.size() > 256 ||
	    std::any_of(clean.begin(), clean.end(), [](unsigned char c) { return c < 0x20 || c == 0x7F; })) {
		outError = "Invalid display output identifier.";
		return false;
	}

	if (creds.valid()) {
		auto getResp = loopbackRequest(L"GET", L"/api/config", creds, "", webPort, 4000);
		if (getResp.connected && getResp.statusCode == 200) {
			try {
				json cfg = json::parse(getResp.body);
				if (cfg.is_object()) {
					cfg.erase("status");
					cfg.erase("platform");
					cfg.erase("version");
					json orig = cfg;
					if (clean.empty()) {
						cfg.erase("output_name");
					} else {
						cfg["output_name"] = clean;
					}
					if (cfg == orig) {
						return true;
					}
					auto postResp = loopbackRequest(L"POST", L"/api/config", creds, cfg.dump(),
									webPort, 5000);
					if (postResp.connected && postResp.statusCode == 200) {
						if (restartSunshine) {
							loopbackRequest(L"POST", L"/api/restart", creds, "{}", webPort,
									5000);
						}
						return true;
					}
					outError = "Sunshine rejected display update (HTTP " +
						   std::to_string(postResp.statusCode) + ").";
					return false;
				}
			} catch (...) {
			}
		}
	}

	std::filesystem::path confPath = std::filesystem::path(findSunshineInstallDir()) / L"config" / L"sunshine.conf";
	std::string beforeConf;
	bool hadBefore = readTrustedFile(confPath, beforeConf);
	if (!writeConfigMapToSunshineConf(confPath, {{"output_name", clean}}, true)) {
		outError = "Could not update sunshine.conf (sign in to Sunshine or run as Admin).";
		return false;
	}
	std::string afterConf;
	bool unchanged = hadBefore && readTrustedFile(confPath, afterConf) && (beforeConf == afterConf);
	if (restartSunshine && !unchanged) {
		std::string svcErr;
		startOrRestartService(true, svcErr);
	}
	return true;
}

} // namespace moonlight_sender
