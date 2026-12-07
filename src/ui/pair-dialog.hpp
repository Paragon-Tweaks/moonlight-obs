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

#include "network/nv-pairing.hpp"

#include <QDialog>
#include <atomic>
#include <cstdint>
#include <string>
#include <thread>

class QLabel;
class QPushButton;

namespace moonlight_obs {

class PairDialog : public QDialog {
	Q_OBJECT

public:
	PairDialog(const std::string &hostAddress, uint16_t httpPort, const std::string &manualAddress,
		   QWidget *parent = nullptr);
	~PairDialog() override;

	bool pairingSucceeded() const { return succeeded_; }
	const PairResult &pairResult() const { return result_; }

protected:
	void reject() override;

private:
	void startPairing();
	void finishPairingOnUiThread(PairResult res);

	std::string hostAddress_;
	uint16_t httpPort_ = 47989;
	std::string manualAddress_;
	std::string pin_;

	QLabel *pinLabel_ = nullptr;
	QLabel *instructionsLabel_ = nullptr;
	QLabel *statusLabel_ = nullptr;
	QPushButton *cancelButton_ = nullptr;

	std::atomic<bool> cancelFlag_{false};
	std::thread workerThread_;
	bool succeeded_ = false;
	PairResult result_;
};

} // namespace moonlight_obs
