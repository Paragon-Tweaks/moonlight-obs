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
#include <QPushButton>
#include <QVBoxLayout>

namespace moonlight_obs {

PairDialog::PairDialog(const std::string &hostAddress, uint16_t httpPort, const std::string &manualAddress,
		       QWidget *parent)
	: QDialog(parent),
	  hostAddress_(hostAddress),
	  httpPort_(httpPort ? httpPort : 47989),
	  manualAddress_(manualAddress),
	  pin_(IdentityManager::generatePairingPin())
{
	setWindowTitle("Pair with Host PC");
	setModal(true);
	setMinimumWidth(440);

	auto *layout = new QVBoxLayout(this);
	layout->setSpacing(12);

	auto *titleLabel = new QLabel(QString("Pairing with <b>%1:%2</b>")
					      .arg(QString::fromStdString(hostAddress_))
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
	pinLabel_->setAlignment(Qt::AlignCenter);
	layout->addWidget(pinLabel_);

	uint16_t webPort = static_cast<uint16_t>(httpPort_ + 1); // Sunshine default Web UI is 47990 (httpPort + 1)
	instructionsLabel_ = new QLabel(
		QString("Open your gaming PC's Sunshine / Apollo Web UI (usually <b>https://%1:%2/pin</b>), "
			"enter PIN <b>%3</b>, and enter a client name such as <i>%4</i>.")
			.arg(QString::fromStdString(hostAddress_))
			.arg(webPort)
			.arg(QString::fromStdString(pin_))
			.arg(QString::fromStdString(PluginConfig::instance().clientName())),
		this);
	instructionsLabel_->setWordWrap(true);
	instructionsLabel_->setAlignment(Qt::AlignCenter);
	layout->addWidget(instructionsLabel_);

	statusLabel_ = new QLabel("Waiting for PIN confirmation on host PC...", this);
	statusLabel_->setWordWrap(true);
	statusLabel_->setAlignment(Qt::AlignCenter);
	layout->addWidget(statusLabel_);

	auto *btnRow = new QHBoxLayout();
	btnRow->addStretch();
	cancelButton_ = new QPushButton("Cancel", this);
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

void PairDialog::reject()
{
	cancelFlag_.store(true);
	if (statusLabel_) {
		statusLabel_->setText("Cancelling...");
	}
	if (cancelButton_) {
		cancelButton_->setEnabled(false);
	}
	if (workerThread_.joinable()) {
		workerThread_.join();
	}
	QDialog::reject();
}

void PairDialog::startPairing()
{
	std::string addr = hostAddress_;
	uint16_t port = httpPort_;
	std::string pin = pin_;

	workerThread_ = std::thread([this, addr, port, pin]() {
		PairResult res = NvPairingManager::pair(addr, port, pin, &cancelFlag_);
		QMetaObject::invokeMethod(
			this, [this, res = std::move(res)]() mutable { finishPairingOnUiThread(std::move(res)); },
			Qt::QueuedConnection);
	});
}

void PairDialog::finishPairingOnUiThread(PairResult res)
{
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

	if (result_.state == PairState::Cancelled) {
		QDialog::reject();
		return;
	}

	QString errText;
	switch (result_.state) {
	case PairState::PinWrong:
		errText = "Incorrect PIN entered on host PC. Close and try again.";
		break;
	case PairState::AlreadyInProgress:
		errText = "Another pairing attempt is already in progress on the host PC.";
		break;
	default:
		errText = QString::fromStdString(result_.errorMessage.empty() ? "Pairing failed." : result_.errorMessage);
		break;
	}
	statusLabel_->setText(QString("<span style='color:#e05555;'>%1</span>").arg(errText.toHtmlEscaped()));
	cancelButton_->setText("Close");
	cancelButton_->setEnabled(true);
}

} // namespace moonlight_obs
