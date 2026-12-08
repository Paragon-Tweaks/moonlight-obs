/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 moonlight-obs contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "pair-dialog.hpp"
#include "config/identity-manager.hpp"
#include "config/plugin-config.hpp"

#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QMetaObject>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>

namespace moonlight_obs {

namespace {

QString formatUrlHost(const std::string &addr)
{
	QString q = QString::fromStdString(addr);
	if (q.contains(':') && !q.startsWith('[')) {
		return "[" + q + "]";
	}
	return q;
}

} // namespace

PairDialog::PairDialog(const std::string &hostAddress, uint16_t httpPort, const std::string &manualAddress,
		       QWidget *parent)
	: QDialog(parent),
	  hostAddress_(hostAddress),
	  httpPort_(httpPort ? httpPort : 47989),
	  manualAddress_(manualAddress),
	  pin_(IdentityManager::generatePairingPin())
{
	setWindowTitle("Pair with Gaming PC");
	setModal(true);
	setMinimumWidth(450);

	auto *layout = new QVBoxLayout(this);
	layout->setSpacing(12);
	layout->setContentsMargins(18, 16, 18, 16);

	auto *titleLabel = new QLabel(QString("Pairing with <b>%1:%2</b>")
					      .arg(QString::fromStdString(hostAddress_).toHtmlEscaped())
					      .arg(httpPort_),
				      this);
	titleLabel->setAlignment(Qt::AlignCenter);
	layout->addWidget(titleLabel);

	pinLabel_ = new QLabel(QString::fromStdString(pin_), this);
	QFont pinFont = pinLabel_->font();
	pinFont.setPointSize(32);
	pinFont.setBold(true);
	pinFont.setLetterSpacing(QFont::AbsoluteSpacing, 8.0);
	pinLabel_->setFont(pinFont);
	pinLabel_->setContentsMargins(8, 0, 0, 0); // compensate trailing letter-spacing so digits sit dead-center
	pinLabel_->setAlignment(Qt::AlignCenter);
	layout->addWidget(pinLabel_);

	instructionsLabel_ = new QLabel(this);
	instructionsLabel_->setWordWrap(true);
	instructionsLabel_->setAlignment(Qt::AlignCenter);
	layout->addWidget(instructionsLabel_);
	updateInstructionsText();

	progressBar_ = new QProgressBar(this);
	progressBar_->setRange(0, 0);
	progressBar_->setTextVisible(false);
	progressBar_->setMaximumHeight(6);
	layout->addWidget(progressBar_);

	statusLabel_ = new QLabel("Waiting for PIN confirmation on your Gaming PC...", this);
	statusLabel_->setWordWrap(true);
	statusLabel_->setAlignment(Qt::AlignCenter);
	layout->addWidget(statusLabel_);

	auto *btnRow = new QHBoxLayout();
	btnRow->addStretch();
	retryButton_ = new QPushButton("Try Again", this);
	retryButton_->setAutoDefault(false);
	retryButton_->setVisible(false);
	connect(retryButton_, &QPushButton::clicked, this, &PairDialog::onRetryClicked);
	btnRow->addWidget(retryButton_);

	cancelButton_ = new QPushButton("Cancel", this);
	cancelButton_->setAutoDefault(false);
	connect(cancelButton_, &QPushButton::clicked, this, &PairDialog::reject);
	btnRow->addWidget(cancelButton_);
	layout->addLayout(btnRow);

	startPairing();
}

PairDialog::~PairDialog()
{
	cancelFlag_.store(true);
	if (workerThread_.joinable()) {
		workerThread_.join();
	}
}

void PairDialog::updateInstructionsText()
{
	uint16_t webPort = static_cast<uint16_t>(httpPort_ + 1); // Sunshine default Web UI is 47990 (httpPort + 1)
	instructionsLabel_->setText(
		QString("On your Gaming PC, enter PIN <b>%3</b> in <b>Moonlight OBS Sender</b> "
			"(or in Sunshine / Apollo's PIN tab at <b>https://%1:%2/pin</b>).")
			.arg(formatUrlHost(hostAddress_).toHtmlEscaped())
			.arg(webPort)
			.arg(QString::fromStdString(pin_).toHtmlEscaped()));
}

void PairDialog::reject()
{
	if (!workerRunning_) {
		if (workerThread_.joinable()) {
			workerThread_.join();
		}
		QDialog::reject();
		return;
	}
	// Never block the Qt UI thread waiting on HTTP teardown; finishPairingOnUiThread closes when worker exits
	cancelFlag_.store(true);
	if (statusLabel_) {
		statusLabel_->setText("Cancelling...");
	}
	if (cancelButton_) {
		cancelButton_->setEnabled(false);
	}
	if (retryButton_) {
		retryButton_->setEnabled(false);
	}
}

void PairDialog::onRetryClicked()
{
	if (workerRunning_) {
		return;
	}
	if (workerThread_.joinable()) {
		workerThread_.join();
	}
	pin_ = IdentityManager::generatePairingPin();
	pinLabel_->setText(QString::fromStdString(pin_));
	pinLabel_->setEnabled(true);
	updateInstructionsText();
	retryButton_->setVisible(false);
	cancelButton_->setText("Cancel");
	cancelButton_->setEnabled(true);
	progressBar_->setVisible(true);
	statusLabel_->setText("Waiting for PIN confirmation on your Gaming PC...");
	startPairing();
}

void PairDialog::startPairing()
{
	cancelFlag_.store(false);
	workerRunning_ = true;

	std::string addr = hostAddress_;
	uint16_t port = httpPort_;
	std::string pin = pin_;
	QPointer<PairDialog> guard(this);

	workerThread_ = std::thread([guard, addr, port, pin]() {
		PairResult res = NvPairingManager::pair(addr, port, pin, guard ? &guard->cancelFlag_ : nullptr);
		if (!guard) {
			return;
		}
		QMetaObject::invokeMethod(
			guard.data(),
			[guard, res = std::move(res)]() mutable {
				if (guard) {
					guard->finishPairingOnUiThread(std::move(res));
				}
			},
			Qt::QueuedConnection);
	});
}

void PairDialog::finishPairingOnUiThread(PairResult res)
{
	workerRunning_ = false;
	if (workerThread_.joinable()) {
		workerThread_.join();
	}

	result_ = std::move(res);
	if (result_.state == PairState::Paired) {
		PairedHost host;
		host.uuid = result_.serverInfo.uuid;
		host.name = result_.serverInfo.hostname.empty() ? hostAddress_ : result_.serverInfo.hostname;
		host.address = hostAddress_;
		host.manualAddress = manualAddress_;
		host.httpPort = httpPort_;
		host.httpsPort = result_.serverInfo.httpsPort;
		host.macAddress = result_.serverInfo.macAddress;
		host.serverCertPem = result_.serverCertPem;
		host.appVersion = result_.serverInfo.appVersion;
		host.gfeVersion = result_.serverInfo.gfeVersion;
		host.isNvidiaServerSoftware = result_.serverInfo.isNvidiaServerSoftware;
		host.serverCodecModeSupport = result_.serverInfo.serverCodecModeSupport;

		PluginConfig::instance().upsertHost(host);
		succeeded_ = true;
		accept();
		return;
	}

	if (result_.state == PairState::Cancelled || cancelFlag_.load()) {
		QDialog::reject();
		return;
	}

	QString errText;
	switch (result_.state) {
	case PairState::PinWrong:
		errText = "Incorrect PIN entered on Gaming PC. Click Try Again for a fresh PIN.";
		break;
	case PairState::AlreadyInProgress:
		errText = "A previous pairing request is still open on your Gaming PC. "
			  "Click Cancel on the PIN prompt in Moonlight OBS Sender (on your Gaming PC), "
			  "then click Try Again here.";
		break;
	default:
		errText = QString::fromStdString(result_.errorMessage.empty() ? "Pairing failed." : result_.errorMessage);
		break;
	}
	progressBar_->setVisible(false);
	pinLabel_->setEnabled(false);
	statusLabel_->setText(QString("<span style='color:#e06c6c;'>%1</span>").arg(errText.toHtmlEscaped()));
	retryButton_->setVisible(true);
	retryButton_->setEnabled(true);
	cancelButton_->setText("Close");
	cancelButton_->setEnabled(true);
}

} // namespace moonlight_obs
