/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 moonlight-obs contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "settings-dialog.hpp"
#include "config/identity-manager.hpp"
#include "config/plugin-config.hpp"
#include "network/host-discovery.hpp"
#include "network/nv-http.hpp"
#include "pair-dialog.hpp"
#include "plugin-support.h"
#include "update-dialog.hpp"
#include "update/update-checker.hpp"

#include <obs-module.h>

#include <QCheckBox>
#include <QComboBox>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMetaObject>
#include <QPalette>
#include <QPointer>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <atomic>
#include <thread>

namespace moonlight_obs {

namespace {

QString trObs(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

bool parseHostAndPort(const std::string &input, std::string &outHost, uint16_t &outPort,
		      bool *outExplicitPort = nullptr)
{
	if (outExplicitPort) {
		*outExplicitPort = false;
	}
	std::string s = input;
	while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
		s.erase(s.begin());
	while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
		s.pop_back();
	if (s.empty()) {
		return false;
	}
	for (unsigned char c : s) {
		if (c < 0x20 || c == 0x7F || std::isspace(c)) {
			return false;
		}
	}

	outPort = 47989;
	// Handle [IPv6]:port
	if (s.front() == '[') {
		size_t closeBracket = s.find(']');
		if (closeBracket == std::string::npos) {
			return false;
		}
		outHost = s.substr(1, closeBracket - 1);
		if (closeBracket + 1 < s.size() && s[closeBracket + 1] == ':') {
			try {
				int p = std::stoi(s.substr(closeBracket + 2));
				if (p > 0 && p <= 65535) {
					outPort = static_cast<uint16_t>(p);
					if (outExplicitPort) {
						*outExplicitPort = true;
					}
				} else {
					return false;
				}
			} catch (...) {
				return false;
			}
		}
		return !outHost.empty();
	}

	size_t firstColon = s.find(':');
	size_t lastColon = s.rfind(':');
	if (firstColon != std::string::npos && firstColon == lastColon) {
		outHost = s.substr(0, firstColon);
		try {
			int p = std::stoi(s.substr(firstColon + 1));
			if (p > 0 && p <= 65535) {
				outPort = static_cast<uint16_t>(p);
				if (outExplicitPort) {
					*outExplicitPort = true;
				}
			} else {
				return false;
			}
		} catch (...) {
			return false;
		}
	} else {
		outHost = s;
	}
	return !outHost.empty();
}

} // namespace

SettingsDialog::SettingsDialog(QWidget *parent) : QDialog(parent)
{
	setWindowTitle(trObs("Settings.Title"));
	setMinimumSize(720, 560);

	auto *root = new QVBoxLayout(this);
	root->setSpacing(10);
	root->setContentsMargins(12, 12, 12, 12);

	auto configureTable = [](QTableWidget *table) {
		table->verticalHeader()->setVisible(false);
		table->verticalHeader()->setDefaultSectionSize(28);
		table->setSelectionBehavior(QAbstractItemView::SelectRows);
		table->setSelectionMode(QAbstractItemView::SingleSelection);
		table->setEditTriggers(QAbstractItemView::NoEditTriggers);
		table->setAlternatingRowColors(true);
		table->setShowGrid(false);
		table->horizontalHeader()->setHighlightSections(false);
		table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
		table->horizontalHeader()->setMinimumSectionSize(90);
		table->horizontalHeader()->setStyleSheet("QHeaderView::section { padding: 4px 10px; }");
		table->setStyleSheet("QTableWidget::item { padding: 2px 8px; }");
	};

	// 1. Paired Gaming PCs Group
	auto *pairedGroup = new QGroupBox(trObs("Settings.PairedGroup"), this);
	auto *pairedLayout = new QVBoxLayout(pairedGroup);

	pairedTable_ = new QTableWidget(0, 4, pairedGroup);
	pairedTable_->setHorizontalHeaderLabels(
		{trObs("Settings.ColName"), trObs("Settings.ColAddress"), trObs("Settings.ColStatus"),
		 trObs("Settings.ColMac")});
	configureTable(pairedTable_);
	pairedTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Interactive);
	pairedTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Interactive);
	pairedTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
	pairedTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Interactive);
	pairedTable_->setColumnWidth(0, 180);
	pairedTable_->setColumnWidth(1, 165);
	pairedTable_->setColumnWidth(3, 145);
	pairedTable_->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(pairedTable_, &QWidget::customContextMenuRequested, this, &SettingsDialog::onPairedTableContextMenu);
	pairedLayout->addWidget(pairedTable_);

	auto *pairedBtns = new QHBoxLayout();
	testBtn_ = new QPushButton(trObs("Settings.TestConnection"), pairedGroup);
	setIpBtn_ = new QPushButton(trObs("Settings.SetStreamIp"), pairedGroup);
	wolBtn_ = new QPushButton(trObs("Settings.WakeOnLan"), pairedGroup);
	testBtn_->setAutoDefault(false);
	setIpBtn_->setAutoDefault(false);
	wolBtn_->setAutoDefault(false);
	auto *unpairHint = new QLabel(trObs("Settings.HowToUnpair"), pairedGroup);
	unpairHint->setCursor(Qt::WhatsThisCursor);
	unpairHint->setStyleSheet("QLabel { color: #9aa0a6; text-decoration: underline; padding: 0 6px; } "
				  "QLabel:hover { color: #e2e6ee; }");
	unpairHint->setToolTip(trObs("Settings.HowToUnpairTooltip"));
	connect(testBtn_, &QPushButton::clicked, this, &SettingsDialog::onTestSelectedClicked);
	connect(setIpBtn_, &QPushButton::clicked, this, &SettingsDialog::onSetStreamIpClicked);
	connect(wolBtn_, &QPushButton::clicked, this, &SettingsDialog::onWolSelectedClicked);
	connect(pairedTable_, &QTableWidget::itemSelectionChanged, this, &SettingsDialog::updateButtonStates);
	pairedBtns->addWidget(testBtn_);
	pairedBtns->addWidget(setIpBtn_);
	pairedBtns->addWidget(wolBtn_);
	pairedBtns->addStretch();
	pairedBtns->addWidget(unpairHint);
	pairedLayout->addLayout(pairedBtns);
	root->addWidget(pairedGroup);

	// 2. Discovered LAN Gaming PCs + Manual Direct IP Pair
	auto *discGroup = new QGroupBox(trObs("Settings.DiscoverGroup"), this);
	auto *discLayout = new QVBoxLayout(discGroup);

	auto *manualRow = new QHBoxLayout();
	auto *manualLbl = new QLabel(trObs("Settings.DirectIpLabel"), discGroup);
	manualRow->addWidget(manualLbl);
	manualHostEdit_ = new QLineEdit(discGroup);
	manualHostEdit_->setPlaceholderText(trObs("Settings.DirectIpPlaceholder"));
	manualHostEdit_->setToolTip(trObs("Settings.DirectIpTooltip"));
	auto *pairManualBtn = new QPushButton(trObs("Settings.PairByIp"), discGroup);
	pairManualBtn->setAutoDefault(false);
	pairManualBtn->setDefault(true);
	pairManualBtn->setToolTip(trObs("Settings.PairByIpTooltip"));
	connect(pairManualBtn, &QPushButton::clicked, this, &SettingsDialog::onPairManualClicked);
	connect(manualHostEdit_, &QLineEdit::returnPressed, this, &SettingsDialog::onPairManualClicked);
	manualRow->addWidget(manualHostEdit_, 1);
	manualRow->addWidget(pairManualBtn);
	discLayout->addLayout(manualRow);

	discoveredTable_ = new QTableWidget(0, 3, discGroup);
	discoveredTable_->setHorizontalHeaderLabels(
		{trObs("Settings.ColDiscoveredPc"), trObs("Settings.ColAddress"), trObs("Settings.ColState")});
	configureTable(discoveredTable_);
	discoveredTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Interactive);
	discoveredTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Interactive);
	discoveredTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
	discoveredTable_->setColumnWidth(0, 230);
	discoveredTable_->setColumnWidth(1, 180);
	connect(discoveredTable_, &QTableWidget::cellDoubleClicked, this, [this](int, int) {
		if (pairDiscBtn_ && pairDiscBtn_->isEnabled()) {
			onPairDiscoveredClicked();
		}
	});
	connect(discoveredTable_, &QTableWidget::itemSelectionChanged, this, &SettingsDialog::updateButtonStates);
	discLayout->addWidget(discoveredTable_);

	// Use explicit readable muted gray (OBS QSS dark themes often leave QPalette::PlaceholderText black)
	const QString mutedCss = QStringLiteral("color: #9aa0a6;");

	auto *discBtns = new QHBoxLayout();
	auto *scanBtn = new QPushButton(trObs("Settings.ScanLanNow"), discGroup);
	scanBtn->setAutoDefault(false);
	pairDiscBtn_ = new QPushButton(trObs("Settings.PairSelected"), discGroup);
	pairDiscBtn_->setAutoDefault(false);
	pairDiscBtn_->setMinimumWidth(148);
	auto *autoReloadHint = new QLabel(trObs("Settings.AutoReloadHint"), discGroup);
	autoReloadHint->setStyleSheet(mutedCss);
	connect(scanBtn, &QPushButton::clicked, this, &SettingsDialog::onScanNowClicked);
	connect(pairDiscBtn_, &QPushButton::clicked, this, &SettingsDialog::onPairDiscoveredClicked);
	discBtns->addWidget(scanBtn);
	discBtns->addWidget(pairDiscBtn_);
	discBtns->addStretch();
	discBtns->addWidget(autoReloadHint);
	discLayout->addLayout(discBtns);
	root->addWidget(discGroup);

	// 3. Client Identity & Updates
	auto *idRow = new QHBoxLayout();
	idRow->addWidget(new QLabel(trObs("Settings.ClientNameLabel"), this));
	clientNameEdit_ = new QLineEdit(QString::fromStdString(PluginConfig::instance().clientName()), this);
	connect(clientNameEdit_, &QLineEdit::editingFinished, this, &SettingsDialog::onClientNameEdited);
	idRow->addWidget(clientNameEdit_, 1);
	root->addLayout(idRow);

	auto *updateRow = new QHBoxLayout();
	autoUpdateCheck_ = new QCheckBox(trObs("Settings.AutoCheckUpdates"), this);
	autoUpdateCheck_->setChecked(PluginConfig::instance().autoCheckUpdates());
	connect(autoUpdateCheck_, &QCheckBox::toggled, this,
		[](bool checked) { PluginConfig::instance().setAutoCheckUpdates(checked); });
	updateRow->addWidget(autoUpdateCheck_);
	updateRow->addStretch();
	checkUpdatesBtn_ = new QPushButton(trObs("Settings.CheckUpdates"), this);
	checkUpdatesBtn_->setAutoDefault(false);
	connect(checkUpdatesBtn_, &QPushButton::clicked, this, &SettingsDialog::onCheckUpdatesClicked);
	updateRow->addWidget(checkUpdatesBtn_);
	root->addLayout(updateRow);

	statusBanner_ = new QLabel(" ", this);
	statusBanner_->setWordWrap(true);
	// Banner text can include host-supplied names/errors: never interpret it as rich text (HTML/UNC links).
	statusBanner_->setTextFormat(Qt::PlainText);
	statusBanner_->setMinimumHeight(statusBanner_->fontMetrics().height() + 4);
	root->addWidget(statusBanner_);

	auto *footer = new QHBoxLayout();
	auto *uidLabel = new QLabel(
		trObs("Settings.ClientIdFooter")
			.arg(QString::fromUtf8(PLUGIN_VERSION),
			     QString::fromStdString(IdentityManager::instance().uniqueId())),
		this);
	uidLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
	uidLabel->setStyleSheet(mutedCss);
	footer->addWidget(uidLabel);
	footer->addStretch();
	auto *closeBtn = new QPushButton(trObs("Settings.Close"), this);
	closeBtn->setAutoDefault(false);
	connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);
	footer->addWidget(closeBtn);
	root->addLayout(footer);

	HostDiscovery::instance().triggerImmediateScan();
	refreshTables(true);

	refreshTimer_ = new QTimer(this);
	connect(refreshTimer_, &QTimer::timeout, this, [this]() {
		if ((++scanTickCount_ % 2) == 0) {
			HostDiscovery::instance().triggerImmediateScan();
		}
		refreshTables();
	});
	refreshTimer_->start(1500);
}

SettingsDialog::~SettingsDialog() = default;

std::string SettingsDialog::selectedPairedUuid() const
{
	int row = pairedTable_->currentRow();
	if (row < 0) {
		return {};
	}
	auto *item = pairedTable_->item(row, 0);
	if (!item) {
		return {};
	}
	return item->data(Qt::UserRole).toString().toStdString();
}

void SettingsDialog::setStatusMessage(const QString &msg, int severity)
{
	if (!statusBanner_) {
		return;
	}
	if (severity == 1) {
		statusBanner_->setStyleSheet("color: #4ab274;");
	} else if (severity == 2) {
		statusBanner_->setStyleSheet("color: #e06c6c;");
	} else {
		statusBanner_->setStyleSheet("");
	}
	statusBanner_->setText(msg.isEmpty() ? " " : msg);
}

void SettingsDialog::refreshTables(bool force)
{
	auto pairedHosts = PluginConfig::instance().hosts();
	auto discovered = HostDiscovery::instance().discoveredHosts();

	// Display-only filter: hide a saved host from "Paired Gaming PCs" when the Gaming PC at its
	// expected IP explicitly reports unpaired (after clicking Unpair in Moonlight OBS Sender).
	// PluginConfig on disk stays untouched (preserves scene host_uuid on re-pair and Mythos M2).
	std::vector<PairedHost> visiblePaired;
	visiblePaired.reserve(pairedHosts.size());
	std::string pairedKey;
	for (const auto &h : pairedHosts) {
		auto live = HostDiscovery::instance().findByUuid(h.uuid);
		std::string displayIp = !h.manualAddress.empty() ? h.manualAddress : h.address;
		if (live && !live->paired && live->address == displayIp) {
			continue;
		}
		visiblePaired.push_back(h);
		pairedKey += h.uuid + "|" + h.name + "|" + displayIp + ":" + std::to_string(h.httpPort) + "|" +
			     (h.manualAddress.empty() ? "a" : (h.lockManualAddress ? "s" : "p")) + "|" +
			     h.macAddress + "|" + (live ? (live->paired ? "1" : "2") : "0") + ";";
	}

	if (force || pairedKey != lastPairedKey_ ||
	    pairedTable_->rowCount() != static_cast<int>(visiblePaired.size())) {
		lastPairedKey_ = pairedKey;
		std::string prevSelectedUuid = selectedPairedUuid();

		pairedTable_->blockSignals(true);
		pairedTable_->setRowCount(static_cast<int>(visiblePaired.size()));
		int restoreRow = -1;
		for (int i = 0; i < static_cast<int>(visiblePaired.size()); ++i) {
			const auto &h = visiblePaired[i];
			auto live = HostDiscovery::instance().findByUuid(h.uuid);

			auto *nameItem = new QTableWidgetItem(QString::fromStdString(h.name.empty() ? h.address : h.name));
			nameItem->setData(Qt::UserRole, QString::fromStdString(h.uuid));
			nameItem->setData(Qt::UserRole + 1, !live.has_value()); // true only when Offline / Waiting...

			std::string displayIp = !h.manualAddress.empty() ? h.manualAddress : h.address;
			QString addrText;
			if (!h.manualAddress.empty()) {
				addrText = trObs(h.lockManualAddress ? "Settings.AddressStrict"
								     : "Settings.AddressPinned")
						   .arg(QString::fromStdString(displayIp))
						   .arg(h.httpPort);
			} else {
				addrText = QString("%1:%2").arg(QString::fromStdString(displayIp)).arg(h.httpPort);
			}
			auto *addrItem = new QTableWidgetItem(addrText);

			QString statusStr = live ? (live->paired ? trObs("Settings.StatusOnlinePaired")
								 : trObs("Settings.StatusOnlineNeedsRepair"))
						 : trObs("Settings.StatusOfflineWaiting");
			auto *statusItem = new QTableWidgetItem(statusStr);
			auto *macItem = new QTableWidgetItem(QString::fromStdString(h.macAddress));

			pairedTable_->setItem(i, 0, nameItem);
			pairedTable_->setItem(i, 1, addrItem);
			pairedTable_->setItem(i, 2, statusItem);
			pairedTable_->setItem(i, 3, macItem);

			if (h.uuid == prevSelectedUuid) {
				restoreRow = i;
			}
		}
		if (restoreRow >= 0) {
			pairedTable_->selectRow(restoreRow);
		} else {
			pairedTable_->clearSelection();
			pairedTable_->setCurrentCell(-1, -1);
		}
		pairedTable_->blockSignals(false);
	}

	std::string discKey;
	for (const auto &d : discovered) {
		auto existing = PluginConfig::instance().findHostByUuid(d.uuid);
		bool alreadyPaired = (existing && existing->isPaired() && d.paired);
		discKey += d.uuid + "|" + d.name + "|" + d.address + ":" + std::to_string(d.httpPort) + "|" +
			   (alreadyPaired ? "1" : "0") + ";";
	}

	if (force || discKey != lastDiscoveredKey_ ||
	    discoveredTable_->rowCount() != static_cast<int>(discovered.size())) {
		lastDiscoveredKey_ = discKey;
		std::string prevDiscAddr;
		int prevDiscRow = discoveredTable_->currentRow();
		if (prevDiscRow >= 0) {
			if (auto *it = discoveredTable_->item(prevDiscRow, 0)) {
				prevDiscAddr = it->data(Qt::UserRole).toString().toStdString();
			}
		}

		discoveredTable_->blockSignals(true);
		discoveredTable_->setRowCount(static_cast<int>(discovered.size()));
		int restoreDiscRow = -1;
		for (int i = 0; i < static_cast<int>(discovered.size()); ++i) {
			const auto &d = discovered[i];
			auto existing = PluginConfig::instance().findHostByUuid(d.uuid);

			auto *nameItem = new QTableWidgetItem(QString::fromStdString(d.name));
			nameItem->setData(Qt::UserRole, QString::fromStdString(d.address));
			nameItem->setData(Qt::UserRole + 1, static_cast<int>(d.httpPort));

			bool alreadyPaired = (existing && existing->isPaired() && d.paired);
			nameItem->setData(Qt::UserRole + 2, alreadyPaired);

			auto *addrItem = new QTableWidgetItem(
				QString("%1:%2").arg(QString::fromStdString(d.address)).arg(d.httpPort));
			QString st = alreadyPaired ? trObs("Settings.AlreadyPaired") : trObs("Settings.ReadyToPair");
			auto *stateItem = new QTableWidgetItem(st);

			discoveredTable_->setItem(i, 0, nameItem);
			discoveredTable_->setItem(i, 1, addrItem);
			discoveredTable_->setItem(i, 2, stateItem);

			if (!prevDiscAddr.empty() && d.address == prevDiscAddr) {
				restoreDiscRow = i;
			}
		}
		if (restoreDiscRow >= 0) {
			discoveredTable_->selectRow(restoreDiscRow);
		} else {
			discoveredTable_->clearSelection();
			discoveredTable_->setCurrentCell(-1, -1);
		}
		discoveredTable_->blockSignals(false);
	}
	updateButtonStates();
}

void SettingsDialog::updateButtonStates()
{
	bool hasPairedSel = !selectedPairedUuid().empty();
	if (testBtn_)
		testBtn_->setEnabled(hasPairedSel);
	if (setIpBtn_)
		setIpBtn_->setEnabled(hasPairedSel);
	if (wolBtn_)
		wolBtn_->setEnabled(hasPairedSel);

	if (pairDiscBtn_) {
		int row = discoveredTable_->currentRow();
		QTableWidgetItem *item = (row >= 0) ? discoveredTable_->item(row, 0) : nullptr;
		if (!item) {
			pairDiscBtn_->setText(trObs("Settings.PairSelected"));
			pairDiscBtn_->setEnabled(false);
		} else if (item->data(Qt::UserRole + 2).toBool()) {
			pairDiscBtn_->setText(trObs("Settings.AlreadyPaired"));
			pairDiscBtn_->setEnabled(false);
		} else {
			pairDiscBtn_->setText(trObs("Settings.PairSelected"));
			pairDiscBtn_->setEnabled(true);
		}
	}
}

void SettingsDialog::runPairingFlow(const std::string &address, uint16_t httpPort, const std::string &manualAddress)
{
	PairDialog dlg(address, httpPort, manualAddress, this);
	if (dlg.exec() == QDialog::Accepted && dlg.pairingSucceeded()) {
		setStatusMessage(trObs("Settings.MsgPairedSuccess")
					 .arg(QString::fromStdString(dlg.pairResult().serverInfo.hostname.empty()
									     ? address
									     : dlg.pairResult().serverInfo.hostname)),
				 1);
		HostDiscovery::instance().triggerImmediateScan();
		refreshTables(true);
	}
}

void SettingsDialog::onPairManualClicked()
{
	std::string host;
	uint16_t port = 47989;
	if (!parseHostAndPort(manualHostEdit_->text().toStdString(), host, port)) {
		setStatusMessage(trObs("Settings.MsgInvalidHost"), 2);
		return;
	}
	runPairingFlow(host, port, host);
}

void SettingsDialog::onPairDiscoveredClicked()
{
	int row = discoveredTable_->currentRow();
	if (row < 0) {
		setStatusMessage(trObs("Settings.MsgSelectDiscoveredFirst"), 2);
		return;
	}
	auto *item = discoveredTable_->item(row, 0);
	if (!item || item->data(Qt::UserRole + 2).toBool()) {
		return;
	}
	std::string addr = item->data(Qt::UserRole).toString().toStdString();
	uint16_t port = static_cast<uint16_t>(item->data(Qt::UserRole + 1).toInt());
	runPairingFlow(addr, port ? port : 47989, "");
}

void SettingsDialog::onTestSelectedClicked()
{
	std::string uuid = selectedPairedUuid();
	if (uuid.empty()) {
		setStatusMessage(trObs("Settings.MsgSelectPairedFirst"), 2);
		return;
	}
	auto hostOpt = PluginConfig::instance().findHostByUuid(uuid);
	if (!hostOpt) {
		return;
	}
	PairedHost host = *hostOpt;
	std::string targetIp = !host.manualAddress.empty() ? host.manualAddress : host.address;
	setStatusMessage(
		trObs("Settings.MsgTestingConnection")
			.arg(QString::fromStdString(host.name), QString::fromStdString(targetIp)),
		0);

	QPointer<SettingsDialog> guard(this);
	std::thread([guard, host, targetIp]() {
		NvHttp http(targetIp, host.httpPort, host.httpsPort, host.serverCertPem, !host.isNvidiaServerSoftware);
		ServerInfo info;
		std::atomic<bool> cancel{false};
		NvHttpResult res = http.getServerInfo(info, false, &cancel);
		std::vector<NvApp> apps;
		bool gotApps = false;
		if (res.ok() && info.paired) {
			gotApps = http.getAppList(apps, &cancel).ok();
		}

		QString msg;
		int sev = 0;
		if (!res.ok()) {
			msg = trObs("Settings.MsgConnectionFailed")
				      .arg(QString::fromStdString(targetIp), QString::fromStdString(res.errorMessage));
			sev = 2;
		} else if (!info.paired) {
			msg = trObs("Settings.MsgOnlineNeedsRepair").arg(QString::fromStdString(info.hostname));
			sev = 2;
			HostDiscovery::instance().triggerImmediateScan();
		} else {
			msg = trObs("Settings.MsgConnectedApps")
				      .arg(QString::fromStdString(info.hostname))
				      .arg(QString::fromStdString(targetIp))
				      .arg(gotApps ? static_cast<int>(apps.size()) : 0);
			sev = 1;
		}
		if (!guard) {
			return;
		}
		QMetaObject::invokeMethod(
			guard.data(),
			[guard, msg, sev]() {
				if (guard) {
					guard->setStatusMessage(msg, sev);
				}
			},
			Qt::QueuedConnection);
	}).detach();
}

void SettingsDialog::onSetStreamIpClicked()
{
	std::string uuid = selectedPairedUuid();
	if (uuid.empty()) {
		setStatusMessage(trObs("Settings.MsgSelectPairedFirst"), 2);
		return;
	}
	auto hostOpt = PluginConfig::instance().findHostByUuid(uuid);
	if (!hostOpt) {
		return;
	}
	const PairedHost host = *hostOpt;
	const QString hostDisplayName = QString::fromStdString(host.name.empty() ? host.address : host.name);
	const QString autoLabel = trObs("Settings.StreamIpAuto");

	QDialog dlg(this);
	dlg.setWindowTitle(trObs("Settings.StreamIpTitle"));
	dlg.setMinimumWidth(460);

	auto *lay = new QVBoxLayout(&dlg);
	lay->setSpacing(10);
	lay->setContentsMargins(16, 14, 16, 14);

	auto *promptLbl = new QLabel(trObs("Settings.StreamIpPrompt").arg(hostDisplayName), &dlg);
	promptLbl->setTextFormat(Qt::PlainText);
	promptLbl->setWordWrap(true);
	lay->addWidget(promptLbl);

	auto *combo = new QComboBox(&dlg);
	combo->setEditable(true);
	combo->setInsertPolicy(QComboBox::NoInsert);
	combo->addItem(autoLabel, QString());

	std::vector<std::string> knownIps;
	auto addKnownIp = [&](const std::string &ip) {
		if (ip.empty()) {
			return;
		}
		if (std::find(knownIps.begin(), knownIps.end(), ip) == knownIps.end()) {
			knownIps.push_back(ip);
			combo->addItem(QString::fromStdString(ip), QString::fromStdString(ip));
		}
	};
	if (!host.manualAddress.empty()) {
		addKnownIp(host.manualAddress);
	}
	if (auto live = HostDiscovery::instance().findByUuid(host.uuid)) {
		for (const auto &ip : live->addresses) {
			addKnownIp(ip);
		}
		addKnownIp(live->address);
	}
	addKnownIp(host.address);

	if (host.manualAddress.empty()) {
		combo->setCurrentIndex(0);
	} else {
		int idx = combo->findData(QString::fromStdString(host.manualAddress));
		if (idx >= 0) {
			combo->setCurrentIndex(idx);
		} else {
			combo->setEditText(QString::fromStdString(host.manualAddress));
		}
	}
	lay->addWidget(combo);

	auto *strictChk = new QCheckBox(trObs("Settings.StreamIpStrict"), &dlg);
	strictChk->setChecked(host.manualAddress.empty() ? true : host.lockManualAddress);
	strictChk->setEnabled(!host.manualAddress.empty());
	lay->addWidget(strictChk);

	auto syncStrictEnabled = [strictChk, autoLabel](const QString &txt) {
		const QString trimmed = txt.trimmed();
		const bool isAuto = trimmed.isEmpty() || trimmed == autoLabel;
		strictChk->setEnabled(!isAuto);
	};
	connect(combo, &QComboBox::currentTextChanged, &dlg, syncStrictEnabled);

	auto *hintLbl = new QLabel(trObs("Settings.StreamIpHint"), &dlg);
	hintLbl->setWordWrap(true);
	hintLbl->setStyleSheet("color: #9aa0a6;");
	lay->addWidget(hintLbl);

	auto *btnRow = new QHBoxLayout();
	btnRow->addStretch();
	auto *cancelBtn = new QPushButton(trObs("Pair.Cancel"), &dlg);
	auto *saveBtn = new QPushButton(trObs("Settings.StreamIpSave"), &dlg);
	saveBtn->setDefault(true);
	connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
	connect(saveBtn, &QPushButton::clicked, &dlg, &QDialog::accept);
	btnRow->addWidget(cancelBtn);
	btnRow->addWidget(saveBtn);
	lay->addLayout(btnRow);

	if (dlg.exec() != QDialog::Accepted) {
		return;
	}

	const QString rawText = combo->currentText().trimmed();
	if (rawText.isEmpty() || rawText == autoLabel) {
		PluginConfig::instance().setHostStreamAddress(host.uuid, "", 0, false);
		HostDiscovery::instance().triggerImmediateScan();
		refreshTables(true);
		setStatusMessage(trObs("Settings.MsgStreamIpAuto").arg(hostDisplayName), 1);
		return;
	}

	std::string parsedHost;
	uint16_t parsedPort = host.httpPort ? host.httpPort : 47989;
	bool explicitPort = false;
	if (!parseHostAndPort(rawText.toStdString(), parsedHost, parsedPort, &explicitPort)) {
		setStatusMessage(trObs("Settings.MsgInvalidHost"), 2);
		return;
	}

	PluginConfig::instance().setHostStreamAddress(host.uuid, parsedHost, explicitPort ? parsedPort : 0,
						      strictChk->isChecked());
	HostDiscovery::instance().triggerImmediateScan();
	refreshTables(true);
	setStatusMessage(trObs("Settings.MsgStreamIpSaved").arg(hostDisplayName, QString::fromStdString(parsedHost)),
			 1);
}

void SettingsDialog::onWolSelectedClicked()
{
	std::string uuid = selectedPairedUuid();
	if (uuid.empty()) {
		setStatusMessage(trObs("Settings.MsgSelectPairedFirst"), 2);
		return;
	}
	auto hostOpt = PluginConfig::instance().findHostByUuid(uuid);
	if (!hostOpt || hostOpt->macAddress.empty()) {
		setStatusMessage(trObs("Settings.MsgNoMac"), 2);
		return;
	}
	bool ok = HostDiscovery::sendWakeOnLan(hostOpt->macAddress, hostOpt->address, hostOpt->httpPort);
	setStatusMessage(ok ? trObs("Settings.MsgWolSent")
				      .arg(QString::fromStdString(hostOpt->name),
					   QString::fromStdString(hostOpt->macAddress))
			    : trObs("Settings.MsgWolFailed"),
			 ok ? 1 : 2);
}

void SettingsDialog::onPairedTableContextMenu(const QPoint &pos)
{
	auto *item = pairedTable_->itemAt(pos);
	if (!item) {
		return;
	}
	int row = item->row();
	pairedTable_->selectRow(row);
	auto *nameItem = pairedTable_->item(row, 0);
	if (!nameItem) {
		return;
	}
	std::string uuid = nameItem->data(Qt::UserRole).toString().toStdString();
	if (uuid.empty()) {
		return;
	}
	const bool isOffline = nameItem->data(Qt::UserRole + 1).toBool();

	QMenu menu(this);
	QAction *setIpAct = menu.addAction(trObs("Settings.SetStreamIp"));
	QAction *forgetAct = nullptr;
	if (isOffline) {
		// Only offer Forget on permanently offline / retired PCs; online unpairing lives on the Gaming PC
		menu.addSeparator();
		forgetAct = menu.addAction(trObs("Settings.ForgetOfflineAction"));
	}
	QAction *chosen = menu.exec(pairedTable_->viewport()->mapToGlobal(pos));
	if (!chosen) {
		return;
	}
	if (chosen == setIpAct) {
		onSetStreamIpClicked();
		return;
	}
	if (chosen != forgetAct) {
		return;
	}

	auto hostOpt = PluginConfig::instance().findHostByUuid(uuid);
	QString name = hostOpt ? QString::fromStdString(hostOpt->name.empty() ? hostOpt->address : hostOpt->name)
			       : trObs("Settings.ForgetOfflineDefaultName");
	QMessageBox confirmBox(this);
	confirmBox.setIcon(QMessageBox::Question);
	confirmBox.setWindowTitle(trObs("Settings.ForgetOfflineTitle"));
	confirmBox.setTextFormat(Qt::PlainText);
	confirmBox.setText(trObs("Settings.ForgetOfflinePrompt").arg(name));
	confirmBox.setStandardButtons(QMessageBox::Yes | QMessageBox::No);
	confirmBox.setDefaultButton(QMessageBox::No);
	if (confirmBox.exec() != QMessageBox::Yes) {
		return;
	}
	PluginConfig::instance().removeHost(uuid);
	setStatusMessage(trObs("Settings.MsgForgotOffline").arg(name), 0);
	refreshTables(true);
}

void SettingsDialog::onScanNowClicked()
{
	HostDiscovery::instance().triggerImmediateScan();
	setStatusMessage(trObs("Settings.MsgScanning"), 0);
}

void SettingsDialog::onClientNameEdited()
{
	PluginConfig::instance().setClientName(clientNameEdit_->text().toStdString());
}

void SettingsDialog::onCheckUpdatesClicked()
{
	if (!checkUpdatesBtn_ || !checkUpdatesBtn_->isEnabled()) {
		return;
	}
	checkUpdatesBtn_->setEnabled(false);
	checkUpdatesBtn_->setText(trObs("Settings.CheckingUpdates"));
	setStatusMessage(trObs("Settings.MsgCheckingUpdates"), 0);

	QPointer<SettingsDialog> guard(this);
	std::thread([guard]() {
		UpdateCheckResult res = UpdateChecker::checkForUpdates(PLUGIN_VERSION);
		if (!guard) {
			return;
		}
		QMetaObject::invokeMethod(
			guard.data(),
			[guard, res]() {
				if (!guard) {
					return;
				}
				if (guard->checkUpdatesBtn_) {
					guard->checkUpdatesBtn_->setEnabled(true);
					guard->checkUpdatesBtn_->setText(trObs("Settings.CheckUpdates"));
				}
				if (res.status == UpdateCheckStatus::UpdateAvailable) {
					guard->setStatusMessage(
						trObs("Settings.MsgUpdateAvailable")
							.arg(QString::fromStdString(res.latest.version),
							     QString::fromUtf8(PLUGIN_VERSION)),
						1);
					UpdateDialog dlg(PLUGIN_VERSION, res.latest, false, guard.data());
					dlg.exec();
				} else if (res.status == UpdateCheckStatus::UpToDate) {
					guard->setStatusMessage(
						trObs("Settings.MsgUpToDate").arg(QString::fromUtf8(PLUGIN_VERSION)),
						1);
				} else {
					guard->setStatusMessage(
						trObs("Settings.MsgUpdateFailed")
							.arg(QString::fromStdString(res.errorMessage)),
						2);
				}
			},
			Qt::QueuedConnection);
	}).detach();
}

} // namespace moonlight_obs
