/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 Tulantro LLC (Paragon Tweaks)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace moonlight_obs {

struct ReleaseInfo {
	std::string version;            // Normalized semver without leading 'v', e.g. "0.2.0"
	std::string tagName;            // Raw GitHub tag_name, e.g. "v0.2.0"
	std::string title;              // Release name
	std::string releaseNotes;       // Release body (markdown)
	std::string htmlUrl;            // https://github.com/Paragon-Tweaks/moonlight-obs/releases/tag/v0.2.0
	std::string installerUrl;       // Direct download URL to Windows .exe installer asset (if present)
	std::string installerFileName;  // e.g. "MoonlightOBS-Setup-0.2.0.exe"
	uint64_t installerSize = 0;
};

enum class UpdateCheckStatus {
	UpToDate,
	UpdateAvailable,
	Error,
};

struct UpdateCheckResult {
	UpdateCheckStatus status = UpdateCheckStatus::Error;
	std::string currentVersion;
	ReleaseInfo latest;
	std::string errorMessage;
};

class UpdateChecker {
public:
	static constexpr const char *kGithubRepo = "Paragon-Tweaks/moonlight-obs";
	static constexpr const char *kReleasesPageUrl = "https://github.com/Paragon-Tweaks/moonlight-obs/releases";
	// Fixed, safe filename used for the downloaded installer inside %TEMP% (never the server-supplied name).
	static constexpr const char *kSafeInstallerFileName = "MoonlightOBS-Setup-Update.exe";
	// Hard upper bound for downloaded installer size (256 MiB) to guard against runaway responses.
	static constexpr uint64_t kMaxInstallerBytes = 256ULL * 1024 * 1024;

	using DownloadProgressCallback = std::function<void(uint64_t bytesDone, uint64_t bytesTotal)>;

	// Queries GitHub Releases API (/releases/latest) over HTTPS.
	static UpdateCheckResult checkForUpdates(const std::string &currentVersion,
						 const std::string &githubRepo = kGithubRepo);

	// Returns true iff an update is newer than currentVersion AND has not been dismissed for startup popups.
	static bool shouldPromptOnStartup(const std::string &currentVersion, const std::string &latestVersion,
					  const std::string &dismissedVersion);

	// Pure state decision for launching a downloaded & verified installer (never launch if user cancelled).
	static bool shouldLaunchVerifiedInstaller(bool verifiedOk, bool cancelled) { return verifiedOk && !cancelled; }

	// Downloads a release installer URL to destFilePath. HTTPS only; every redirect hop is validated against the
	// trusted GitHub download hosts (never follows HTTPS -> HTTP or off-GitHub redirects).
	static bool downloadFile(const std::string &url, const std::string &destFilePath,
				 const std::string &userAgent, DownloadProgressCallback progressCb,
				 const std::atomic<bool> *cancelFlag, std::string &outError);

	// Windows: Downloads a release installer directly into a freshly created random-named %TEMP% subdirectory
	// (with an Administrators/SYSTEM-only DACL when elevated) using an exclusive write handle (CREATE_NEW,
	// dwShareMode=0, FILE_FLAG_OPEN_REPARSE_POINT), enforces kMaxInstallerBytes and exact Content-Length
	// completion, then marks read-only and reopens GENERIC_READ + FILE_SHARE_READ while verifying exact
	// NTFS file identity before returning the locked handle in *outLockedHandle.
	static bool downloadInstallerLocked(const std::string &url, const std::string &userAgent,
					    DownloadProgressCallback progressCb, const std::atomic<bool> *cancelFlag,
					    std::string &outFilePath, void **outLockedHandle, std::string &outError);

	// Windows helpers exposed for lock/TOCTOU unit testing, canonical launch path resolution, and cleanup.
	static bool createLockedTempInstallerFile(std::string &outFilePath, void **outWriteHandle,
						  std::string &outError);
	static bool transitionToReadOnlyLock(void *&inOutHandle, std::string &outError);
	static std::string resolveLockedLaunchPath(void *lockedHandle);
	static void cleanupTempInstaller(const std::string &filePath, void *&lockedHandle);

	// Pure parsing & semver helpers (exposed for unit tests)
	static std::string normalizeVersion(const std::string &ver);
	// Returns < 0 if a < b, 0 if a == b, > 0 if a > b
	static int compareSemver(const std::string &a, const std::string &b);
	// Untrusted html_url / installer asset URLs are dropped (htmlUrl falls back to kReleasesPageUrl).
	static bool parseGitHubReleaseJson(const std::string &jsonBody, ReleaseInfo &outInfo,
					   const std::string &githubRepo = kGithubRepo);

	// URL / filename validation (exposed for unit tests)
	// https:// + trusted GitHub download host (github.com, objects/release-assets/github-releases.githubusercontent.com),
	// default port, no embedded credentials, no backslashes or control characters.
	static bool isTrustedDownloadUrl(const std::string &url);
	// https://github.com/<repo>/releases/download/<tag>/<asset> with no path traversal.
	static bool isTrustedInstallerUrl(const std::string &url, const std::string &githubRepo = kGithubRepo);
	// https://github.com/<repo>/... (release page links opened in the user's browser).
	static bool isTrustedReleasePageUrl(const std::string &url, const std::string &githubRepo = kGithubRepo);
	// Strict filename-only component: [A-Za-z0-9._-], must end in .exe, no leading dot, no "..".
	// Returns kSafeInstallerFileName if the input does not qualify.
	static std::string sanitizeInstallerFileName(const std::string &name);

	// Windows: WinVerifyTrust (full chain revocation) + leaf signer subject must belong to London Green,
	// Tulantro LLC, or Paragon Tweaks. Returns false (with outError) for unsigned/tampered/foreign binaries.
	static bool verifyInstallerSignature(const std::string &filePath, std::string &outError);
	static bool verifyInstallerSignatureHandle(const std::string &filePath, void *fileHandle,
						   std::string &outError);
};

} // namespace moonlight_obs
