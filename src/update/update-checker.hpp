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

	using DownloadProgressCallback = std::function<void(uint64_t bytesDone, uint64_t bytesTotal)>;

	// Queries GitHub Releases API (/releases/latest) over HTTPS.
	static UpdateCheckResult checkForUpdates(const std::string &currentVersion,
						 const std::string &githubRepo = kGithubRepo);

	// Returns true iff an update is newer than currentVersion AND has not been dismissed for startup popups.
	static bool shouldPromptOnStartup(const std::string &currentVersion, const std::string &latestVersion,
					  const std::string &dismissedVersion);

	// Downloads a release installer URL to destFilePath (follows GitHub CDN redirects).
	static bool downloadFile(const std::string &url, const std::string &destFilePath,
				 const std::string &userAgent, DownloadProgressCallback progressCb,
				 const std::atomic<bool> *cancelFlag, std::string &outError);

	// Pure parsing & semver helpers (exposed for unit tests)
	static std::string normalizeVersion(const std::string &ver);
	// Returns < 0 if a < b, 0 if a == b, > 0 if a > b
	static int compareSemver(const std::string &a, const std::string &b);
	static bool parseGitHubReleaseJson(const std::string &jsonBody, ReleaseInfo &outInfo);
};

} // namespace moonlight_obs
