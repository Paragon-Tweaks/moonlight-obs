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

#include <QCheckBox>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMetaObject>
#include <QPointer>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <atomic>
#include <thread>

namespace moonlight_obs {

namespace {

bool parseHostAndPort(const std::string &input, std::string &outHost, uint16_t &outPort)
{
	std::string s = input;
	while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
		s.erase(s.begin());
	while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
		s.pop_back();
	if (s.empty()) {
		return false;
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
				if (p > 0 && p <= 65535)
					outPort = static_cast<uint16_t>(p);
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
			if (p > 0 && p <= 65535)
				outPort = static_cast<uint16_t>(p);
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
	setWindowTitle("Moonlight OBS Settings — Host Management");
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

	// 1. Paired Hosts Group
	auto *pairedGroup = new QGroupBox("Paired Host PCs", this);
	auto *pairedLayout = new QVBoxLayout(pairedGroup);

	pairedTable_ = new QTableWidget(0, 4, pairedGroup);
	pairedTable_->setHorizontalHeaderLabels({"Name", "Address", "LAN Status", "MAC"});
	configureTable(pairedTable_);
	pairedTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Interactive);
	pairedTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Interactive);
	pairedTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
	pairedTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Interactive);
	pairedTable_->setColumnWidth(0, 180);
	pairedTable_->setColumnWidth(1, 165);
	pairedTable_->setColumnWidth(3, 145);
	pairedLayout->addWidget(pairedTable_);

	auto *pairedBtns = new QHBoxLayout();
	testBtn_ = new QPushButton("Test Connection", pairedGroup);
	wolBtn_ = new QPushButton("Wake-on-LAN", pairedGroup);
	removeBtn_ = new QPushButton("Unpair / Remove", pairedGroup);
	connect(testBtn_, &QPushButton::clicked, this, &SettingsDialog::onTestSelectedClicked);
	connect(wolBtn_, &QPushButton::clicked, this, &SettingsDialog::onWolSelectedClicked);
	connect(removeBtn_, &QPushButton::clicked, this, &SettingsDialog::onRemoveSelectedClicked);
	connect(pairedTable_, &QTableWidget::itemSelectionChanged, this, &SettingsDialog::updateButtonStates);
	pairedBtns->addWidget(testBtn_);
	pairedBtns->addWidget(wolBtn_);
	pairedBtns->addStretch();
	pairedBtns->addWidget(removeBtn_);
	pairedLayout->addLayout(pairedBtns);
	root->addWidget(pairedGroup);

	// 2. Discovered LAN Hosts + Manual IP Pair
	auto *discGroup = new QGroupBox("Discover && Pair New Host PC (Sunshine / Apollo)", this);
	auto *discLayout = new QVBoxLayout(discGroup);

	auto *manualRow = new QHBoxLayout();
	manualRow->addWidget(new QLabel("Host IP / Hostname:", discGroup));
	manualHostEdit_ = new QLineEdit(discGroup);
	manualHostEdit_->setPlaceholderText("e.g. 192.168.1.50 or 192.168.1.50:47989");
	auto *pairManualBtn = new QPushButton("Pair by IP...", discGroup);
	connect(pairManualBtn, &QPushButton::clicked, this, &SettingsDialog::onPairManualClicked);
	connect(manualHostEdit_, &QLineEdit::returnPressed, this, &SettingsDialog::onPairManualClicked);
	manualRow->addWidget(manualHostEdit_, 1);
	manualRow->addWidget(pairManualBtn);
	discLayout->addLayout(manualRow);

	discoveredTable_ = new QTableWidget(0, 3, discGroup);
	discoveredTable_->setHorizontalHeaderLabels({"Discovered PC (mDNS)", "Address", "State"});
	configureTable(discoveredTable_);
	discoveredTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Interactive);
	discoveredTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Interactive);
	discoveredTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
	discoveredTable_->setColumnWidth(0, 220);
	discoveredTable_->setColumnWidth(1, 180);
	connect(discoveredTable_, &QTableWidget::cellDoubleClicked, this, [this](int, int) {
		if (pairDiscBtn_ && pairDiscBtn_->isEnabled()) {
			onPairDiscoveredClicked();
		}
	});
	connect(discoveredTable_, &QTableWidget::itemSelectionChanged, this, &SettingsDialog::updateButtonStates);
	discLayout->addWidget(discoveredTable_);

	auto *discBtns = new QHBoxLayout();
	auto *scanBtn = new QPushButton("Scan LAN Now", discGroup);
	pairDiscBtn_ = new QPushButton("Pair Selected Discovered Host...", discGroup);
	connect(scanBtn, &QPushButton::clicked, this, &SettingsDialog::onScanNowClicked);
	connect(pairDiscBtn_, &QPushButton::clicked, this, &SettingsDialog::onPairDiscoveredClicked);
	discBtns->addWidget(scanBtn);
	discBtns->addWidget(pairDiscBtn_);
	discBtns->addStretch();
	discLayout->addLayout(discBtns);
	root->addWidget(discGroup);

	// 3. Client Identity & Updates
	auto *idRow = new QHBoxLayout();
	idRow->addWidget(new QLabel("Client Name:", this));
	clientNameEdit_ = new QLineEdit(QString::fromStdString(PluginConfig::instance().clientName()), this);
	connect(clientNameEdit_, &QLineEdit::editingFinished, this, &SettingsDialog::onClientNameEdited);
	idRow->addWidget(clientNameEdit_, 1);
	root->addLayout(idRow);

	auto *updateRow = new QHBoxLayout();
	autoUpdateCheck_ = new QCheckBox("Check for updates on OBS startup", this);
	autoUpdateCheck_->setChecked(PluginConfig::instance().autoCheckUpdates());
	connect(autoUpdateCheck_, &QCheckBox::toggled, this,
		[](bool checked) { PluginConfig::instance().setAutoCheckUpdates(checked); });
	updateRow->addWidget(autoUpdateCheck_);
	updateRow->addStretch();
	checkUpdatesBtn_ = new QPushButton("Check for Updates", this);
	connect(checkUpdatesBtn_, &QPushButton::clicked, this, &SettingsDialog::onCheckUpdatesClicked);
	updateRow->addWidget(checkUpdatesBtn_);
	root->addLayout(updateRow);

	statusBanner_ = new QLabel("", this);
	statusBanner_->setWordWrap(true);
	root->addWidget(statusBanner_);

	auto *footer = new QHBoxLayout();
	auto *uidLabel = new QLabel(
		QString("v%1  •  Paragon Tweaks  •  Client ID: %2")
			.arg(QString::fromUtf8(PLUGIN_VERSION),
			     QString::fromStdString(IdentityManager::instance().uniqueId())),
		this);
	uidLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
	uidLabel->setStyleSheet("color: #9aa0a6;");
	footer->addWidget(uidLabel);
	footer->addStretch();
	auto *closeBtn = new QPushButton("Close", this);
	connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);
	footer->addWidget(closeBtn);
	root->addLayout(footer);

	HostDiscovery::instance().triggerImmediateScan();
	refreshTables();

	refreshTimer_ = new QTimer(this);
	connect(refreshTimer_, &QTimer::timeout, this, &SettingsDialog::refreshTables);
	refreshTimer_->start(2000);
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

void SettingsDialog::refreshTables()
{
	std::string prevSelectedUuid = selectedPairedUuid();

	auto pairedHosts = PluginConfig::instance().hosts();
	auto discovered = HostDiscovery::instance().discoveredHosts();

	pairedTable_->setRowCount(static_cast<int>(pairedHosts.size()));
	int restoreRow = -1;
	for (int i = 0; i < static_cast<int>(pairedHosts.size()); ++i) {
		const auto &h = pairedHosts[i];
		auto live = HostDiscovery::instance().findByUuid(h.uuid);

		auto *nameItem = new QTableWidgetItem(QString::fromStdString(h.name.empty() ? h.address : h.name));
		nameItem->setData(Qt::UserRole, QString::fromStdString(h.uuid));

		std::string displayIp = !h.manualAddress.empty() ? h.manualAddress : h.address;
		auto *addrItem = new QTableWidgetItem(
			QString("%1:%2").arg(QString::fromStdString(displayIp)).arg(h.httpPort));

		QString statusStr = live ? (live->paired ? "Online (Paired)" : "Online (Needs Re-pair)") : "Not seen on mDNS";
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
	}

	int prevDiscRow = discoveredTable_->currentRow();
	discoveredTable_->setRowCount(static_cast<int>(discovered.size()));
	for (int i = 0; i < static_cast<int>(discovered.size()); ++i) {
		const auto &d = discovered[i];
		auto existing = PluginConfig::instance().findHostByUuid(d.uuid);

		auto *nameItem = new QTableWidgetItem(QString::fromStdString(d.name));
		nameItem->setData(Qt::UserRole, QString::fromStdString(d.address));
		nameItem->setData(Qt::UserRole + 1, static_cast<int>(d.httpPort));

		bool alreadyPaired = (existing && existing->isPaired() && d.paired);
		bool needsRepair = (existing && existing->isPaired() && !d.paired);
		nameItem->setData(Qt::UserRole + 2, alreadyPaired);
		nameItem->setData(Qt::UserRole + 3, needsRepair);

		auto *addrItem = new QTableWidgetItem(
			QString("%1:%2").arg(QString::fromStdString(d.address)).arg(d.httpPort));
		QString st = alreadyPaired ? "Already Paired" : (needsRepair ? "Needs Re-pair" : "Ready to Pair");
		auto *stateItem = new QTableWidgetItem(st);

		discoveredTable_->setItem(i, 0, nameItem);
		discoveredTable_->setItem(i, 1, addrItem);
		discoveredTable_->setItem(i, 2, stateItem);
	}
	if (prevDiscRow >= 0 && prevDiscRow < discoveredTable_->rowCount()) {
		discoveredTable_->selectRow(prevDiscRow);
	}
	updateButtonStates();
}

void SettingsDialog::updateButtonStates()
{
	bool hasPairedSel = !selectedPairedUuid().empty();
	if (testBtn_)
		testBtn_->setEnabled(hasPairedSel);
	if (wolBtn_)
		wolBtn_->setEnabled(hasPairedSel);
	if (removeBtn_)
		removeBtn_->setEnabled(hasPairedSel);

	if (pairDiscBtn_) {
		int row = discoveredTable_->currentRow();
		QTableWidgetItem *item = (row >= 0) ? discoveredTable_->item(row, 0) : nullptr;
		if (!item) {
			pairDiscBtn_->setText("Pair Selected Discovered Host...");
			pairDiscBtn_->setEnabled(false);
		} else if (item->data(Qt::UserRole + 2).toBool()) {
			pairDiscBtn_->setText("Already Paired");
			pairDiscBtn_->setEnabled(false);
		} else if (item->data(Qt::UserRole + 3).toBool()) {
			pairDiscBtn_->setText("Re-pair Selected Host...");
			pairDiscBtn_->setEnabled(true);
		} else {
			pairDiscBtn_->setText("Pair Selected Discovered Host...");
			pairDiscBtn_->setEnabled(true);
		}
	}
}

void SettingsDialog::runPairingFlow(const std::string &address, uint16_t httpPort, const std::string &manualAddress)
{
	PairDialog dlg(address, httpPort, manualAddress, this);
	if (dlg.exec() == QDialog::Accepted && dlg.pairingSucceeded()) {
		statusBanner_->setText(
			QString("Successfully paired with %1!")
				.arg(QString::fromStdString(dlg.pairResult().serverInfo.hostname.empty()
								    ? address
								    : dlg.pairResult().serverInfo.hostname)));
		HostDiscovery::instance().triggerImmediateScan();
		refreshTables();
	}
}

void SettingsDialog::onPairManualClicked()
{
	std::string host;
	uint16_t port = 47989;
	if (!parseHostAndPort(manualHostEdit_->text().toStdString(), host, port)) {
		statusBanner_->setText("Enter a valid host IP or hostname (e.g. 192.168.1.50).");
		return;
	}
	runPairingFlow(host, port, host);
}

void SettingsDialog::onPairDiscoveredClicked()
{
	int row = discoveredTable_->currentRow();
	if (row < 0) {
		statusBanner_->setText("Select a discovered PC first, or enter an IP address above.");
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
		statusBanner_->setText("Select a paired host PC first.");
		return;
	}
	auto hostOpt = PluginConfig::instance().findHostByUuid(uuid);
	if (!hostOpt) {
		return;
	}
	PairedHost host = *hostOpt;
	std::string targetIp = !host.manualAddress.empty() ? host.manualAddress : host.address;
	statusBanner_->setText(
		QString("Testing connection to %1 (%2)...").arg(QString::fromStdString(host.name), QString::fromStdString(targetIp)));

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
		if (!res.ok()) {
			msg = QString("Connection failed to %1: %2")
				      .arg(QString::fromStdString(targetIp), QString::fromStdString(res.errorMessage));
		} else if (!info.paired) {
			msg = QString("%1 is reachable, but rejected our certificate (unpaired). Click Pair by IP to re-pair.")
				      .arg(QString::fromStdString(info.hostname));
		} else {
			msg = QString("OK! Connected to %1 (%2) — %3 app(s) available, HTTPS port %4, codecs mask 0x%5.")
				      .arg(QString::fromStdString(info.hostname))
				      .arg(QString::fromStdString(targetIp))
				      .arg(gotApps ? static_cast<int>(apps.size()) : 0)
				      .arg(info.httpsPort)
				      .arg(QString::number(info.serverCodecModeSupport, 16));
		}
		if (!guard) {
			return;
		}
		QMetaObject::invokeMethod(
			guard.data(),
			[guard, msg]() {
				if (guard && guard->statusBanner_) {
					guard->statusBanner_->setText(msg);
				}
			},
			Qt::QueuedConnection);
	}).detach();
}

void SettingsDialog::onWolSelectedClicked()
{
	std::string uuid = selectedPairedUuid();
	if (uuid.empty()) {
		statusBanner_->setText("Select a paired host PC first.");
		return;
	}
	auto hostOpt = PluginConfig::instance().findHostByUuid(uuid);
	if (!hostOpt || hostOpt->macAddress.empty()) {
		statusBanner_->setText("No MAC address stored for this host.");
		return;
	}
	bool ok = HostDiscovery::sendWakeOnLan(hostOpt->macAddress, hostOpt->address, hostOpt->httpPort);
	statusBanner_->setText(ok ? QString("Wake-on-LAN magic packet sent to %1 (%2).")
					    .arg(QString::fromStdString(hostOpt->name),
						 QString::fromStdString(hostOpt->macAddress))
				  : "Failed to send Wake-on-LAN packet.");
}

void SettingsDialog::onRemoveSelectedClicked()
{
	std::string uuid = selectedPairedUuid();
	if (uuid.empty()) {
		return;
	}
	PluginConfig::instance().removeHost(uuid);
	statusBanner_->setText("Removed host from paired list.");
	refreshTables();
}

void SettingsDialog::onScanNowClicked()
{
	HostDiscovery::instance().triggerImmediateScan();
	statusBanner_->setText("Scanning LAN via mDNS (_nvstream._tcp.local.)...");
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
	checkUpdatesBtn_->setText("Checking...");
	statusBanner_->setText("Checking GitHub Releases for updates...");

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
					guard->checkUpdatesBtn_->setText("Check for Updates");
				}
				if (res.status == UpdateCheckStatus::UpdateAvailable) {
					if (guard->statusBanner_) {
						guard->statusBanner_->setText(
							QString("Update available: v%1 (installed: v%2).")
								.arg(QString::fromStdString(res.latest.version),
								     QString::fromUtf8(PLUGIN_VERSION)));
					}
					UpdateDialog dlg(PLUGIN_VERSION, res.latest, false, guard.data());
					dlg.exec();
				} else if (res.status == UpdateCheckStatus::UpToDate) {
					if (guard->statusBanner_) {
						guard->statusBanner_->setText(
							QString("You're up to date! Moonlight OBS v%1 is the latest release.")
								.arg(QString::fromUtf8(PLUGIN_VERSION)));
					}
				} else {
					if (guard->statusBanner_) {
						guard->statusBanner_->setText(
							QString("Update check failed: %1")
								.arg(QString::fromStdString(res.errorMessage)));
					}
				}
			},
			Qt::QueuedConnection);
	}).detach();
}

} // namespace moonlight_obs
