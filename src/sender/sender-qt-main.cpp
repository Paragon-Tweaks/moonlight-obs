/*
 * moonlight-obs - Moonlight OBS Sender (Linux Qt6 Gaming PC Companion & Native Pairing App)
 * Copyright (C) 2026 Tulantro LLC (Paragon Tweaks)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "sender-i18n.hpp"
#include "sunshine-api.hpp"
#include "update/update-checker.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QColor>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QIcon>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMetaObject>
#include <QPainter>
#include <QPen>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QShowEvent>
#include <QStackedWidget>
#include <QStyle>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTimer>
#include <QUrl>
#include <QVariant>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef MOONLIGHT_SENDER_VERSION
#define MOONLIGHT_SENDER_VERSION "0.3.2"
#endif

using namespace moonlight_sender;

namespace {

QString qTr(StrId id)
{
	return QString::fromUtf8(tr(id));
}

QString qTrBtn(StrId id)
{
	QString s = qTr(id);
	s.replace("&", "&&");
	return s;
}

QString qTrFmt(StrId id, const std::string &a1)
{
	return QString::fromUtf8(trFmt(id, a1).c_str());
}

QString qTrFmt(StrId id, const std::string &a1, const std::string &a2)
{
	return QString::fromUtf8(trFmt(id, a1, a2).c_str());
}

bool askYesNo(QWidget *parent, QMessageBox::Icon icon, const QString &title, const QString &text,
	      bool defaultYes = false)
{
	QMessageBox box(icon, title, text, QMessageBox::NoButton, parent);
	QPushButton *yesBtn = box.addButton(qTrBtn(StrId::BtnYes), QMessageBox::YesRole);
	QPushButton *noBtn = box.addButton(qTrBtn(StrId::BtnNo), QMessageBox::NoRole);
	box.setDefaultButton(defaultYes ? yesBtn : noBtn);
	box.exec();
	return box.clickedButton() == yesBtn;
}

const char *kDarkStyleSheet = R"(
QWidget {
	background-color: #121419;
	color: #eceff4;
	font-family: "Inter", "Noto Sans", "Segoe UI", sans-serif;
	font-size: 13px;
}
QFrame#card {
	background-color: #1a1d24;
	border: 1px solid #2c303c;
	border-radius: 10px;
}
QFrame#cardHighlight {
	background-color: #1a1d24;
	border: 2px solid #687a96;
	border-radius: 10px;
}
QFrame#noteCard {
	background-color: #15171d;
	border: 1px solid #2c303c;
	border-radius: 8px;
}
QFrame#divider {
	background-color: #262a34;
	max-height: 1px;
	min-height: 1px;
}
QLabel {
	background: transparent;
	border: none;
}
QStackedWidget, QStackedWidget > QWidget {
	background: transparent;
}
QLabel#title {
	font-size: 19px;
	font-weight: 600;
	color: #eceff4;
}
QLabel#subtitle, QLabel#muted {
	font-size: 11px;
	color: #969dac;
}
QLabel#section {
	font-size: 14px;
	font-weight: 600;
	color: #eceff4;
}
QLabel#amber {
	color: #eb9e34;
}
QLabel#green {
	color: #4ab274;
}
QLabel#red {
	color: #d65c5c;
}
QPushButton {
	background-color: #272b35;
	color: #eceff4;
	border: 1px solid #3a404e;
	border-radius: 6px;
	padding: 6px 12px;
	min-height: 18px;
}
QPushButton:hover {
	background-color: #313643;
}
QPushButton:disabled {
	background-color: #1d2028;
	border-color: #2a2e38;
	color: #666c7a;
}
QPushButton#primary {
	background-color: #363f50;
	border: 1px solid #54617a;
}
QPushButton#primary:hover {
	background-color: #424d62;
}
QLineEdit {
	background-color: #0f1116;
	color: #eceff4;
	border: 1px solid #343946;
	border-radius: 6px;
	padding: 5px 8px;
}
QLineEdit:focus {
	border-color: #687a96;
}
QLineEdit#pinEdit {
	font-size: 20px;
	font-weight: 700;
	letter-spacing: 4px;
}
QListWidget {
	background-color: #0f1116;
	color: #eceff4;
	border: 1px solid #343946;
	border-radius: 6px;
	padding: 2px;
}
QListWidget::item {
	padding: 5px 8px;
	border-radius: 4px;
}
QListWidget::item:selected {
	background-color: #313643;
	color: #ffffff;
}
QCheckBox {
	background: transparent;
	spacing: 8px;
}
QCheckBox::indicator {
	width: 16px;
	height: 16px;
	border-radius: 4px;
	border: 1px solid #343946;
	background-color: #0f1116;
}
QCheckBox::indicator:checked {
	background-color: #4a566c;
	border-color: #687894;
}
QComboBox {
	background-color: #0f1116;
	color: #eceff4;
	border: 1px solid #343946;
	border-radius: 6px;
	padding: 6px 10px;
}
QComboBox QAbstractItemView {
	background-color: #1a1d24;
	color: #eceff4;
	border: 1px solid #343946;
	selection-background-color: #2c3240;
}
)";

class DarkCheckBox : public QCheckBox {
public:
	using QCheckBox::QCheckBox;

protected:
	void paintEvent(QPaintEvent *ev) override
	{
		QCheckBox::paintEvent(ev);
		if (!isChecked())
			return;
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		int boxSize = 18;
		int y = (height() - boxSize) / 2;
		QPen pen(QColor("#eceff4"), 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
		p.setPen(pen);
		p.drawLine(QPointF(4.5, y + 9.5), QPointF(7.8, y + 12.8));
		p.drawLine(QPointF(7.8, y + 12.8), QPointF(13.5, y + 5.8));
	}
};

class SafeSenderNotesBrowser : public QTextBrowser {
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

class SenderUpdateDialog : public QDialog {
public:
	SenderUpdateDialog(const moonlight_obs::ReleaseInfo &release, bool fromStartup, QWidget *parent = nullptr)
		: QDialog(parent), release_(release), fromStartup_(fromStartup)
	{
		setWindowTitle(qTr(StrId::MsgUpdateAvailTitle));
		setModal(true);
		setMinimumSize(520, 380);

		auto *root = new QVBoxLayout(this);
		root->setContentsMargins(20, 16, 20, 16);
		root->setSpacing(10);

		auto *hdr = new QLabel(qTrFmt(StrId::UpdHeading, release_.version), this);
		hdr->setTextFormat(Qt::PlainText);
		hdr->setObjectName("title");
		root->addWidget(hdr);

		auto *sub = new QLabel(qTrFmt(StrId::UpdSubheading, MOONLIGHT_SENDER_VERSION, release_.version), this);
		sub->setTextFormat(Qt::PlainText);
		sub->setObjectName("muted");
		root->addWidget(sub);

		auto *notes = new SafeSenderNotesBrowser(this);
		notes->setOpenExternalLinks(false);
		notes->setOpenLinks(false);
		notes->setReadOnly(true);
		notes->setStyleSheet(
			"QTextBrowser { background-color: #0f1116; color: #eceff4; border: 1px solid #343946; "
			"border-radius: 6px; padding: 8px; }");
		connect(notes, &QTextBrowser::anchorClicked, this, [](const QUrl &link) {
			if (link.scheme() == QLatin1String("https") &&
			    link.host().compare("github.com", Qt::CaseInsensitive) == 0 && link.userInfo().isEmpty() &&
			    (link.port() == -1 || link.port() == 443)) {
				QDesktopServices::openUrl(link);
			}
		});
		QString body = QString::fromStdString(release_.releaseNotes);
		if (body.trimmed().isEmpty()) {
			body = qTr(StrId::UpdNoNotes);
		}
		body.remove(QRegularExpression(QStringLiteral(R"(!\[[^\]]*\]\([^)]*\))")));
		notes->document()->setMarkdown(
			body, QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub |
							      QTextDocument::MarkdownNoHTML));
		root->addWidget(notes, 1);

		if (fromStartup_) {
			auto *hint = new QLabel(qTr(StrId::UpdDismissHint), this);
			hint->setObjectName("muted");
			hint->setWordWrap(true);
			root->addWidget(hint);
		}

		auto openRelease = [this]() {
			const std::string target = moonlight_obs::UpdateChecker::isTrustedReleasePageUrl(
							   release_.htmlUrl)
							   ? release_.htmlUrl
							   : std::string(moonlight_obs::UpdateChecker::kReleasesPageUrl);
			QDesktopServices::openUrl(QUrl(QString::fromStdString(target)));
		};

		auto *btns = new QHBoxLayout();
		btns->addStretch();

		auto *dismissBtn = new QPushButton(qTrBtn(fromStartup_ ? StrId::UpdBtnSkip : StrId::UpdBtnClose), this);
		connect(dismissBtn, &QPushButton::clicked, this, [this]() {
			if (fromStartup_) {
				skippedVersion_ = true;
			}
			reject();
		});
		btns->addWidget(dismissBtn);

		auto *dlBtn = new QPushButton(qTrBtn(StrId::UpdBtnDownloadRelease), this);
		dlBtn->setObjectName("primary");
		dlBtn->setDefault(false);
		connect(dlBtn, &QPushButton::clicked, this, [this, openRelease]() {
			openRelease();
			accept();
		});
		btns->addWidget(dlBtn);
		root->addLayout(btns);
		notes->setFocus();
	}

	bool skippedVersion() const { return skippedVersion_; }

private:
	moonlight_obs::ReleaseInfo release_;
	bool fromStartup_ = false;
	bool skippedVersion_ = false;
};

class WebUiLoginDialog : public QDialog {
public:
	WebUiLoginDialog(std::shared_ptr<struct SharedState> shared, QWidget *parent = nullptr);

private:
	void syncDisplay();
	void onCopyUser();
	void onCopyPass();
	void onToggleShow();
	void onUpdateLogin();
	void setStatus(const QString &msg, bool isError, bool isSuccess);

	std::shared_ptr<struct SharedState> shared_;
	SunshineCredentials creds_;
	bool showPassword_ = false;
	bool busy_ = false;

	QLabel *userValLbl_ = nullptr;
	QLabel *passValLbl_ = nullptr;
	QPushButton *btnCopyUser_ = nullptr;
	QPushButton *btnTogglePass_ = nullptr;
	QPushButton *btnCopyPass_ = nullptr;
	QLineEdit *editNewUser_ = nullptr;
	QLineEdit *editNewPass_ = nullptr;
	QLineEdit *editConfirmPass_ = nullptr;
	QPushButton *btnUpdate_ = nullptr;
	QLabel *statusLbl_ = nullptr;
};

class AdvancedEncoderDialog : public QDialog {
public:
	AdvancedEncoderDialog(const GpuInfo &gpu, const std::string &currentPreset,
			      const std::vector<DisplayOutputInfo> &displays, const std::string &currentOutputName,
			      const std::vector<NetworkInterfaceInfo> &nics, const std::string &currentPreferredIp,
			      bool checkUpdatesOnStartup, QWidget *parent = nullptr)
		: QDialog(parent), options_(SunshineApi::availablePresetsForGpu(gpu))
	{
		setWindowTitle(qTr(StrId::AdvTitle));
		setModal(true);
		setMinimumWidth(540);

		auto *root = new QVBoxLayout(this);
		root->setContentsMargins(20, 16, 20, 16);
		root->setSpacing(10);

		auto *hdr = new QLabel(qTr(StrId::AdvHeader), this);
		hdr->setObjectName("title");
		root->addWidget(hdr);

		auto *gpuLbl = new QLabel(qTrFmt(StrId::AdvDetectedGpu, gpu.name), this);
		gpuLbl->setObjectName("muted");
		root->addWidget(gpuLbl);

		auto *presetLbl = new QLabel(qTr(StrId::AdvPresetLabel), this);
		presetLbl->setObjectName("section");
		root->addWidget(presetLbl);

		combo_ = new QComboBox(this);
		const bool isNvidia = (gpu.vendor == GpuVendor::Nvidia);
		const bool isKnownHw = (gpu.vendor != GpuVendor::Unknown);
		int selectedIdx = 0;
		for (size_t i = 0; i < options_.size(); ++i) {
			localizePresetOption(options_[i].id, isNvidia, isKnownHw, options_[i].label,
					     options_[i].detail);
			combo_->addItem(QString::fromUtf8(options_[i].label.c_str()));
			if (options_[i].id == currentPreset) {
				selectedIdx = static_cast<int>(i);
			}
		}
		combo_->setCurrentIndex(selectedIdx);
		root->addWidget(combo_);

		detailLbl_ = new QLabel(this);
		detailLbl_->setObjectName("muted");
		detailLbl_->setWordWrap(true);
		root->addWidget(detailLbl_);

		auto updateDetail = [this](int idx) {
			if (idx >= 0 && static_cast<size_t>(idx) < options_.size()) {
				detailLbl_->setText(QString::fromUtf8(options_[static_cast<size_t>(idx)].detail.c_str()));
			}
		};
		updateDetail(selectedIdx);
		connect(combo_, qOverload<int>(&QComboBox::currentIndexChanged), this, updateDetail);

		auto *monLbl = new QLabel(qTr(StrId::AdvMonitorLabel), this);
		monLbl->setObjectName("section");
		root->addWidget(monLbl);

		monitorCombo_ = new QComboBox(this);
		monitorCombo_->addItem(qTr(StrId::AdvMonitorAuto), QString());
		int selectedMonIdx = 0;
		const std::string primaryTag = moonlight_sender::tr(StrId::AdvMonitorPrimary);
		for (const auto &disp : displays) {
			std::string displayLabel = SunshineApi::formatDisplayOutputLabel(disp, primaryTag);
			monitorCombo_->addItem(QString::fromUtf8(displayLabel.c_str()),
					       QString::fromUtf8(disp.outputId.c_str()));
			if (!currentOutputName.empty() &&
			    (disp.outputId == currentOutputName || disp.deviceName == currentOutputName)) {
				selectedMonIdx = monitorCombo_->count() - 1;
			}
		}
		if (!currentOutputName.empty() && selectedMonIdx == 0) {
			QString saved = QString::fromUtf8(currentOutputName.c_str());
			monitorCombo_->addItem(saved, saved);
			selectedMonIdx = monitorCombo_->count() - 1;
		}
		monitorCombo_->setCurrentIndex(selectedMonIdx);
		root->addWidget(monitorCombo_);

		auto *monHint = new QLabel(qTr(StrId::AdvMonitorHint), this);
		monHint->setObjectName("muted");
		monHint->setWordWrap(true);
		root->addWidget(monHint);

		auto *nicLbl = new QLabel(qTr(StrId::AdvNicLabel), this);
		nicLbl->setObjectName("section");
		root->addWidget(nicLbl);

		nicCombo_ = new QComboBox(this);
		nicCombo_->addItem(qTr(StrId::AdvNicAuto), QString());
		int selectedNicIdx = 0;
		for (const auto &nic : nics) {
			std::string display = nic.name.empty() ? nic.ip : (nic.ip + " - " + nic.name);
			nicCombo_->addItem(QString::fromUtf8(display.c_str()), QString::fromUtf8(nic.ip.c_str()));
			if (!currentPreferredIp.empty() && nic.ip == currentPreferredIp) {
				selectedNicIdx = nicCombo_->count() - 1;
			}
		}
		if (!currentPreferredIp.empty() && selectedNicIdx == 0) {
			QString saved = QString::fromUtf8(currentPreferredIp.c_str());
			nicCombo_->addItem(saved, saved);
			selectedNicIdx = nicCombo_->count() - 1;
		}
		nicCombo_->setCurrentIndex(selectedNicIdx);
		root->addWidget(nicCombo_);

		auto *nicHint = new QLabel(qTr(StrId::AdvNicHint), this);
		nicHint->setObjectName("muted");
		nicHint->setWordWrap(true);
		root->addWidget(nicHint);

		auto *noteCard = new QFrame(this);
		noteCard->setObjectName("noteCard");
		auto *noteLay = new QVBoxLayout(noteCard);
		noteLay->setContentsMargins(14, 10, 14, 10);
		noteLay->setSpacing(6);

		auto *noteHdr = new QLabel(qTr(StrId::AdvNoteHeader), noteCard);
		noteHdr->setObjectName("green");
		noteHdr->setStyleSheet("font-weight: 600; color: #4ab274;");
		noteLay->addWidget(noteHdr);

		auto *noteBody = new QLabel(
			qTr(gpu.vendor == GpuVendor::Nvidia ? StrId::AdvNoteBodyNvidia : StrId::AdvNoteBodyOther),
			noteCard);
		noteBody->setObjectName("muted");
		noteBody->setWordWrap(true);
		noteLay->addWidget(noteBody);
		root->addWidget(noteCard);

		chkStartupUpdates_ = new DarkCheckBox(qTrBtn(StrId::AdvChkStartupUpdates), this);
		chkStartupUpdates_->setChecked(checkUpdatesOnStartup);
		root->addWidget(chkStartupUpdates_);

		auto *btns = new QHBoxLayout();
		btns->addStretch();
		auto *cancelBtn = new QPushButton(qTrBtn(StrId::BtnCancel), this);
		auto *applyBtn = new QPushButton(qTrBtn(StrId::AdvBtnApply), this);
		applyBtn->setObjectName("primary");
		applyBtn->setDefault(true);
		connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
		connect(applyBtn, &QPushButton::clicked, this, &QDialog::accept);
		btns->addWidget(cancelBtn);
		btns->addWidget(applyBtn);
		root->addLayout(btns);
	}

	std::string selectedPresetId() const
	{
		int idx = combo_ ? combo_->currentIndex() : 0;
		if (idx >= 0 && static_cast<size_t>(idx) < options_.size()) {
			return options_[static_cast<size_t>(idx)].id;
		}
		return "auto";
	}

	std::string selectedOutputName() const
	{
		return monitorCombo_ ? monitorCombo_->currentData().toString().toStdString() : std::string();
	}

	std::string selectedPreferredLanIp() const
	{
		return nicCombo_ ? nicCombo_->currentData().toString().toStdString() : std::string();
	}

	bool checkUpdatesOnStartup() const { return chkStartupUpdates_ ? chkStartupUpdates_->isChecked() : true; }

private:
	std::vector<EncoderPresetOption> options_;
	QComboBox *combo_ = nullptr;
	QLabel *detailLbl_ = nullptr;
	QComboBox *monitorCombo_ = nullptr;
	QComboBox *nicCombo_ = nullptr;
	DarkCheckBox *chkStartupUpdates_ = nullptr;
};

struct SharedState {
	std::mutex mutex;
	SunshineCredentials creds;
	std::string preferredLanIp;
	std::atomic<bool> alive{true};
	std::atomic<bool> windowVisible{true};
};

WebUiLoginDialog::WebUiLoginDialog(std::shared_ptr<SharedState> shared, QWidget *parent)
	: QDialog(parent), shared_(std::move(shared))
{
	setWindowTitle(qTr(StrId::LoginDlgTitle));
	setModal(true);
	setMinimumWidth(520);

	{
		std::lock_guard<std::mutex> lk(shared_->mutex);
		creds_ = shared_->creds;
	}

	auto *root = new QVBoxLayout(this);
	root->setContentsMargins(20, 16, 20, 16);
	root->setSpacing(10);

	auto *hdr = new QLabel(qTr(StrId::LoginDlgTitle), this);
	hdr->setObjectName("title");
	root->addWidget(hdr);

	auto *sub = new QLabel(qTr(StrId::LoginDlgSubtitle), this);
	sub->setObjectName("muted");
	sub->setWordWrap(true);
	root->addWidget(sub);

	// Card 1: Current Saved Credentials
	auto *curCard = new QFrame(this);
	curCard->setObjectName("card");
	auto *curLay = new QVBoxLayout(curCard);
	curLay->setContentsMargins(14, 12, 14, 12);
	curLay->setSpacing(8);

	auto *curHdr = new QLabel(qTr(StrId::LoginDlgCurrentSection), curCard);
	curHdr->setObjectName("section");
	curLay->addWidget(curHdr);

	if (creds_.valid()) {
		auto *uRow = new QHBoxLayout();
		uRow->setSpacing(8);
		auto *uLbl = new QLabel(qTr(StrId::LblUsername) + ":", curCard);
		uLbl->setObjectName("muted");
		uLbl->setMinimumWidth(84);
		userValLbl_ = new QLabel(curCard);
		userValLbl_->setStyleSheet(
			"background: #0f1116; border: 1px solid #343946; border-radius: 6px; padding: 6px 10px;");
		userValLbl_->setTextInteractionFlags(Qt::TextSelectableByMouse);
		btnCopyUser_ = new QPushButton(qTrBtn(StrId::LoginDlgBtnCopy), curCard);
		connect(btnCopyUser_, &QPushButton::clicked, this, [this]() { onCopyUser(); });
		uRow->addWidget(uLbl);
		uRow->addWidget(userValLbl_, 1);
		uRow->addWidget(btnCopyUser_);
		curLay->addLayout(uRow);

		auto *pRow = new QHBoxLayout();
		pRow->setSpacing(8);
		auto *pLbl = new QLabel(qTr(StrId::LblPassword) + ":", curCard);
		pLbl->setObjectName("muted");
		pLbl->setMinimumWidth(84);
		passValLbl_ = new QLabel(curCard);
		passValLbl_->setStyleSheet(
			"background: #0f1116; border: 1px solid #343946; border-radius: 6px; padding: 6px 10px;");
		passValLbl_->setTextInteractionFlags(Qt::TextSelectableByMouse);
		btnTogglePass_ = new QPushButton(qTrBtn(StrId::LoginDlgBtnShow), curCard);
		btnCopyPass_ = new QPushButton(qTrBtn(StrId::LoginDlgBtnCopy), curCard);
		connect(btnTogglePass_, &QPushButton::clicked, this, [this]() { onToggleShow(); });
		connect(btnCopyPass_, &QPushButton::clicked, this, [this]() { onCopyPass(); });
		pRow->addWidget(pLbl);
		pRow->addWidget(passValLbl_, 1);
		pRow->addWidget(btnTogglePass_);
		pRow->addWidget(btnCopyPass_);
		curLay->addLayout(pRow);
	} else {
		auto *emptyLbl = new QLabel(qTr(StrId::LoginDlgNotSignedIn), curCard);
		emptyLbl->setObjectName("muted");
		emptyLbl->setWordWrap(true);
		curLay->addWidget(emptyLbl);
	}
	root->addWidget(curCard);

	// Card 2: Change Sunshine Login (Optional)
	auto *chgCard = new QFrame(this);
	chgCard->setObjectName("card");
	auto *chgLay = new QVBoxLayout(chgCard);
	chgLay->setContentsMargins(14, 12, 14, 12);
	chgLay->setSpacing(8);

	auto *chgHdr = new QLabel(qTr(StrId::LoginDlgChangeSection), chgCard);
	chgHdr->setObjectName("section");
	chgLay->addWidget(chgHdr);

	editNewUser_ = new QLineEdit(chgCard);
	editNewUser_->setPlaceholderText(qTr(StrId::LoginDlgNewUser));
	editNewUser_->setText(QString::fromUtf8(creds_.username.c_str()));
	chgLay->addWidget(editNewUser_);

	auto *pwRow = new QHBoxLayout();
	pwRow->setSpacing(8);
	editNewPass_ = new QLineEdit(chgCard);
	editNewPass_->setEchoMode(QLineEdit::Password);
	editNewPass_->setPlaceholderText(qTr(StrId::LoginDlgNewPass));
	editConfirmPass_ = new QLineEdit(chgCard);
	editConfirmPass_->setEchoMode(QLineEdit::Password);
	editConfirmPass_->setPlaceholderText(qTr(StrId::LoginDlgConfirmPass));
	pwRow->addWidget(editNewPass_, 1);
	pwRow->addWidget(editConfirmPass_, 1);
	chgLay->addLayout(pwRow);

	auto *updRow = new QHBoxLayout();
	updRow->addStretch();
	btnUpdate_ = new QPushButton(qTrBtn(StrId::LoginDlgBtnUpdate), chgCard);
	btnUpdate_->setObjectName("primary");
	connect(btnUpdate_, &QPushButton::clicked, this, [this]() { onUpdateLogin(); });
	updRow->addWidget(btnUpdate_);
	chgLay->addLayout(updRow);

	const bool canChange = creds_.valid();
	editNewUser_->setEnabled(canChange);
	editNewPass_->setEnabled(canChange);
	editConfirmPass_->setEnabled(canChange);
	btnUpdate_->setEnabled(canChange);
	root->addWidget(chgCard);

	statusLbl_ = new QLabel(" ", this);
	statusLbl_->setObjectName("muted");
	statusLbl_->setWordWrap(true);
	root->addWidget(statusLbl_);

	auto *footer = new QHBoxLayout();
	auto *btnWebUi = new QPushButton(qTrBtn(StrId::BtnOpenWebUi), this);
	auto *btnClose = new QPushButton(qTrBtn(StrId::UpdBtnClose), this);
	connect(btnWebUi, &QPushButton::clicked, this,
		[]() { QDesktopServices::openUrl(QUrl("https://localhost:47990")); });
	connect(btnClose, &QPushButton::clicked, this, &QDialog::accept);
	footer->addWidget(btnWebUi);
	footer->addStretch();
	footer->addWidget(btnClose);
	root->addLayout(footer);

	syncDisplay();
}

void WebUiLoginDialog::syncDisplay()
{
	if (userValLbl_) {
		userValLbl_->setText(QString::fromUtf8(creds_.username.c_str()));
	}
	if (passValLbl_) {
		if (showPassword_) {
			passValLbl_->setText(QString::fromUtf8(creds_.password.c_str()));
		} else {
			passValLbl_->setText(QString(std::max<int>(8, static_cast<int>(creds_.password.size())), QChar(0x2022)));
		}
	}
	if (btnTogglePass_) {
		btnTogglePass_->setText(qTrBtn(showPassword_ ? StrId::LoginDlgBtnHide : StrId::LoginDlgBtnShow));
	}
}

void WebUiLoginDialog::setStatus(const QString &msg, bool isError, bool isSuccess)
{
	statusLbl_->setStyleSheet(isError ? "color: #d65c5c;" : (isSuccess ? "color: #4ab274;" : "color: #969dac;"));
	statusLbl_->setText(msg.isEmpty() ? " " : msg);
}

void WebUiLoginDialog::onCopyUser()
{
	if (creds_.username.empty())
		return;
	QApplication::clipboard()->setText(QString::fromUtf8(creds_.username.c_str()));
	setStatus(qTr(StrId::LoginDlgCopiedUser), false, true);
}

void WebUiLoginDialog::onCopyPass()
{
	if (creds_.password.empty())
		return;
	QApplication::clipboard()->setText(QString::fromUtf8(creds_.password.c_str()));
	setStatus(qTr(StrId::LoginDlgCopiedPass), false, true);
}

void WebUiLoginDialog::onToggleShow()
{
	showPassword_ = !showPassword_;
	syncDisplay();
}

void WebUiLoginDialog::onUpdateLogin()
{
	if (busy_ || !creds_.valid())
		return;
	std::string newUser = editNewUser_->text().trimmed().toStdString();
	std::string newPass = editNewPass_->text().toStdString();
	std::string confPass = editConfirmPass_->text().toStdString();
	if (newUser.empty() || newPass.empty()) {
		setStatus(qTr(StrId::LoginDlgErrFillAll), true, false);
		return;
	}
	if (newPass != confPass) {
		setStatus(qTr(StrId::LoginDlgErrMismatch), true, false);
		return;
	}

	busy_ = true;
	btnUpdate_->setEnabled(false);
	setStatus(qTr(StrId::LoginDlgUpdating), false, false);

	SunshineCredentials curCopy = creds_;
	SunshineCredentials nextCreds{newUser, newPass};
	auto shared = shared_;
	QPointer<WebUiLoginDialog> guard(this);
	std::thread([guard, shared, curCopy, nextCreds]() {
		std::string err;
		bool ok = SunshineApi::changeCredentials(curCopy, nextCreds, err);
		if (ok) {
			std::lock_guard<std::mutex> lk(shared->mutex);
			shared->creds = nextCreds;
		}
		if (!guard)
			return;
		QMetaObject::invokeMethod(
			guard.data(),
			[guard, ok, nextCreds, err]() {
				if (!guard)
					return;
				guard->busy_ = false;
				guard->btnUpdate_->setEnabled(true);
				if (ok) {
					guard->creds_ = nextCreds;
					guard->showPassword_ = false;
					guard->editNewPass_->clear();
					guard->editConfirmPass_->clear();
					guard->syncDisplay();
					guard->setStatus(qTr(StrId::LoginDlgUpdated), false, true);
				} else {
					guard->setStatus(QString::fromUtf8(err.c_str()), true, false);
				}
			},
			Qt::QueuedConnection);
	}).detach();
}

class SenderWindow : public QWidget {
public:
	SenderWindow()
	{
		setWindowTitle(qTr(StrId::WindowTitle));
		setMinimumWidth(680);

		pcName_ = SunshineApi::getComputerNameUtf8();
		gpu_ = SunshineApi::detectHardware();
		settings_ = SunshineApi::loadSettings();
		shared_->preferredLanIp = settings_.preferredLanIp;
		lanIp_ = SunshineApi::resolveSelectedLanIp(settings_.preferredLanIp, &gpu_.primaryIsWifi,
							   &lanAdapterName_);
		SunshineApi::loadCredentials(shared_->creds);

		buildUi();
		applyVisualState();
		startPollThread();
		if (settings_.checkUpdatesOnStartup) {
			QTimer::singleShot(1500, this, [this]() {
				if (settings_.checkUpdatesOnStartup) {
					startUpdateCheck(true);
				}
			});
		}
	}

	~SenderWindow() override
	{
		shared_->alive.store(false);
		stopPolling_.store(true);
		pollCv_.notify_all();
		if (pollThread_.joinable()) {
			pollThread_.join();
		}
		joinAllWorkers();
	}

protected:
	void showEvent(QShowEvent *ev) override
	{
		QWidget::showEvent(ev);
		shared_->windowVisible.store(!isMinimized());
	}

	void hideEvent(QHideEvent *ev) override
	{
		QWidget::hideEvent(ev);
		shared_->windowVisible.store(false);
	}

	void changeEvent(QEvent *ev) override
	{
		QWidget::changeEvent(ev);
		if (ev && ev->type() == QEvent::WindowStateChange) {
			shared_->windowVisible.store(isVisible() && !isMinimized());
		}
	}

private:
	struct TrackedWorker {
		std::thread thread;
		std::shared_ptr<std::atomic<bool>> done;
	};

	void reapFinishedWorkers()
	{
		auto it = workers_.begin();
		while (it != workers_.end()) {
			if (it->done->load(std::memory_order_acquire)) {
				if (it->thread.joinable()) {
					it->thread.join();
				}
				it = workers_.erase(it);
			} else {
				++it;
			}
		}
	}

	void joinAllWorkers()
	{
		for (auto &w : workers_) {
			if (w.thread.joinable()) {
				w.thread.join();
			}
		}
		workers_.clear();
	}

	template <typename Fn> void launchWorker(Fn &&fn)
	{
		reapFinishedWorkers();
		auto doneFlag = std::make_shared<std::atomic<bool>>(false);
		TrackedWorker tw;
		tw.done = doneFlag;
		tw.thread = std::thread([fn = std::forward<Fn>(fn), doneFlag]() mutable {
			fn();
			doneFlag->store(true, std::memory_order_release);
		});
		workers_.push_back(std::move(tw));
	}

	template <typename Fn> void postToGui(Fn &&fn)
	{
		auto shared = shared_;
		if (!shared->alive.load(std::memory_order_acquire)) {
			return;
		}
		QMetaObject::invokeMethod(
			this,
			[shared, fn = std::forward<Fn>(fn)]() mutable {
				if (shared->alive.load(std::memory_order_acquire)) {
					fn();
				}
			},
			Qt::QueuedConnection);
	}
	enum PageIndex {
		PageChecking = 0,
		PageWaiting,
		PagePin,
		PageLogin,
		PageStopped,
		PageNotInstalled,
	};

	void buildUi()
	{
		auto *root = new QVBoxLayout(this);
		root->setContentsMargins(18, 14, 18, 14);
		root->setSpacing(12);

		// Header
		auto *title = new QLabel(qTr(StrId::HeaderTitle), this);
		title->setObjectName("title");
		root->addWidget(title);

		auto *sub = new QLabel(qTrFmt(StrId::HeaderSubtitle, MOONLIGHT_SENDER_VERSION), this);
		sub->setObjectName("subtitle");
		root->addWidget(sub);

		// Card 1: Status, LAN IP, GPU Optimization
		auto *card1 = new QFrame(this);
		card1->setObjectName("card");
		auto *c1Lay = new QVBoxLayout(card1);
		c1Lay->setContentsMargins(16, 14, 16, 14);
		c1Lay->setSpacing(8);

		auto *c1Top = new QHBoxLayout();
		auto *c1Info = new QVBoxLayout();
		c1Info->setSpacing(4);

		auto *svcRow = new QHBoxLayout();
		svcRow->setSpacing(8);
		statusDot_ = new QLabel(card1);
		statusDot_->setFixedSize(10, 10);
		statusDot_->setStyleSheet("background-color: #eb9e34; border-radius: 5px;");
		svcLabel_ = new QLabel(qTr(StrId::SvcChecking), card1);
		svcLabel_->setObjectName("section");
		svcLabel_->setWordWrap(true);
		svcRow->addWidget(statusDot_, 0, Qt::AlignVCenter);
		svcRow->addWidget(svcLabel_, 1);
		c1Info->addLayout(svcRow);

		ipLabel_ = new QLabel(card1);
		ipLabel_->setObjectName("muted");
		c1Info->addWidget(ipLabel_);

		gpuLabel_ = new QLabel(card1);
		gpuLabel_->setObjectName("muted");
		c1Info->addWidget(gpuLabel_);

		c1Top->addLayout(c1Info, 1);

		btnCopyIp_ = new QPushButton(qTrBtn(StrId::BtnCopyIp), card1);
		btnRestartSvc_ = new QPushButton(qTrBtn(StrId::BtnRestartSunshine), card1);
		connect(btnCopyIp_, &QPushButton::clicked, this, [this]() { onCopyIp(); });
		connect(btnRestartSvc_, &QPushButton::clicked, this, [this]() { onRestartService(); });
		auto *c1TopBtns = new QHBoxLayout();
		c1TopBtns->setSpacing(8);
		c1TopBtns->addWidget(btnCopyIp_);
		c1TopBtns->addWidget(btnRestartSvc_);
		c1Top->addLayout(c1TopBtns, 0);
		c1Lay->addLayout(c1Top);

		auto *div = new QFrame(card1);
		div->setObjectName("divider");
		c1Lay->addWidget(div);

		auto *c1Bot = new QHBoxLayout();
		c1Bot->setSpacing(8);
		chkAutoOpt_ = new DarkCheckBox(qTr(StrId::ChkAutoOpt), card1);
		chkAutoOpt_->setChecked(settings_.autoOptimize);
		connect(chkAutoOpt_, &QCheckBox::toggled, this, [this](bool checked) {
			settings_.autoOptimize = checked;
			SunshineApi::saveSettings(settings_);
			SunshineApi::setAutoTuneStartupEntry(checked);
			setFeedback(qTr(checked ? StrId::MsgAutoOptOn : StrId::MsgAutoOptOff), false, checked);
		});
		btnOptimize_ = new QPushButton(qTrBtn(StrId::BtnOptimizeNow), card1);
		btnAdvanced_ = new QPushButton(qTrBtn(StrId::BtnAdvanced), card1);
		connect(btnOptimize_, &QPushButton::clicked, this, [this]() {
			runOptimizeAsync(settings_.encoderPreset, trFmt(StrId::MsgOptimizing, gpu_.name));
		});
		connect(btnAdvanced_, &QPushButton::clicked, this, [this]() { onAdvancedClicked(); });
		c1Bot->addWidget(chkAutoOpt_, 1);
		c1Bot->addWidget(btnOptimize_);
		c1Bot->addWidget(btnAdvanced_);
		c1Lay->addLayout(c1Bot);
		root->addWidget(card1);

		// Card 2: Stacked Pairing / Sign-In / Status Guidance
		card2_ = new QFrame(this);
		card2_->setObjectName("card");
		auto *c2Lay = new QVBoxLayout(card2_);
		c2Lay->setContentsMargins(16, 14, 16, 14);
		card2Stack_ = new QStackedWidget(card2_);
		c2Lay->addWidget(card2Stack_);

		// Page 0: Checking
		{
			auto *p = new QWidget(card2Stack_);
			auto *l = new QVBoxLayout(p);
			l->setContentsMargins(0, 0, 0, 0);
			auto *h = new QLabel(qTr(StrId::WaitingTitle), p);
			h->setObjectName("section");
			auto *b = new QLabel(qTr(StrId::CheckingConn), p);
			b->setObjectName("muted");
			l->addWidget(h);
			l->addWidget(b);
			l->addStretch();
			card2Stack_->addWidget(p);
		}
		// Page 1: Waiting
		{
			auto *p = new QWidget(card2Stack_);
			auto *l = new QVBoxLayout(p);
			l->setContentsMargins(0, 0, 0, 0);
			l->setSpacing(6);
			auto *h = new QLabel(qTr(StrId::WaitingTitle), p);
			h->setObjectName("section");
			auto *b = new QLabel(qTr(StrId::WaitingBody), p);
			auto *g = new QLabel(qTr(StrId::WaitingGuide), p);
			g->setObjectName("muted");
			g->setWordWrap(true);
			l->addWidget(h);
			l->addWidget(b);
			l->addWidget(g);
			l->addStretch();
			card2Stack_->addWidget(p);
		}
		// Page 2: Active PIN Prompt
		{
			auto *p = new QWidget(card2Stack_);
			auto *l = new QVBoxLayout(p);
			l->setContentsMargins(0, 0, 0, 0);
			l->setSpacing(8);
			pinHeader_ = new QLabel(p);
			pinHeader_->setObjectName("section");
			auto *desc = new QLabel(qTr(StrId::PairReqDesc), p);
			desc->setObjectName("muted");
			desc->setWordWrap(true);
			l->addWidget(pinHeader_);
			l->addWidget(desc);

			auto *inputsRow = new QHBoxLayout();
			inputsRow->setSpacing(10);
			auto *pinCol = new QVBoxLayout();
			auto *pinLbl = new QLabel(qTr(StrId::LblPin), p);
			pinLbl->setObjectName("muted");
			editPin_ = new QLineEdit(p);
			editPin_->setObjectName("pinEdit");
			editPin_->setMaxLength(4);
			editPin_->setPlaceholderText("0000");
			editPin_->setAlignment(Qt::AlignCenter);
			editPin_->setFixedWidth(130);
			editPin_->setValidator(new QRegularExpressionValidator(QRegularExpression("^[0-9]{0,4}$"), editPin_));
			pinCol->addWidget(pinLbl);
			pinCol->addWidget(editPin_);

			auto *nameCol = new QVBoxLayout();
			auto *nameLbl = new QLabel(qTr(StrId::LblStreamingPcName), p);
			nameLbl->setObjectName("muted");
			editDevName_ = new QLineEdit("OBS Studio", p);
			editDevName_->setPlaceholderText(qTr(StrId::CueStreamingPcName));
			nameCol->addWidget(nameLbl);
			nameCol->addWidget(editDevName_);

			inputsRow->addLayout(pinCol);
			inputsRow->addLayout(nameCol, 1);
			l->addLayout(inputsRow);

			auto *btns = new QHBoxLayout();
			btnPair_ = new QPushButton(qTrBtn(StrId::BtnPairNow), p);
			btnPair_->setObjectName("primary");
			btnCancelPair_ = new QPushButton(qTrBtn(StrId::BtnCancel), p);
			connect(btnPair_, &QPushButton::clicked, this, [this]() { onPairClicked(); });
			connect(btnCancelPair_, &QPushButton::clicked, this, [this]() { onCancelPairingClicked(); });
			connect(editPin_, &QLineEdit::returnPressed, this, [this]() { onPairClicked(); });
			connect(editDevName_, &QLineEdit::returnPressed, this, [this]() { onPairClicked(); });
			btns->addWidget(btnPair_);
			btns->addWidget(btnCancelPair_);
			btns->addStretch();
			l->addLayout(btns);
			card2Stack_->addWidget(p);
		}
		// Page 3: Sign In
		{
			auto *p = new QWidget(card2Stack_);
			auto *l = new QVBoxLayout(p);
			l->setContentsMargins(0, 0, 0, 0);
			l->setSpacing(8);
			auto *h = new QLabel(qTr(StrId::LoginTitle), p);
			h->setObjectName("section");
			auto *d = new QLabel(qTr(StrId::LoginDesc), p);
			d->setObjectName("muted");
			d->setWordWrap(true);
			l->addWidget(h);
			l->addWidget(d);

			auto *row = new QHBoxLayout();
			row->setSpacing(10);
			auto *uCol = new QVBoxLayout();
			auto *uLbl = new QLabel(qTr(StrId::LblUsername), p);
			uLbl->setObjectName("muted");
			editUser_ = new QLineEdit(p);
			editUser_->setPlaceholderText(qTr(StrId::CueUsername));
			uCol->addWidget(uLbl);
			uCol->addWidget(editUser_);

			auto *pCol = new QVBoxLayout();
			auto *pLbl = new QLabel(qTr(StrId::LblPassword), p);
			pLbl->setObjectName("muted");
			editPass_ = new QLineEdit(p);
			editPass_->setEchoMode(QLineEdit::Password);
			editPass_->setPlaceholderText(qTr(StrId::CuePassword));
			pCol->addWidget(pLbl);
			pCol->addWidget(editPass_);

			row->addLayout(uCol, 1);
			row->addLayout(pCol, 1);
			l->addLayout(row);

			auto *btns = new QHBoxLayout();
			btnLogin_ = new QPushButton(qTrBtn(StrId::BtnSignIn), p);
			btnLogin_->setObjectName("primary");
			btnResetLogin_ = new QPushButton(qTrBtn(StrId::BtnResetLogin), p);
			connect(btnLogin_, &QPushButton::clicked, this, [this]() { onLoginClicked(); });
			connect(btnResetLogin_, &QPushButton::clicked, this, [this]() { onResetLoginClicked(); });
			connect(editUser_, &QLineEdit::returnPressed, this, [this]() { onLoginClicked(); });
			connect(editPass_, &QLineEdit::returnPressed, this, [this]() { onLoginClicked(); });
			btns->addWidget(btnLogin_);
			btns->addWidget(btnResetLogin_);
			btns->addStretch();
			l->addLayout(btns);
			card2Stack_->addWidget(p);
		}
		// Page 4: Stopped
		{
			auto *p = new QWidget(card2Stack_);
			auto *l = new QVBoxLayout(p);
			l->setContentsMargins(0, 0, 0, 0);
			l->setSpacing(6);
			auto *h = new QLabel(qTr(StrId::StoppedTitle), p);
			h->setObjectName("section");
			auto *b = new QLabel(qTr(StrId::StoppedBody), p);
			b->setObjectName("amber");
			auto *g = new QLabel(qTr(StrId::StoppedGuide), p);
			g->setObjectName("muted");
			g->setWordWrap(true);
			l->addWidget(h);
			l->addWidget(b);
			l->addWidget(g);
			l->addStretch();
			card2Stack_->addWidget(p);
		}
		// Page 5: Not Installed
		{
			auto *p = new QWidget(card2Stack_);
			auto *l = new QVBoxLayout(p);
			l->setContentsMargins(0, 0, 0, 0);
			l->setSpacing(6);
			auto *h = new QLabel(qTr(StrId::NotInstalledTitle), p);
			h->setObjectName("section");
			auto *b = new QLabel(qTr(StrId::NotInstalledBody), p);
			b->setObjectName("amber");
			auto *g = new QLabel(qTr(StrId::NotInstalledGuideLinux), p);
			g->setObjectName("muted");
			g->setWordWrap(true);
			l->addWidget(h);
			l->addWidget(b);
			l->addWidget(g);
			l->addStretch();
			card2Stack_->addWidget(p);
		}
		root->addWidget(card2_);

		// Card 3: Paired Streaming PCs
		auto *card3 = new QFrame(this);
		card3->setObjectName("card");
		auto *c3Lay = new QVBoxLayout(card3);
		c3Lay->setContentsMargins(16, 12, 16, 14);
		c3Lay->setSpacing(8);

		pairedHdr_ = new QLabel(qTrFmt(StrId::PairedClientsHeader, "0"), card3);
		pairedHdr_->setObjectName("section");
		c3Lay->addWidget(pairedHdr_);

		auto *listRow = new QHBoxLayout();
		listRow->setSpacing(10);
		listClients_ = new QListWidget(card3);
		listClients_->setMinimumHeight(92);
		listClients_->setMaximumHeight(110);
		connect(listClients_, &QListWidget::currentRowChanged, this, [this](int) { updateButtons(); });
		listRow->addWidget(listClients_, 1);

		auto *listBtns = new QVBoxLayout();
		listBtns->setSpacing(8);
		btnUnpair_ = new QPushButton(qTrBtn(StrId::BtnUnpair), card3);
		btnRefresh_ = new QPushButton(qTrBtn(StrId::BtnRefresh), card3);
		connect(btnUnpair_, &QPushButton::clicked, this, [this]() { onUnpairClicked(); });
		connect(btnRefresh_, &QPushButton::clicked, this, [this]() {
			setFeedback(qTr(StrId::MsgRefreshing), false, false);
			triggerImmediatePoll();
		});
		listBtns->addWidget(btnUnpair_);
		listBtns->addWidget(btnRefresh_);
		listBtns->addStretch();
		listRow->addLayout(listBtns);
		c3Lay->addLayout(listRow);
		root->addWidget(card3);

		// Footer
		auto *footer = new QHBoxLayout();
		footer->setSpacing(8);
		feedbackLbl_ = new QLabel(" ", this);
		feedbackLbl_->setObjectName("muted");
		feedbackLbl_->setWordWrap(true);
		btnWebUiLogin_ = new QPushButton(qTrBtn(StrId::BtnWebUiLogin), this);
		btnWebUi_ = new QPushButton(qTrBtn(StrId::BtnOpenWebUi), this);
		btnUpdates_ = new QPushButton(qTrBtn(StrId::BtnCheckUpdates), this);
		connect(btnWebUiLogin_, &QPushButton::clicked, this, [this]() { onWebUiLoginClicked(); });
		connect(btnWebUi_, &QPushButton::clicked, this,
			[]() { QDesktopServices::openUrl(QUrl("https://localhost:47990")); });
		connect(btnUpdates_, &QPushButton::clicked, this, [this]() { onCheckUpdates(); });
		footer->addWidget(feedbackLbl_, 1);
		footer->addWidget(btnWebUiLogin_);
		footer->addWidget(btnWebUi_);
		footer->addWidget(btnUpdates_);
		root->addLayout(footer);

		feedbackClearTimer_ = new QTimer(this);
		feedbackClearTimer_->setSingleShot(true);
		connect(feedbackClearTimer_, &QTimer::timeout, this, [this]() {
			feedbackLbl_->setText(" ");
			feedbackIsError_ = false;
		});
	}

	void setFeedback(const QString &msg, bool isError, bool isSuccess, bool autoClear = true)
	{
		feedbackIsError_ = isError;
		feedbackLbl_->setStyleSheet(isError ? "color: #d65c5c;" : (isSuccess ? "color: #4ab274;" : "color: #969dac;"));
		feedbackLbl_->setText(msg.isEmpty() ? " " : msg);
		feedbackClearTimer_->stop();
		if (!msg.isEmpty() && !isError && autoClear) {
			feedbackClearTimer_->start(5000);
		}
	}

	void triggerImmediatePoll()
	{
		{
			std::lock_guard<std::mutex> lk(pollCvMutex_);
			pollNowRequested_ = true;
		}
		pollCv_.notify_all();
	}

	void startPollThread()
	{
		auto shared = shared_;
		pollThread_ = std::thread([this, shared]() {
			SunshineCredentials lastRejectedDiskCreds;
			while (!stopPolling_.load()) {
				SunshineCredentials credsCopy;
				std::string preferredIpCopy;
				{
					std::lock_guard<std::mutex> lk(shared->mutex);
					credsCopy = shared->creds;
					preferredIpCopy = shared->preferredLanIp;
				}
				auto svc = SunshineApi::queryServiceState();
				ApiPollResult poll;
				if (svc == SunshineServiceState::Running) {
					poll = SunshineApi::pollStatus(credsCopy);
					if (poll.reachable && poll.authRequired) {
						SunshineCredentials diskCreds;
						if (SunshineApi::loadCredentials(diskCreds) && diskCreds.valid() &&
						    diskCreds != credsCopy && diskCreds != lastRejectedDiskCreds) {
							auto retry = SunshineApi::pollStatus(diskCreds);
							if (retry.reachable && !retry.authRequired) {
								{
									std::lock_guard<std::mutex> lk(shared->mutex);
									if (shared->creds == credsCopy) {
										shared->creds = diskCreds;
									}
								}
								lastRejectedDiskCreds = SunshineCredentials{};
								poll = std::move(retry);
							} else if (retry.reachable && retry.authRequired) {
								lastRejectedDiskCreds = diskCreds;
							}
						}
					}
				} else {
					poll.reachable = false;
				}

				bool isWifi = false;
				std::string adapterName;
				std::string ip =
					SunshineApi::resolveSelectedLanIp(preferredIpCopy, &isWifi, &adapterName);
				bool pending = !poll.pendingPairings.empty();
				bool authReq = poll.authRequired;

				if (!stopPolling_.load() && shared->alive.load(std::memory_order_acquire)) {
					postToGui([this, svc, poll = std::move(poll), ip = std::move(ip), isWifi,
						   adapterName = std::move(adapterName)]() mutable {
						onPollResult(svc, std::move(poll), std::move(ip), isWifi,
							     std::move(adapterName));
					});
				}

				bool visible = shared->windowVisible.load(std::memory_order_relaxed);
				int intervalMs = (visible || pending || authReq) ? 1500 : 4000;
				std::unique_lock<std::mutex> lk(pollCvMutex_);
				pollCv_.wait_for(lk, std::chrono::milliseconds(intervalMs),
						 [this]() { return stopPolling_.load() || pollNowRequested_; });
				pollNowRequested_ = false;
			}
		});
	}

	void runInitialSetupAsync()
	{
		if (busyAction_)
			return;
		busyAction_ = true;
		setFeedback(qTr(StrId::SvcConfiguring), false, false, false);
		updateButtons();

		auto shared = shared_;
		launchWorker([this, shared]() {
			std::string log;
			bool ok = SunshineApi::setupSunshineForDualPc(log);
			if (ok) {
				SunshineCredentials reloaded;
				if (SunshineApi::loadCredentials(reloaded)) {
					std::lock_guard<std::mutex> lk(shared->mutex);
					shared->creds = reloaded;
				}
			}
			postToGui([this, ok, log]() {
				busyAction_ = false;
				if (ok) {
					settings_ = SunshineApi::loadSettings();
					{
						std::lock_guard<std::mutex> lk(shared_->mutex);
						shared_->preferredLanIp = settings_.preferredLanIp;
					}
					lanIp_ = SunshineApi::resolveSelectedLanIp(
						settings_.preferredLanIp, &gpu_.primaryIsWifi, &lanAdapterName_);
				}
				setFeedback(ok ? qTr(StrId::SvcReady) : QString::fromUtf8(log.c_str()), !ok, ok);
				applyVisualState();
				triggerImmediatePoll();
			});
		});
	}

	void onPollResult(SunshineServiceState svc, ApiPollResult poll, std::string ip, bool isWifi,
			  std::string adapterName)
	{
		hasPolled_ = true;
		svcState_ = svc;
		lastPoll_ = std::move(poll);
		lanIp_ = std::move(ip);
		lanAdapterName_ = std::move(adapterName);
		gpu_.primaryIsWifi = isWifi;

		// If Sunshine is running unclaimed (HTTP 307 -> /welcome), claim it over pinned loopback HTTPS
		// automatically instead of ever reporting a false "Sunshine Ready".
		if (lastPoll_.needsInitialSetup && !autoSetupAttemptedThisRun_ && !busyAction_) {
			autoSetupAttemptedThisRun_ = true;
			applyVisualState();
			runInitialSetupAsync();
			return;
		}

		if (settings_.autoOptimize && !autoOptimizedThisRun_ && !busyAction_ && lastPoll_.reachable &&
		    !lastPoll_.authRequired && !lastPoll_.needsInitialSetup &&
		    SunshineApi::needsOptimization(settings_, gpu_)) {
			autoOptimizedThisRun_ = true;
			bool sameGpu = (!settings_.lastOptimizedGpuFingerprint.empty() &&
					settings_.lastOptimizedGpuFingerprint == gpu_.fingerprint);
			runOptimizeAsync(settings_.encoderPreset,
					 trFmt(sameGpu ? StrId::MsgUpdatingTuning : StrId::MsgNewGpuOpt, gpu_.name));
			return;
		}

		if (!lastPoll_.pendingPairings.empty()) {
			const auto &latest = lastPoll_.pendingPairings.back();
			activePairingId_ = latest.id;
			activePairingAddress_ = latest.address;
			if (latest.id != lastAnnouncedPairingId_) {
				lastAnnouncedPairingId_ = latest.id;
				editPin_->clear();
				setFeedback(" ", false, false);
				applyVisualState();
				editPin_->setFocus();
				return;
			}
		} else {
			activePairingId_.clear();
			activePairingAddress_.clear();
			lastAnnouncedPairingId_.clear();
		}

		applyVisualState();
		drainPendingUpdateDialog();
	}

	void updateButtons()
	{
		bool showLogin = (card2Stack_->currentIndex() == PageLogin);
		bool showPin = (card2Stack_->currentIndex() == PagePin);
		btnPair_->setEnabled(showPin && !busyAction_);
		btnCancelPair_->setEnabled(showPin && !busyAction_);
		btnLogin_->setEnabled(showLogin && !busyAction_);
		btnResetLogin_->setEnabled(showLogin && !busyAction_);
		btnOptimize_->setEnabled(!busyAction_ && !showLogin);
		btnAdvanced_->setEnabled(!busyAction_);
		btnRestartSvc_->setEnabled(!busyAction_);
		btnUpdates_->setEnabled(!checkingUpdates_);
		int row = listClients_->currentRow();
		bool hasClientSel = (row >= 0 && static_cast<size_t>(row) < cachedClientUuids_.size());
		btnUnpair_->setEnabled(hasClientSel && !busyAction_);
	}

	void applyVisualState()
	{
		// Card 1 dot + status
		const char *dotColor = "#eb9e34";
		QString svcTxt = qTr(StrId::SvcChecking);
		PageIndex page = PageChecking;

		if (hasPolled_) {
			if (lastPoll_.needsInitialSetup) {
				dotColor = "#eb9e34";
				svcTxt = qTr(StrId::SvcConfiguring);
				page = PageChecking;
			} else if (lastPoll_.reachable && !lastPoll_.authRequired) {
				dotColor = "#4ab274";
				svcTxt = qTr(StrId::SvcReady);
				page = lastPoll_.pendingPairings.empty() ? PageWaiting : PagePin;
			} else if (lastPoll_.reachable && lastPoll_.authRequired) {
				dotColor = "#eb9e34";
				svcTxt = qTr(StrId::SvcRunningSignIn);
				page = PageLogin;
			} else if (svcState_ == SunshineServiceState::Starting) {
				dotColor = "#eb9e34";
				svcTxt = qTr(StrId::SvcStarting);
				page = PageChecking;
			} else if (svcState_ == SunshineServiceState::Running) {
				dotColor = "#eb9e34";
				svcTxt = qTr(StrId::SvcConnecting);
				page = PageChecking;
			} else if (svcState_ == SunshineServiceState::NotInstalled) {
				dotColor = "#d65c5c";
				svcTxt = qTr(StrId::SvcNotInstalled);
				page = PageNotInstalled;
			} else {
				dotColor = "#d65c5c";
				svcTxt = qTr(StrId::SvcStopped);
				page = PageStopped;
			}
		}

		statusDot_->setStyleSheet(QString("background-color: %1; border-radius: 5px;").arg(dotColor));
		svcLabel_->setText(svcTxt);
		btnRestartSvc_->setText(qTrBtn(svcState_ == SunshineServiceState::Running ? StrId::BtnRestartSunshine
											  : StrId::BtnStartSunshine));

		const std::string &ipTag =
			(!settings_.preferredLanIp.empty() && lanIp_ == settings_.preferredLanIp &&
			 !lanAdapterName_.empty())
				? lanAdapterName_
				: pcName_;
		QString ipLine = qTr(StrId::LanIpPrefix) + "  " +
				 (lanIp_.empty() ? qTr(StrId::Detecting) : QString::fromUtf8(lanIp_.c_str())) + "  (" +
				 QString::fromUtf8(ipTag.c_str()) + ")";
		if (gpu_.primaryIsWifi) {
			ipLine += "  " + qTr(StrId::WifiHint);
			ipLabel_->setStyleSheet("color: #eb9e34;");
		} else {
			ipLabel_->setStyleSheet("color: #969dac;");
		}
		ipLabel_->setText(ipLine);

		bool isOpt = !SunshineApi::needsOptimization(settings_, gpu_);
		QString gpuSuffix = isOpt ? qTr(StrId::GpuOptimized)
					  : (page == PageLogin ? qTr(StrId::GpuSignInToOpt) : qTr(StrId::GpuClickOpt));
		gpuLabel_->setStyleSheet(isOpt ? "color: #4ab274;" : "color: #969dac;");
		gpuLabel_->setText(qTr(StrId::GpuPrefix) + " " + QString::fromUtf8(gpu_.name.c_str()) + "  " + gpuSuffix);

		// Card 2
		bool isPin = (page == PagePin);
		card2_->setObjectName(isPin ? "cardHighlight" : "card");
		card2_->style()->unpolish(card2_);
		card2_->style()->polish(card2_);
		if (isPin && !lastPoll_.pendingPairings.empty()) {
			const auto &p = lastPoll_.pendingPairings.back();
			pinHeader_->setText(
				qTrFmt(StrId::PairReqTitle, p.address.empty() ? moonlight_sender::tr(StrId::LanDevice) : p.address));
		}
		if (card2Stack_->currentIndex() != page) {
			if (feedbackIsError_ || page == PagePin) {
				setFeedback(" ", false, false);
			}
			card2Stack_->setCurrentIndex(page);
		}

		// Card 3 paired clients
		pairedHdr_->setText(qTrFmt(StrId::PairedClientsHeader, std::to_string(lastPoll_.pairedClients.size())));
		std::vector<std::string> nextLabels;
		std::vector<std::string> nextUuids;
		for (const auto &c : lastPoll_.pairedClients) {
			nextLabels.push_back(c.name.empty() ? ("OBS Studio (" + c.uuid.substr(0, 8) + ")") : c.name);
			nextUuids.push_back(c.uuid);
		}
		if (nextLabels != cachedClientLabels_ || nextUuids != cachedClientUuids_ ||
		    (nextLabels.empty() && listClients_->count() == 0)) {
			std::string prevUuid;
			int curRow = listClients_->currentRow();
			if (curRow >= 0 && static_cast<size_t>(curRow) < cachedClientUuids_.size()) {
				prevUuid = cachedClientUuids_[static_cast<size_t>(curRow)];
			}
			listClients_->clear();
			if (nextLabels.empty()) {
				auto *emptyItem = new QListWidgetItem(qTr(StrId::NoPairedClients));
				emptyItem->setFlags(Qt::NoItemFlags);
				emptyItem->setForeground(QColor("#969dac"));
				listClients_->addItem(emptyItem);
			} else {
				int restore = -1;
				for (size_t i = 0; i < nextLabels.size(); ++i) {
					listClients_->addItem(QString::fromUtf8(nextLabels[i].c_str()));
					if (!prevUuid.empty() && nextUuids[i] == prevUuid) {
						restore = static_cast<int>(i);
					}
				}
				if (restore >= 0) {
					listClients_->setCurrentRow(restore);
				}
			}
			cachedClientLabels_ = std::move(nextLabels);
			cachedClientUuids_ = std::move(nextUuids);
		}

		updateButtons();
	}

	void onCopyIp()
	{
		if (lanIp_.empty()) {
			setFeedback(qTr(StrId::MsgNoLanIp), true, false);
		} else {
			QApplication::clipboard()->setText(QString::fromUtf8(lanIp_.c_str()));
			setFeedback(qTrFmt(StrId::MsgCopiedIp, lanIp_), false, true);
		}
	}

	void onRestartService()
	{
		if (busyAction_)
			return;
		autoSetupAttemptedThisRun_ = false;
		busyAction_ = true;
		setFeedback(qTr(StrId::MsgRestartingSvc), false, false, false);
		updateButtons();
		launchWorker([this]() {
			std::string err;
			bool ok = SunshineApi::startOrRestartService(true, err);
			postToGui([this, ok, err]() {
				busyAction_ = false;
				setFeedback(ok ? qTr(StrId::MsgSvcRunning)
					       : (err.empty() ? qTr(StrId::MsgSvcStartFailed)
							      : QString::fromUtf8(err.c_str())),
					    !ok, ok);
				updateButtons();
				triggerImmediatePoll();
			});
		});
	}

	void runOptimizeAsync(const std::string &presetId, const std::string &statusText)
	{
		if (busyAction_)
			return;
		busyAction_ = true;
		setFeedback(QString::fromUtf8(statusText.c_str()), false, false, false);
		updateButtons();

		auto shared = shared_;
		GpuInfo gpuCopy = gpu_;
		launchWorker([this, shared, gpuCopy, presetId]() {
			SunshineCredentials creds;
			{
				std::lock_guard<std::mutex> lk(shared->mutex);
				creds = shared->creds;
			}
			std::string summary, err;
			bool ok = SunshineApi::applyOptimalSettings(creds, gpuCopy, presetId, true, summary, err);
			std::string localizedSummary =
				trFmt(StrId::MsgOptimizedSummary, gpuCopy.name,
				      SunshineApi::describeOptimalPreset(gpuCopy, presetId));
			postToGui([this, ok, msg = ok ? localizedSummary : err]() {
				busyAction_ = false;
				if (ok) {
					SenderSettings disk = SunshineApi::loadSettings();
					settings_.lastOptimizedGpuFingerprint = disk.lastOptimizedGpuFingerprint;
					settings_.lastOptimizedConfigRevision = disk.lastOptimizedConfigRevision;
				}
				setFeedback(QString::fromUtf8(msg.c_str()), !ok, ok);
				applyVisualState();
				triggerImmediatePoll();
			});
		});
	}

	void runApplyMonitorAsync(const std::string &outputName, const std::string &statusText)
	{
		if (busyAction_)
			return;
		busyAction_ = true;
		setFeedback(QString::fromUtf8(statusText.c_str()), false, false, false);
		updateButtons();

		auto shared = shared_;
		launchWorker([this, shared, outputName]() {
			SunshineCredentials creds;
			{
				std::lock_guard<std::mutex> lk(shared->mutex);
				creds = shared->creds;
			}
			std::string err;
			bool ok = SunshineApi::applyOutputName(creds, outputName, true, err);
			postToGui([this, ok, msg = ok ? std::string(moonlight_sender::tr(StrId::MsgMonitorApplied)) : err]() {
				busyAction_ = false;
				setFeedback(QString::fromUtf8(msg.c_str()), !ok, ok);
				applyVisualState();
				triggerImmediatePoll();
			});
		});
	}

	void runOptimizeAndMonitorAsync(const std::string &presetId, const std::string &outputName,
					const std::string &statusText)
	{
		if (busyAction_)
			return;
		busyAction_ = true;
		setFeedback(QString::fromUtf8(statusText.c_str()), false, false, false);
		updateButtons();

		auto shared = shared_;
		GpuInfo gpuCopy = gpu_;
		launchWorker([this, shared, gpuCopy, presetId, outputName]() {
			SunshineCredentials creds;
			{
				std::lock_guard<std::mutex> lk(shared->mutex);
				creds = shared->creds;
			}
			std::string monErr;
			SunshineApi::applyOutputName(creds, outputName, false, monErr);
			std::string summary, err;
			bool ok = SunshineApi::applyOptimalSettings(creds, gpuCopy, presetId, true, summary, err);
			std::string localizedSummary =
				trFmt(StrId::MsgOptimizedSummary, gpuCopy.name,
				      SunshineApi::describeOptimalPreset(gpuCopy, presetId));
			postToGui([this, ok, msg = ok ? localizedSummary : err]() {
				busyAction_ = false;
				if (ok) {
					SenderSettings disk = SunshineApi::loadSettings();
					settings_.lastOptimizedGpuFingerprint = disk.lastOptimizedGpuFingerprint;
					settings_.lastOptimizedConfigRevision = disk.lastOptimizedConfigRevision;
				}
				setFeedback(QString::fromUtf8(msg.c_str()), !ok, ok);
				applyVisualState();
				triggerImmediatePoll();
			});
		});
	}

	void onWebUiLoginClicked()
	{
		modalOpen_ = true;
		WebUiLoginDialog dlg(shared_, this);
		dlg.exec();
		modalOpen_ = false;
		triggerImmediatePoll();
		drainPendingUpdateDialog();
	}

	void onAdvancedClicked()
	{
		modalOpen_ = true;
		SunshineCredentials credsCopy;
		{
			std::lock_guard<std::mutex> lk(shared_->mutex);
			credsCopy = shared_->creds;
		}
		auto displays = SunshineApi::listDisplayOutputs(credsCopy);
		std::string oldOutputName = SunshineApi::getCurrentOutputName(credsCopy);
		auto nics = SunshineApi::listLanInterfaces();
		AdvancedEncoderDialog dlg(gpu_, settings_.encoderPreset, displays, oldOutputName, nics,
					  settings_.preferredLanIp, settings_.checkUpdatesOnStartup, this);
		int res = dlg.exec();
		modalOpen_ = false;
		if (res == QDialog::Accepted) {
			std::string oldPreset = settings_.encoderPreset;
			std::string newPreset = dlg.selectedPresetId();
			std::string newOutputName = dlg.selectedOutputName();
			std::string oldPreferredIp = settings_.preferredLanIp;
			std::string newPreferredIp = dlg.selectedPreferredLanIp();
			bool oldStartupUpdates = settings_.checkUpdatesOnStartup;
			bool newStartupUpdates = dlg.checkUpdatesOnStartup();
			bool monitorChanged = (newOutputName != oldOutputName);
			settings_.encoderPreset = newPreset;
			settings_.preferredLanIp = newPreferredIp;
			settings_.checkUpdatesOnStartup = newStartupUpdates;
			{
				std::lock_guard<std::mutex> lk(shared_->mutex);
				shared_->preferredLanIp = newPreferredIp;
			}
			SunshineApi::saveSettings(settings_);
			lanIp_ = SunshineApi::resolveSelectedLanIp(settings_.preferredLanIp, &gpu_.primaryIsWifi,
								   &lanAdapterName_);
			applyVisualState();
			bool needReopt = SunshineApi::shouldReoptimizeAfterAdvancedSave(
				oldPreset, newPreset, oldStartupUpdates, newStartupUpdates, settings_, gpu_,
				(oldPreferredIp != newPreferredIp) || monitorChanged);
			if (needReopt && monitorChanged) {
				runOptimizeAndMonitorAsync(settings_.encoderPreset, newOutputName,
							   moonlight_sender::tr(StrId::MsgApplyingEncoder));
			} else if (needReopt) {
				runOptimizeAsync(settings_.encoderPreset,
						 moonlight_sender::tr(StrId::MsgApplyingEncoder));
			} else if (monitorChanged) {
				runApplyMonitorAsync(newOutputName, moonlight_sender::tr(StrId::MsgApplyingMonitor));
			} else {
				setFeedback(qTr(StrId::UpdSavedSettings), false, true);
			}
		}
		drainPendingUpdateDialog();
	}

	void onPairClicked()
	{
		if (busyAction_ || activePairingId_.empty())
			return;
		std::string pin = editPin_->text().trimmed().toStdString();
		bool allDigits = (pin.size() == 4) &&
				 std::all_of(pin.begin(), pin.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
		if (!allDigits) {
			setFeedback(qTr(StrId::MsgEnterValidPin), true, false);
			editPin_->setFocus();
			return;
		}
		std::string devName = editDevName_->text().trimmed().toStdString();
		if (devName.empty())
			devName = "OBS Studio";

		busyAction_ = true;
		setFeedback(qTr(StrId::MsgPairing), false, false, false);
		updateButtons();

		auto shared = shared_;
		std::string activeId = activePairingId_;
		std::string activeAddr = activePairingAddress_;

		launchWorker([this, shared, activeId, activeAddr, pin, devName]() {
			SunshineCredentials creds;
			{
				std::lock_guard<std::mutex> lk(shared->mutex);
				creds = shared->creds;
			}
			std::vector<PendingPairing> fresh;
			bool authReq = false;
			std::string err;
			bool ok = false;
			std::string msg;
			if (!SunshineApi::getPendingPairings(creds, fresh, authReq, err)) {
				msg = err.empty() ? moonlight_sender::tr(StrId::MsgReachFailed) : err;
			} else if (fresh.empty()) {
				msg = moonlight_sender::tr(StrId::MsgPairExpired);
			} else {
				std::string targetId, targetAddr;
				if (!activeAddr.empty()) {
					for (auto it = fresh.rbegin(); it != fresh.rend(); ++it) {
						if (it->address == activeAddr) {
							targetId = it->id;
							targetAddr = it->address;
							break;
						}
					}
				}
				if (targetId.empty()) {
					for (const auto &e : fresh) {
						if (e.id == activeId) {
							targetId = e.id;
							targetAddr = e.address;
							break;
						}
					}
				}
				if (targetId.empty() && activeAddr.empty()) {
					targetId = fresh.back().id;
					targetAddr = fresh.back().address;
				}
				if (targetId.empty()) {
					msg = moonlight_sender::tr(StrId::MsgPairExpiredNew);
				} else {
					ok = SunshineApi::submitPin(creds, targetId, pin, devName, err);
					if (ok && !targetAddr.empty()) {
						for (const auto &e : fresh) {
							if (e.id != targetId && e.address == targetAddr) {
								std::string ignore;
								SunshineApi::cancelPairing(creds, e.id, ignore);
							}
						}
					}
					msg = ok ? moonlight_sender::tr(StrId::MsgPairedOk) : err;
				}
			}

			postToGui([this, ok, msg]() {
				busyAction_ = false;
				if (ok) {
					editPin_->clear();
				}
				setFeedback(QString::fromUtf8(msg.c_str()), !ok, ok);
				updateButtons();
				triggerImmediatePoll();
			});
		});
	}

	void onCancelPairingClicked()
	{
		if (busyAction_ || activePairingId_.empty())
			return;
		busyAction_ = true;
		setFeedback(qTr(StrId::MsgCancellingPair), false, false, false);
		updateButtons();

		auto shared = shared_;
		std::string activeId = activePairingId_;
		std::string activeAddr = activePairingAddress_;
		launchWorker([this, shared, activeId, activeAddr]() {
			SunshineCredentials creds;
			{
				std::lock_guard<std::mutex> lk(shared->mutex);
				creds = shared->creds;
			}
			std::vector<PendingPairing> fresh;
			bool authReq = false;
			std::string fetchErr;
			bool gotFresh = SunshineApi::getPendingPairings(creds, fresh, authReq, fetchErr);
			std::string err;
			bool ok = SunshineApi::cancelPairing(creds, activeId, err);
			if (gotFresh && !activeAddr.empty()) {
				for (const auto &e : fresh) {
					if (e.id != activeId && e.address == activeAddr) {
						std::string ignore;
						if (SunshineApi::cancelPairing(creds, e.id, ignore)) {
							ok = true;
						}
					}
				}
			}
			postToGui([this, ok, msg = ok ? std::string(moonlight_sender::tr(StrId::MsgPairCancelled)) : err]() {
				busyAction_ = false;
				setFeedback(QString::fromUtf8(msg.c_str()), !ok, ok);
				updateButtons();
				triggerImmediatePoll();
			});
		});
	}

	void onLoginClicked()
	{
		if (busyAction_)
			return;
		SunshineCredentials creds;
		creds.username = editUser_->text().toStdString();
		creds.password = editPass_->text().toStdString();
		if (!creds.valid()) {
			setFeedback(qTr(StrId::MsgEnterLogin), true, false);
			return;
		}
		busyAction_ = true;
		setFeedback(qTr(StrId::MsgCheckingLogin), false, false, false);
		updateButtons();

		auto shared = shared_;
		launchWorker([this, shared, creds]() {
			std::string err;
			bool ok = SunshineApi::testCredentials(creds, err);
			if (ok) {
				std::string saveErr;
				SunshineApi::saveCredentials(creds, false, saveErr);
				std::lock_guard<std::mutex> lk(shared->mutex);
				shared->creds = creds;
			}
			postToGui([this, ok, msg = ok ? std::string(moonlight_sender::tr(StrId::MsgSignedIn)) : err]() {
				busyAction_ = false;
				if (ok) {
					editPass_->clear();
				}
				setFeedback(QString::fromUtf8(msg.c_str()), !ok, ok);
				updateButtons();
				triggerImmediatePoll();
			});
		});
	}

	void onResetLoginClicked()
	{
		if (busyAction_)
			return;
		modalOpen_ = true;
		bool confirmed = askYesNo(this, QMessageBox::Warning, qTr(StrId::MsgResetTitle),
					  qTr(StrId::MsgResetConfirm), false);
		modalOpen_ = false;
		if (!confirmed) {
			drainPendingUpdateDialog();
			return;
		}
		busyAction_ = true;
		setFeedback(qTr(StrId::MsgResetting), false, false, false);
		updateButtons();

		auto shared = shared_;
		launchWorker([this, shared]() {
			std::string log;
			bool ok = SunshineApi::resetSunshineLoginAndConfig(log);
			if (ok) {
				SunshineCredentials reloaded;
				if (SunshineApi::loadCredentials(reloaded)) {
					std::lock_guard<std::mutex> lk(shared->mutex);
					shared->creds = reloaded;
				}
			}
			postToGui([this, ok, log]() {
				busyAction_ = false;
				if (ok) {
					editUser_->clear();
					editPass_->clear();
					settings_ = SunshineApi::loadSettings();
					{
						std::lock_guard<std::mutex> lk(shared_->mutex);
						shared_->preferredLanIp = settings_.preferredLanIp;
					}
					lanIp_ = SunshineApi::resolveSelectedLanIp(
						settings_.preferredLanIp, &gpu_.primaryIsWifi, &lanAdapterName_);
				}
				setFeedback(ok ? qTr(StrId::MsgResetDone)
					       : (log.empty() ? qTr(StrId::MsgResetFailed)
							      : QString::fromUtf8(log.c_str())),
					    !ok, ok);
				applyVisualState();
				triggerImmediatePoll();
			});
		});
	}

	void onUnpairClicked()
	{
		if (busyAction_)
			return;
		int sel = listClients_->currentRow();
		if (sel < 0 || static_cast<size_t>(sel) >= cachedClientUuids_.size()) {
			setFeedback(qTr(StrId::MsgSelectClientFirst), true, false);
			return;
		}
		std::string uuid = cachedClientUuids_[static_cast<size_t>(sel)];
		std::string name = cachedClientLabels_[static_cast<size_t>(sel)];
		modalOpen_ = true;
		bool confirmed = askYesNo(this, QMessageBox::Question, qTr(StrId::MsgUnpairTitle),
					  qTrFmt(StrId::MsgUnpairConfirm, name), false);
		modalOpen_ = false;
		if (!confirmed) {
			drainPendingUpdateDialog();
			return;
		}

		busyAction_ = true;
		setFeedback(qTrFmt(StrId::MsgUnpairing, name), false, false, false);
		updateButtons();

		auto shared = shared_;
		launchWorker([this, shared, uuid]() {
			SunshineCredentials creds;
			{
				std::lock_guard<std::mutex> lk(shared->mutex);
				creds = shared->creds;
			}
			std::string err;
			bool ok = SunshineApi::unpairClient(creds, uuid, err);
			postToGui([this, ok, msg = ok ? std::string(moonlight_sender::tr(StrId::MsgUnpaired)) : err]() {
				busyAction_ = false;
				setFeedback(QString::fromUtf8(msg.c_str()), !ok, ok);
				updateButtons();
				triggerImmediatePoll();
			});
		});
	}

	void drainPendingUpdateDialog()
	{
		if (!pendingUpdateDialog_ || modalOpen_)
			return;
		int curPage = card2Stack_ ? card2Stack_->currentIndex() : PageWaiting;
		if (pendingUpdateFromStartup_ && (curPage == PagePin || curPage == PageLogin)) {
			return;
		}
		pendingUpdateDialog_ = false;
		moonlight_obs::ReleaseInfo rel = pendingUpdateRelease_;
		bool fromStartup = pendingUpdateFromStartup_;
		modalOpen_ = true;
		SenderUpdateDialog dlg(rel, fromStartup, this);
		dlg.exec();
		modalOpen_ = false;
		if (dlg.skippedVersion()) {
			settings_.dismissedUpdateVersion = rel.version;
			SunshineApi::saveSettings(settings_);
		}
	}

	void onCheckUpdates() { startUpdateCheck(false); }

	void startUpdateCheck(bool silentStartup)
	{
		if (checkingUpdates_)
			return;
		checkingUpdates_ = true;
		updateButtons();
		if (!silentStartup) {
			setFeedback(qTr(StrId::MsgCheckingUpdates), false, false, false);
		}

		launchWorker([this, silentStartup]() {
			auto res = moonlight_obs::UpdateChecker::checkForUpdates(MOONLIGHT_SENDER_VERSION);
			postToGui([this, res, silentStartup]() {
				checkingUpdates_ = false;
				updateButtons();
				if (res.status == moonlight_obs::UpdateCheckStatus::UpdateAvailable) {
					bool shouldShow = !silentStartup ||
							  moonlight_obs::UpdateChecker::shouldPromptOnStartup(
								  MOONLIGHT_SENDER_VERSION, res.latest.version,
								  settings_.dismissedUpdateVersion);
					if (shouldShow) {
						setFeedback(qTrFmt(StrId::MsgUpdateAvailShort, res.latest.version),
							    false, true);
						pendingUpdateDialog_ = true;
						pendingUpdateRelease_ = res.latest;
						pendingUpdateFromStartup_ = silentStartup;
						drainPendingUpdateDialog();
					}
				} else if (!silentStartup) {
					if (res.status == moonlight_obs::UpdateCheckStatus::UpToDate) {
						setFeedback(qTrFmt(StrId::MsgUpToDate, MOONLIGHT_SENDER_VERSION), false,
							    true);
					} else {
						setFeedback(qTrFmt(StrId::MsgUpdateFailed, res.errorMessage), true,
							    false);
					}
				}
			});
		});
	}

	std::shared_ptr<SharedState> shared_ = std::make_shared<SharedState>();
	std::string pcName_;
	std::string lanIp_;
	std::string lanAdapterName_;
	GpuInfo gpu_;
	SenderSettings settings_;
	SunshineServiceState svcState_ = SunshineServiceState::Unknown;
	ApiPollResult lastPoll_;
	bool hasPolled_ = false;
	bool autoOptimizedThisRun_ = false;
	bool autoSetupAttemptedThisRun_ = false;
	bool busyAction_ = false;
	bool checkingUpdates_ = false;
	bool modalOpen_ = false;
	bool pendingUpdateDialog_ = false;
	moonlight_obs::ReleaseInfo pendingUpdateRelease_;
	bool pendingUpdateFromStartup_ = false;
	bool feedbackIsError_ = false;
	std::vector<TrackedWorker> workers_;

	std::vector<std::string> cachedClientLabels_;
	std::vector<std::string> cachedClientUuids_;
	std::string lastAnnouncedPairingId_;
	std::string activePairingId_;
	std::string activePairingAddress_;

	QLabel *statusDot_ = nullptr;
	QLabel *svcLabel_ = nullptr;
	QLabel *ipLabel_ = nullptr;
	QLabel *gpuLabel_ = nullptr;
	QPushButton *btnCopyIp_ = nullptr;
	QPushButton *btnRestartSvc_ = nullptr;
	QCheckBox *chkAutoOpt_ = nullptr;
	QPushButton *btnOptimize_ = nullptr;
	QPushButton *btnAdvanced_ = nullptr;

	QFrame *card2_ = nullptr;
	QStackedWidget *card2Stack_ = nullptr;
	QLabel *pinHeader_ = nullptr;
	QLineEdit *editPin_ = nullptr;
	QLineEdit *editDevName_ = nullptr;
	QPushButton *btnPair_ = nullptr;
	QPushButton *btnCancelPair_ = nullptr;
	QLineEdit *editUser_ = nullptr;
	QLineEdit *editPass_ = nullptr;
	QPushButton *btnLogin_ = nullptr;
	QPushButton *btnResetLogin_ = nullptr;

	QLabel *pairedHdr_ = nullptr;
	QListWidget *listClients_ = nullptr;
	QPushButton *btnUnpair_ = nullptr;
	QPushButton *btnRefresh_ = nullptr;
	QLabel *feedbackLbl_ = nullptr;
	QPushButton *btnWebUiLogin_ = nullptr;
	QPushButton *btnWebUi_ = nullptr;
	QPushButton *btnUpdates_ = nullptr;
	QTimer *feedbackClearTimer_ = nullptr;

	std::atomic<bool> stopPolling_{false};
	std::mutex pollCvMutex_;
	std::condition_variable pollCv_;
	bool pollNowRequested_ = false;
	std::thread pollThread_;
};

} // namespace

int main(int argc, char *argv[])
{
	std::string langOverride;
	for (int i = 1; i < argc; ++i) {
		std::string arg(argv[i]);
		if (arg.rfind("--lang=", 0) == 0) {
			langOverride = arg.substr(7);
		}
	}
	initSenderLanguage(langOverride);

	for (int i = 1; i < argc; ++i) {
		std::string arg(argv[i]);
		if (arg == "--setup-sunshine") {
			std::string log;
			bool ok = SunshineApi::setupSunshineForDualPc(log);
			std::fprintf(ok ? stdout : stderr, "%s\n", log.c_str());
			return ok ? 0 : 1;
		}
		if (arg == "--auto-tune") {
			std::string log;
			bool ok = SunshineApi::runSilentAutoTuneIfNeeded(log);
			return ok ? 0 : 1;
		}
		if (arg == "--restart-service") {
			std::string err;
			bool ok = SunshineApi::startOrRestartService(true, err);
			if (!ok && !err.empty()) {
				std::fprintf(stderr, "%s\n", err.c_str());
			}
			return ok ? 0 : 1;
		}
		if (arg == "--reset-sunshine") {
			std::string log;
			bool ok = SunshineApi::resetSunshineLoginAndConfig(log);
			std::fprintf(ok ? stdout : stderr, "%s\n", log.c_str());
			return ok ? 0 : 1;
		}
		if (arg == "--uninstall-cleanup") {
			return SunshineApi::uninstallProgramDataCleanup() ? 0 : 1;
		}
	}

	QApplication app(argc, argv);
	app.setApplicationName("Moonlight OBS Sender");
	app.setApplicationVersion(MOONLIGHT_SENDER_VERSION);
	app.setWindowIcon(QIcon::fromTheme("moonlight-obs-sender"));
	app.setStyleSheet(kDarkStyleSheet);

	SenderWindow win;
	win.show();
	return app.exec();
}
