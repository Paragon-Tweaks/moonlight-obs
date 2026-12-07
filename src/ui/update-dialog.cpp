/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 Tulantro LLC (Paragon Tweaks)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "update-dialog.hpp"
#include "config/plugin-config.hpp"

#include <QDesktopServices>
#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QMetaObject>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QTextBrowser>
#include <QUrl>
#include <QVBoxLayout>

#include <filesystem>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace moonlight_obs {

UpdateDialog::UpdateDialog(const std::string &currentVersion, const ReleaseInfo &release, bool fromStartupPopup,
			   QWidget *parent)
	: QDialog(parent),
	  currentVersion_(currentVersion),
	  release_(release),
	  fromStartupPopup_(fromStartupPopup)
{
	setWindowTitle("Moonlight OBS — Update Available");
	setModal(true);
	setMinimumSize(520, 380);

	auto *root = new QVBoxLayout(this);
	root->setSpacing(10);
	root->setContentsMargins(16, 16, 16, 16);

	auto *heading = new QLabel(
		QString("<b>Moonlight OBS v%1 is available</b>").arg(QString::fromStdString(release_.version)), this);
	QFont f = heading->font();
	f.setPointSize(f.pointSize() + 3);
	heading->setFont(f);
	root->addWidget(heading);

	auto *sub = new QLabel(
		QString("Installed version: <b>v%1</b>  →  Latest release: <b>v%2</b> (by Paragon Tweaks)")
			.arg(QString::fromStdString(currentVersion_), QString::fromStdString(release_.version)),
		this);
	root->addWidget(sub);

	auto *notes = new QTextBrowser(this);
	notes->setOpenExternalLinks(true);
	notes->setReadOnly(true);
	QString body = QString::fromStdString(release_.releaseNotes);
	if (body.trimmed().isEmpty()) {
		body = "See the GitHub release page for full release notes.";
	}
	notes->setMarkdown(body);
	root->addWidget(notes, 1);

	progressBar_ = new QProgressBar(this);
	progressBar_->setRange(0, 100);
	progressBar_->setValue(0);
	progressBar_->setVisible(false);
	root->addWidget(progressBar_);

	statusLabel_ = new QLabel(
		fromStartupPopup_
			? "Dismissing hides notifications for this version until the next release."
			: "",
		this);
	statusLabel_->setWordWrap(true);
	statusLabel_->setStyleSheet("color: #9aa0a6;");
	root->addWidget(statusLabel_);

	auto *btnRow = new QHBoxLayout();
	githubBtn_ = new QPushButton("View on GitHub", this);
	connect(githubBtn_, &QPushButton::clicked, this, &UpdateDialog::onOpenGitHubClicked);
	btnRow->addWidget(githubBtn_);

	btnRow->addStretch();

	dismissBtn_ = new QPushButton(fromStartupPopup_ ? "Dismiss This Version" : "Close", this);
	connect(dismissBtn_, &QPushButton::clicked, this, &UpdateDialog::onDismissClicked);
	btnRow->addWidget(dismissBtn_);

	downloadBtn_ = new QPushButton(
		release_.installerUrl.empty() ? "Download Release" : "Download && Run Installer", this);
	downloadBtn_->setDefault(true);
	connect(downloadBtn_, &QPushButton::clicked, this, &UpdateDialog::onDownloadAndInstallClicked);
	btnRow->addWidget(downloadBtn_);

	root->addLayout(btnRow);
}

UpdateDialog::~UpdateDialog()
{
	cancelFlag_.store(true);
	if (downloadThread_.joinable()) {
		downloadThread_.join();
	}
}

void UpdateDialog::reject()
{
	cancelFlag_.store(true);
	if (downloadThread_.joinable()) {
		downloadThread_.join();
	}
	if (fromStartupPopup_) {
		PluginConfig::instance().setDismissedUpdateVersion(release_.version);
	}
	QDialog::reject();
}

void UpdateDialog::onDismissClicked()
{
	if (downloading_) {
		cancelFlag_.store(true);
		statusLabel_->setText("Cancelling download...");
		dismissBtn_->setEnabled(false);
		return;
	}
	reject();
}

void UpdateDialog::onOpenGitHubClicked()
{
	QDesktopServices::openUrl(QUrl(QString::fromStdString(release_.htmlUrl)));
}

void UpdateDialog::onDownloadAndInstallClicked()
{
	if (release_.installerUrl.empty()) {
		QDesktopServices::openUrl(QUrl(QString::fromStdString(release_.htmlUrl)));
		accept();
		return;
	}

	if (downloading_) {
		return;
	}
	downloading_ = true;
	cancelFlag_.store(false);
	downloadBtn_->setEnabled(false);
	dismissBtn_->setText("Cancel");
	progressBar_->setVisible(true);
	progressBar_->setValue(0);
	statusLabel_->setText(
		QString("Downloading %1...").arg(QString::fromStdString(release_.installerFileName)));

	std::filesystem::path destPath = std::filesystem::temp_directory_path() /
					 (release_.installerFileName.empty()
						  ? ("MoonlightOBS-Setup-" + release_.version + ".exe")
						  : release_.installerFileName);
	std::string destStr = destPath.string();
	std::string url = release_.installerUrl;
	std::string ua = "moonlight-obs/" + currentVersion_ + " (Paragon Tweaks)";
	QPointer<UpdateDialog> guard(this);

	downloadThread_ = std::thread([guard, url, destStr, ua]() {
		std::string err;
		bool ok = UpdateChecker::downloadFile(
			url, destStr, ua,
			[guard](uint64_t done, uint64_t total) {
				int pct = (total > 0) ? static_cast<int>((done * 100) / total) : 0;
				if (!guard)
					return;
				QMetaObject::invokeMethod(
					guard.data(),
					[guard, pct]() {
						if (guard && guard->progressBar_) {
							guard->progressBar_->setValue(pct);
						}
					},
					Qt::QueuedConnection);
			},
			guard ? &guard->cancelFlag_ : nullptr, err);

		if (!guard)
			return;
		QMetaObject::invokeMethod(
			guard.data(),
			[guard, ok, destStr, err]() {
				if (guard) {
					guard->finishDownload(ok, destStr, err);
				}
			},
			Qt::QueuedConnection);
	});
}

void UpdateDialog::finishDownload(bool ok, const std::string &savedPath, const std::string &error)
{
	downloading_ = false;
	if (downloadThread_.joinable()) {
		downloadThread_.join();
	}

	if (!ok) {
		downloadBtn_->setEnabled(true);
		dismissBtn_->setEnabled(true);
		dismissBtn_->setText(fromStartupPopup_ ? "Dismiss This Version" : "Close");
		progressBar_->setVisible(false);
		statusLabel_->setText(QString("<span style='color:#e05555;'>%1</span>")
					      .arg(QString::fromStdString(error).toHtmlEscaped()));
		return;
	}

	progressBar_->setValue(100);
	statusLabel_->setText("Installer downloaded! Launching setup — please close OBS Studio when prompted.");

#ifdef _WIN32
	std::wstring wPath = QString::fromStdString(savedPath).toStdWString();
	ShellExecuteW(nullptr, L"open", wPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
	QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdString(savedPath)));
#endif
	accept();
}

} // namespace moonlight_obs
