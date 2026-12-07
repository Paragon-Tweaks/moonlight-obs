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

#include "update/update-checker.hpp"

#include <QDialog>
#include <atomic>
#include <string>
#include <thread>

class QLabel;
class QProgressBar;
class QPushButton;

namespace moonlight_obs {

class UpdateDialog : public QDialog {
	Q_OBJECT

public:
	// If `fromStartupPopup` is true, dismissing/closing records `dismissedUpdateVersion` in PluginConfig
	// so this version is never shown again on OBS startup (until an even newer version is published).
	UpdateDialog(const std::string &currentVersion, const ReleaseInfo &release, bool fromStartupPopup,
		     QWidget *parent = nullptr);
	~UpdateDialog() override;

protected:
	void reject() override;

private:
	void onDownloadAndInstallClicked();
	void onOpenGitHubClicked();
	void onDismissClicked();
	void finishDownload(bool ok, const std::string &savedPath, const std::string &error, void *lockedHandle);
	void releaseLockedHandle();

	std::string currentVersion_;
	ReleaseInfo release_;
	bool fromStartupPopup_ = false;
	bool downloading_ = false;
	bool closeAfterCancel_ = false;
	void *lockedInstallerHandle_ = nullptr;

	QLabel *statusLabel_ = nullptr;
	QProgressBar *progressBar_ = nullptr;
	QPushButton *downloadBtn_ = nullptr;
	QPushButton *githubBtn_ = nullptr;
	QPushButton *dismissBtn_ = nullptr;

	std::atomic<bool> cancelFlag_{false};
	std::thread downloadThread_;
};

} // namespace moonlight_obs
