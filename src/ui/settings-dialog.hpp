/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 moonlight-obs contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#pragma once

#include <QDialog>
#include <cstdint>
#include <string>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPoint;
class QPushButton;
class QTableWidget;
class QTimer;

namespace moonlight_obs {

class SettingsDialog : public QDialog {
	Q_OBJECT

public:
	explicit SettingsDialog(QWidget *parent = nullptr);
	~SettingsDialog() override;

private:
	void refreshTables(bool force = false);
	void updateButtonStates();
	void onPairManualClicked();
	void onPairDiscoveredClicked();
	void onTestSelectedClicked();
	void onSetStreamIpClicked();
	void onWolSelectedClicked();
	void onPairedTableContextMenu(const QPoint &pos);
	void onScanNowClicked();
	void onClientNameEdited();
	void onCheckUpdatesClicked();

	void runPairingFlow(const std::string &address, uint16_t httpPort, const std::string &manualAddress);
	void setStatusMessage(const QString &msg, int severity = 0); // 0=neutral, 1=success, 2=error
	std::string selectedPairedUuid() const;

	QTableWidget *pairedTable_ = nullptr;
	QTableWidget *discoveredTable_ = nullptr;
	QPushButton *testBtn_ = nullptr;
	QPushButton *setIpBtn_ = nullptr;
	QPushButton *wolBtn_ = nullptr;
	QPushButton *pairDiscBtn_ = nullptr;
	QPushButton *checkUpdatesBtn_ = nullptr;
	QCheckBox *autoUpdateCheck_ = nullptr;
	QLineEdit *manualHostEdit_ = nullptr;
	QLineEdit *clientNameEdit_ = nullptr;
	QLabel *statusBanner_ = nullptr;
	QTimer *refreshTimer_ = nullptr;
	int scanTickCount_ = 0;
	std::string lastPairedKey_;
	std::string lastDiscoveredKey_;
};

} // namespace moonlight_obs
