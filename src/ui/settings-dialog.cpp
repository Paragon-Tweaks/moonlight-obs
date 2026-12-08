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
#include <QMenu>
#include <QMessageBox>
#include <QMetaObject>
#include <QPalette>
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
	setWindowTitle("Moonlight OBS Settings");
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
	auto *pairedGroup = new QGroupBox("Paired Gaming PCs", this);
	auto *pairedLayout = new QVBoxLayout(pairedGroup);

	pairedTable_ = new QTableWidget(0, 4, pairedGroup);
	pairedTable_->setHorizontalHeaderLabels({"Name", "Address", "Status", "MAC"});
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
	testBtn_ = new QPushButton("Test Connection", pairedGroup);
	wolBtn_ = new QPushButton("Wake-on-LAN", pairedGroup);
	testBtn_->setAutoDefault(false);
	wolBtn_->setAutoDefault(false);
	auto *unpairHint = new QLabel("How to unpair?", pairedGroup);
	unpairHint->setCursor(Qt::WhatsThisCursor);
	unpairHint->setStyleSheet("QLabel { color: #9aa0a6; text-decoration: underline; padding: 0 6px; } "
				  "QLabel:hover { color: #e2e6ee; }");
	unpairHint->setToolTip(
		"Unpairing is done on your Gaming PC.\n\n"
		"Open Moonlight OBS Sender on your Gaming PC, select this Streaming PC under "
		"Paired Streaming PCs, and click Unpair. OBS will automatically move it out of this list.");
	connect(testBtn_, &QPushButton::clicked, this, &SettingsDialog::onTestSelectedClicked);
	connect(wolBtn_, &QPushButton::clicked, this, &SettingsDialog::onWolSelectedClicked);
	connect(pairedTable_, &QTableWidget::itemSelectionChanged, this, &SettingsDialog::updateButtonStates);
	pairedBtns->addWidget(testBtn_);
	pairedBtns->addWidget(wolBtn_);
	pairedBtns->addStretch();
	pairedBtns->addWidget(unpairHint);
	pairedLayout->addLayout(pairedBtns);
	root->addWidget(pairedGroup);

	// 2. Discovered LAN Gaming PCs + Manual Direct IP Pair
	auto *discGroup = new QGroupBox("Discover && Pair New Gaming PC (Sunshine / Apollo)", this);
	auto *discLayout = new QVBoxLayout(discGroup);

	auto *manualRow = new QHBoxLayout();
	auto *manualLbl = new QLabel("Direct IP / Hostname:", discGroup);
	manualRow->addWidget(manualLbl);
	manualHostEdit_ = new QLineEdit(discGroup);
	manualHostEdit_->setPlaceholderText("e.g. 192.168.1.50 (works across different subnets)");
	manualHostEdit_->setToolTip(
		"Enter the Gaming PC's LAN IP (shown at the top of Moonlight OBS Sender). "
		"Works even if your PCs are on different subnets or VLANs where automatic LAN discovery cannot reach.");
	auto *pairManualBtn = new QPushButton("Pair by IP...", discGroup);
	pairManualBtn->setAutoDefault(false);
	pairManualBtn->setDefault(true);
	pairManualBtn->setToolTip("Pair directly with a Gaming PC by IP address (works across subnets).");
	connect(pairManualBtn, &QPushButton::clicked, this, &SettingsDialog::onPairManualClicked);
	connect(manualHostEdit_, &QLineEdit::returnPressed, this, &SettingsDialog::onPairManualClicked);
	manualRow->addWidget(manualHostEdit_, 1);
	manualRow->addWidget(pairManualBtn);
	discLayout->addLayout(manualRow);

	discoveredTable_ = new QTableWidget(0, 3, discGroup);
	discoveredTable_->setHorizontalHeaderLabels({"Discovered Gaming PC", "Address", "State"});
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
	auto *scanBtn = new QPushButton("Scan LAN Now", discGroup);
	scanBtn->setAutoDefault(false);
	pairDiscBtn_ = new QPushButton("Pair Selected...", discGroup);
	pairDiscBtn_->setAutoDefault(false);
	pairDiscBtn_->setMinimumWidth(148);
	auto *autoReloadHint = new QLabel("Auto-reloads every few seconds", discGroup);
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
		QString("v%1  |  Paragon Tweaks  |  Client ID: %2")
			.arg(QString::fromUtf8(PLUGIN_VERSION),
			     QString::fromStdString(IdentityManager::instance().uniqueId())),
		this);
	uidLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
	uidLabel->setStyleSheet(mutedCss);
	footer->addWidget(uidLabel);
	footer->addStretch();
	auto *closeBtn = new QPushButton("Close", this);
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
			auto *addrItem = new QTableWidgetItem(
				QString("%1:%2").arg(QString::fromStdString(displayIp)).arg(h.httpPort));

			QString statusStr = live ? (live->paired ? "Online (Paired)" : "Online (Needs Re-pair)")
						 : "Offline / Waiting...";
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
			QString st = alreadyPaired ? "Already Paired" : "Ready to Pair";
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
	if (wolBtn_)
		wolBtn_->setEnabled(hasPairedSel);

	if (pairDiscBtn_) {
		int row = discoveredTable_->currentRow();
		QTableWidgetItem *item = (row >= 0) ? discoveredTable_->item(row, 0) : nullptr;
		if (!item) {
			pairDiscBtn_->setText("Pair Selected...");
			pairDiscBtn_->setEnabled(false);
		} else if (item->data(Qt::UserRole + 2).toBool()) {
			pairDiscBtn_->setText("Already Paired");
			pairDiscBtn_->setEnabled(false);
		} else {
			pairDiscBtn_->setText("Pair Selected...");
			pairDiscBtn_->setEnabled(true);
		}
	}
}

void SettingsDialog::runPairingFlow(const std::string &address, uint16_t httpPort, const std::string &manualAddress)
{
	PairDialog dlg(address, httpPort, manualAddress, this);
	if (dlg.exec() == QDialog::Accepted && dlg.pairingSucceeded()) {
		setStatusMessage(QString("Successfully paired with %1!")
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
		setStatusMessage("Enter a valid Gaming PC IP or hostname (e.g. 192.168.1.50).", 2);
		return;
	}
	runPairingFlow(host, port, host);
}

void SettingsDialog::onPairDiscoveredClicked()
{
	int row = discoveredTable_->currentRow();
	if (row < 0) {
		setStatusMessage("Select a discovered Gaming PC first, or enter an IP address above.", 2);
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
		setStatusMessage("Select a paired Gaming PC first.", 2);
		return;
	}
	auto hostOpt = PluginConfig::instance().findHostByUuid(uuid);
	if (!hostOpt) {
		return;
	}
	PairedHost host = *hostOpt;
	std::string targetIp = !host.manualAddress.empty() ? host.manualAddress : host.address;
	setStatusMessage(
		QString("Testing connection to %1 (%2)...").arg(QString::fromStdString(host.name), QString::fromStdString(targetIp)),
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
			msg = QString("Connection failed to %1: %2")
				      .arg(QString::fromStdString(targetIp), QString::fromStdString(res.errorMessage));
			sev = 2;
		} else if (!info.paired) {
			msg = QString("%1 is online, but needs to be re-paired. Select it below or click Pair by IP to pair again.")
				      .arg(QString::fromStdString(info.hostname));
			sev = 2;
			HostDiscovery::instance().triggerImmediateScan();
		} else {
			msg = QString("Connected to %1 (%2). Found %3 app(s) ready to stream.")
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

void SettingsDialog::onWolSelectedClicked()
{
	std::string uuid = selectedPairedUuid();
	if (uuid.empty()) {
		setStatusMessage("Select a paired Gaming PC first.", 2);
		return;
	}
	auto hostOpt = PluginConfig::instance().findHostByUuid(uuid);
	if (!hostOpt || hostOpt->macAddress.empty()) {
		setStatusMessage("No MAC address stored for this Gaming PC.", 2);
		return;
	}
	bool ok = HostDiscovery::sendWakeOnLan(hostOpt->macAddress, hostOpt->address, hostOpt->httpPort);
	setStatusMessage(ok ? QString("Wake-on-LAN magic packet sent to %1 (%2).")
				      .arg(QString::fromStdString(hostOpt->name),
					   QString::fromStdString(hostOpt->macAddress))
			    : "Failed to send Wake-on-LAN packet.",
			 ok ? 1 : 2);
}

void SettingsDialog::onPairedTableContextMenu(const QPoint &pos)
{
	auto *item = pairedTable_->itemAt(pos);
	if (!item) {
		return;
	}
	int row = item->row();
	auto *nameItem = pairedTable_->item(row, 0);
	if (!nameItem || !nameItem->data(Qt::UserRole + 1).toBool()) {
		return; // Only offer Forget on permanently offline / retired PCs; online unpairing lives on the Gaming PC
	}
	std::string uuid = nameItem->data(Qt::UserRole).toString().toStdString();
	if (uuid.empty()) {
		return;
	}

	QMenu menu(this);
	QAction *forgetAct = menu.addAction("Forget Offline PC...");
	if (menu.exec(pairedTable_->viewport()->mapToGlobal(pos)) != forgetAct) {
		return;
	}

	auto hostOpt = PluginConfig::instance().findHostByUuid(uuid);
	QString name = hostOpt ? QString::fromStdString(hostOpt->name.empty() ? hostOpt->address : hostOpt->name)
			       : "this Gaming PC";
	QMessageBox confirmBox(this);
	confirmBox.setIcon(QMessageBox::Question);
	confirmBox.setWindowTitle("Forget Offline Gaming PC");
	confirmBox.setTextFormat(Qt::PlainText);
	confirmBox.setText(QString("Forget offline PC \"%1\" from OBS? If it comes back online later, you can pair it again anytime.")
				   .arg(name));
	confirmBox.setStandardButtons(QMessageBox::Yes | QMessageBox::No);
	confirmBox.setDefaultButton(QMessageBox::No);
	if (confirmBox.exec() != QMessageBox::Yes) {
		return;
	}
	PluginConfig::instance().removeHost(uuid);
	setStatusMessage(QString("Forgot offline PC %1.").arg(name), 0);
	refreshTables(true);
}

void SettingsDialog::onScanNowClicked()
{
	HostDiscovery::instance().triggerImmediateScan();
	setStatusMessage("Scanning your local network for Gaming PCs...", 0);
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
	setStatusMessage("Checking GitHub Releases for updates...", 0);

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
					guard->setStatusMessage(
						QString("Update available: v%1 (installed: v%2).")
							.arg(QString::fromStdString(res.latest.version),
							     QString::fromUtf8(PLUGIN_VERSION)),
						1);
					UpdateDialog dlg(PLUGIN_VERSION, res.latest, false, guard.data());
					dlg.exec();
				} else if (res.status == UpdateCheckStatus::UpToDate) {
					guard->setStatusMessage(
						QString("You're up to date! Moonlight OBS v%1 is the latest release.")
							.arg(QString::fromUtf8(PLUGIN_VERSION)),
						1);
				} else {
					guard->setStatusMessage(
						QString("Update check failed: %1")
							.arg(QString::fromStdString(res.errorMessage)),
						2);
				}
			},
			Qt::QueuedConnection);
	}).detach();
}

} // namespace moonlight_obs
