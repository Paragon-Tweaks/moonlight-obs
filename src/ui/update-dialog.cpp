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

#include <obs-module.h>

#include <QDesktopServices>
#include <QFont>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QMetaObject>
#include <QPalette>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QTextBrowser>
#include <QTextDocument>
#include <QUrl>
#include <QVariant>
#include <QVBoxLayout>

#include <filesystem>
#include <memory>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace moonlight_obs {

namespace {

// Release notes are rendered from markdown: return a non-null empty resource so QTextDocument never
// falls through to local file / UNC reads (which could leak NTLM credentials), and never auto-open links.
class SafeNotesBrowser : public QTextBrowser {
public:
	using QTextBrowser::QTextBrowser;
	QVariant loadResource(int type, const QUrl & /*name*/) override
	{
		if (type == QTextDocument::ImageResource) {
			static const QImage kEmptyImg = []() {
				QImage img(1, 1, QImage::Format_ARGB32);
				img.fill(Qt::transparent);
				return img;
			}();
			return QVariant::fromValue(kEmptyImg);
		}
		return QVariant(QByteArray());
	}
};

QString trObs(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

void openTrustedReleasePage(const std::string &url)
{
	const std::string target = UpdateChecker::isTrustedReleasePageUrl(url) ? url
										  : std::string(UpdateChecker::kReleasesPageUrl);
	QDesktopServices::openUrl(QUrl(QString::fromStdString(target)));
}

} // namespace

UpdateDialog::UpdateDialog(const std::string &currentVersion, const ReleaseInfo &release, bool fromStartupPopup,
			   QWidget *parent)
	: QDialog(parent),
	  currentVersion_(currentVersion),
	  release_(release),
	  fromStartupPopup_(fromStartupPopup)
{
	setWindowTitle(trObs("Update.Title"));
	setModal(true);
	setMinimumSize(520, 380);

	auto *root = new QVBoxLayout(this);
	root->setSpacing(10);
	root->setContentsMargins(16, 16, 16, 16);

	auto *heading = new QLabel(trObs("Update.Heading")
					   .arg(QString::fromStdString(release_.version).toHtmlEscaped()),
				   this);
	QFont f = heading->font();
	f.setPointSize(f.pointSize() + 3);
	heading->setFont(f);
	root->addWidget(heading);

	auto *sub = new QLabel(trObs("Update.Subheading")
				       .arg(QString::fromStdString(currentVersion_).toHtmlEscaped(),
					    QString::fromStdString(release_.version).toHtmlEscaped()),
			       this);
	root->addWidget(sub);

	auto *notes = new SafeNotesBrowser(this);
	notes->setOpenExternalLinks(false);
	notes->setOpenLinks(false);
	notes->setReadOnly(true);
	connect(notes, &QTextBrowser::anchorClicked, this, [](const QUrl &link) {
		// Only ever open https://github.com/ links from release notes in the user's browser
		if (link.scheme() == QLatin1String("https") && link.host().compare("github.com", Qt::CaseInsensitive) == 0 &&
		    link.userInfo().isEmpty() && (link.port() == -1 || link.port() == 443)) {
			QDesktopServices::openUrl(link);
		}
	});
	QString body = QString::fromStdString(release_.releaseNotes);
	if (body.trimmed().isEmpty()) {
		body = trObs("Update.NoNotes");
	}
	// Strip markdown image tags before parsing so no external or UNC image URI is even queued
	body.remove(QRegularExpression(QStringLiteral(R"(!\[[^\]]*\]\([^)]*\))")));
	// Markdown only: raw HTML blocks/spans in release notes are NOT interpreted
	notes->document()->setMarkdown(body, QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub |
									      QTextDocument::MarkdownNoHTML));
	root->addWidget(notes, 1);

	progressBar_ = new QProgressBar(this);
	progressBar_->setRange(0, 100);
	progressBar_->setValue(0);
	progressBar_->setVisible(false);
	root->addWidget(progressBar_);

	statusLabel_ = new QLabel(fromStartupPopup_ ? trObs("Update.DismissHint") : QString(), this);
	statusLabel_->setWordWrap(true);
	statusLabel_->setStyleSheet("color: #9aa0a6;");
	statusLabel_->setVisible(!statusLabel_->text().isEmpty());
	root->addWidget(statusLabel_);

	auto *btnRow = new QHBoxLayout();
	githubBtn_ = new QPushButton(trObs("Update.ViewOnGitHub"), this);
	githubBtn_->setAutoDefault(false);
	connect(githubBtn_, &QPushButton::clicked, this, &UpdateDialog::onOpenGitHubClicked);
	btnRow->addWidget(githubBtn_);

	btnRow->addStretch();

	dismissBtn_ = new QPushButton(fromStartupPopup_ ? trObs("Update.DismissVersion") : trObs("Update.Close"), this);
	dismissBtn_->setAutoDefault(false);
	connect(dismissBtn_, &QPushButton::clicked, this, &UpdateDialog::onDismissClicked);
	btnRow->addWidget(dismissBtn_);

#ifdef _WIN32
	const bool canRunInstaller = !release_.installerUrl.empty();
#else
	const bool canRunInstaller = false;
#endif
	downloadBtn_ = new QPushButton(canRunInstaller ? trObs("Update.DownloadInstall") : trObs("Update.DownloadRelease"),
				       this);
	downloadBtn_->setAutoDefault(false);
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
	releaseLockedHandle();
}

void UpdateDialog::releaseLockedHandle()
{
#ifdef _WIN32
	if (lockedInstallerHandle_) {
		CloseHandle(static_cast<HANDLE>(lockedInstallerHandle_));
		lockedInstallerHandle_ = nullptr;
	}
#else
	lockedInstallerHandle_ = nullptr;
#endif
}

void UpdateDialog::reject()
{
	// Closing via X / Esc should NOT permanently dismiss the update (only the explicit button does),
	// and never freeze the UI thread waiting on the download worker.
	if (downloading_) {
		closeAfterCancel_ = true;
		cancelFlag_.store(true);
		statusLabel_->setText(trObs("Update.Cancelling"));
		statusLabel_->setVisible(true);
		dismissBtn_->setEnabled(false);
		return;
	}
	if (downloadThread_.joinable()) {
		downloadThread_.join();
	}
	QDialog::reject();
}

void UpdateDialog::onDismissClicked()
{
	if (downloading_) {
		closeAfterCancel_ = false;
		cancelFlag_.store(true);
		statusLabel_->setText(trObs("Update.Cancelling"));
		statusLabel_->setVisible(true);
		dismissBtn_->setEnabled(false);
		return;
	}
	if (fromStartupPopup_) {
		PluginConfig::instance().setDismissedUpdateVersion(release_.version);
	}
	QDialog::reject();
}

void UpdateDialog::onOpenGitHubClicked()
{
	openTrustedReleasePage(release_.htmlUrl);
}

void UpdateDialog::onDownloadAndInstallClicked()
{
#ifndef _WIN32
	openTrustedReleasePage(release_.htmlUrl);
	accept();
	return;
#else
	if (release_.installerUrl.empty() || !UpdateChecker::isTrustedInstallerUrl(release_.installerUrl)) {
		openTrustedReleasePage(release_.htmlUrl);
		accept();
		return;
	}

	if (downloading_) {
		return;
	}
	if (downloadThread_.joinable()) {
		downloadThread_.join();
	}
	downloading_ = true;
	closeAfterCancel_ = false;
	cancelFlag_.store(false);
	downloadBtn_->setEnabled(false);
	dismissBtn_->setText(trObs("Update.Cancel"));
	dismissBtn_->setEnabled(true);
	progressBar_->setRange(0, 0); // indeterminate until content length is known
	progressBar_->setVisible(true);
	statusLabel_->setText(
		trObs("Update.Downloading").arg(QString::fromStdString(release_.version).toHtmlEscaped()));
	statusLabel_->setVisible(true);

	std::string url = release_.installerUrl;
	std::string ua = "moonlight-obs/" + currentVersion_ + " (Paragon Tweaks)";
	QPointer<UpdateDialog> guard(this);

	downloadThread_ = std::thread([guard, url, ua]() {
		std::string destStr;
		void *lockHandle = nullptr;
		std::string err;
		bool ok = UpdateChecker::downloadInstallerLocked(
			url, ua,
			[guard](uint64_t done, uint64_t total) {
				if (!guard)
					return;
				QMetaObject::invokeMethod(
					guard.data(),
					[guard, done, total]() {
						if (!guard || !guard->progressBar_) {
							return;
						}
						if (total > 0) {
							int pct = static_cast<int>((done * 100) / total);
							if (guard->progressBar_->maximum() == 0) {
								guard->progressBar_->setRange(0, 100);
							}
							guard->progressBar_->setValue(pct);
						} else if (guard->progressBar_->maximum() != 0) {
							guard->progressBar_->setRange(0, 0);
						}
					},
					Qt::QueuedConnection);
			},
			guard ? &guard->cancelFlag_ : nullptr, destStr, &lockHandle, err);

		// Cancel check before & after WinVerifyTrust so cancelling during verification never launches setup
		if (ok && (!guard || guard->cancelFlag_.load())) {
			UpdateChecker::cleanupTempInstaller(destStr, lockHandle);
			ok = false;
			err = "Download cancelled";
		}

		// Authenticode gate using the exact locked handle (WINTRUST_FILE_INFO.hFile)
		if (ok) {
			std::string sigErr;
			if (!UpdateChecker::verifyInstallerSignatureHandle(destStr, lockHandle, sigErr)) {
				UpdateChecker::cleanupTempInstaller(destStr, lockHandle);
				ok = false;
				err = sigErr + ". The downloaded file was deleted. Please download the installer manually from " +
				      std::string(UpdateChecker::kReleasesPageUrl);
			}
		}

		if (ok && (!guard || guard->cancelFlag_.load())) {
			UpdateChecker::cleanupTempInstaller(destStr, lockHandle);
			ok = false;
			err = "Download cancelled";
		}

		if (!guard) {
			UpdateChecker::cleanupTempInstaller(destStr, lockHandle);
			return;
		}
		// RAII ownership guard ensures lockHandle & temp file are cleaned up even if Qt discards the queued
		// lambda when UpdateDialog is destroyed before the event loop executes it.
		struct LockedResultGuard {
			std::string path;
			void *handle = nullptr;
			~LockedResultGuard() { UpdateChecker::cleanupTempInstaller(path, handle); }
		};
		auto resultGuard = std::make_shared<LockedResultGuard>(LockedResultGuard{destStr, lockHandle});
		QMetaObject::invokeMethod(
			guard.data(),
			[guard, ok, err, resultGuard]() mutable {
				if (guard) {
					std::string path = resultGuard->path;
					void *h = resultGuard->handle;
					resultGuard->path.clear();
					resultGuard->handle = nullptr;
					guard->finishDownload(ok, path, err, h);
				}
			},
			Qt::QueuedConnection);
	});
#endif
}

void UpdateDialog::finishDownload(bool ok, const std::string &savedPath, const std::string &error, void *lockedHandle)
{
	downloading_ = false;
	if (downloadThread_.joinable()) {
		downloadThread_.join();
	}
	releaseLockedHandle();
	lockedInstallerHandle_ = lockedHandle;

	if (!UpdateChecker::shouldLaunchVerifiedInstaller(ok, cancelFlag_.load())) {
		UpdateChecker::cleanupTempInstaller(savedPath, lockedInstallerHandle_);
		ok = false;
	}

	if (!ok) {
		releaseLockedHandle();
		downloadBtn_->setEnabled(true);
		dismissBtn_->setEnabled(true);
		dismissBtn_->setText(fromStartupPopup_ ? trObs("Update.DismissVersion") : trObs("Update.Close"));
		progressBar_->setVisible(false);
		if (cancelFlag_.load()) {
			if (closeAfterCancel_) {
				QDialog::reject();
				return;
			}
			statusLabel_->setText(trObs("Update.DownloadCancelled"));
			statusLabel_->setVisible(true);
			return;
		}
		statusLabel_->setText(QString("<span style='color:#e06c6c;'>%1</span>")
					      .arg(QString::fromStdString(error).toHtmlEscaped()));
		statusLabel_->setVisible(true);
		return;
	}

	progressBar_->setRange(0, 100);
	progressBar_->setValue(100);
	statusLabel_->setText(trObs("Update.LaunchingSetup"));
	statusLabel_->setVisible(true);

#ifdef _WIN32
	std::string canonicalPath = UpdateChecker::resolveLockedLaunchPath(lockedInstallerHandle_);
	std::wstring wPath = QString::fromStdString(canonicalPath.empty() ? savedPath : canonicalPath).toStdWString();
	HINSTANCE hExec = ShellExecuteW(nullptr, L"open", wPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
	if (reinterpret_cast<intptr_t>(hExec) <= 32) {
		UpdateChecker::cleanupTempInstaller(savedPath, lockedInstallerHandle_);
		downloadBtn_->setEnabled(true);
		dismissBtn_->setEnabled(true);
		dismissBtn_->setText(fromStartupPopup_ ? trObs("Update.DismissVersion") : trObs("Update.Close"));
		progressBar_->setVisible(false);
		statusLabel_->setText(QString("<span style='color:#e06c6c;'>%1</span>")
					      .arg(trObs("Update.LaunchFailedWin").toHtmlEscaped()));
		return;
	}
	releaseLockedHandle();
#else
	if (!QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdString(savedPath)))) {
		downloadBtn_->setEnabled(true);
		dismissBtn_->setEnabled(true);
		statusLabel_->setText(QString("<span style='color:#e06c6c;'>%1</span>")
					      .arg(trObs("Update.LaunchFailed").toHtmlEscaped()));
		return;
	}
#endif
	accept();
}

} // namespace moonlight_obs
