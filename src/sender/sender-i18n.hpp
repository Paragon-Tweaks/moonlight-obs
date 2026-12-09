/*
 * moonlight-obs - Moonlight OBS Sender Localization (14 Languages)
 * Copyright (C) 2026 Tulantro LLC (Paragon Tweaks)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#pragma once

#include <string>

namespace moonlight_sender {

enum class SenderLang {
	En = 0,
	De,
	Es,
	Fr,
	It,
	Pt,
	Pl,
	Ru,
	Uk,
	Tr,
	Ja,
	Ko,
	ZhCn,
	ZhTw,
	Count
};

enum class StrId {
	WindowTitle = 0,
	HeaderTitle,
	HeaderSubtitle,
	SvcChecking,
	SvcReady,
	SvcRunningSignIn,
	SvcStarting,
	SvcConnecting,
	SvcNotInstalled,
	SvcStopped,
	LanIpPrefix,
	Detecting,
	WifiHint,
	GpuPrefix,
	GpuOptimized,
	GpuSignInToOpt,
	GpuClickOpt,
	BtnCopyIp,
	BtnRestartSunshine,
	BtnStartSunshine,
	ChkAutoOpt,
	BtnOptimizeNow,
	BtnAdvanced,
	PairReqTitle,
	LanDevice,
	PairReqDesc,
	LblPin,
	LblStreamingPcName,
	CueStreamingPcName,
	BtnPairNow,
	BtnCancel,
	LoginTitle,
	LoginDesc,
	LblUsername,
	LblPassword,
	CueUsername,
	CuePassword,
	BtnSignIn,
	BtnResetLogin,
	NotInstalledTitle,
	NotInstalledBody,
	NotInstalledGuideWin,
	NotInstalledGuideLinux,
	StoppedTitle,
	StoppedBody,
	StoppedGuide,
	WaitingTitle,
	CheckingConn,
	WaitingBody,
	WaitingGuide,
	PairedClientsHeader,
	NoPairedClients,
	BtnUnpair,
	BtnRefresh,
	BtnOpenWebUi,
	BtnCheckUpdates,
	AdvTitle,
	AdvHeader,
	AdvDetectedGpu,
	AdvPresetLabel,
	AdvNoteHeader,
	AdvNoteBodyNvidia,
	AdvNoteBodyOther,
	AdvBtnApply,
	MsgEnterValidPin,
	MsgPairing,
	MsgReachFailed,
	MsgPairExpired,
	MsgPairExpiredNew,
	MsgPairedOk,
	MsgCancellingPair,
	MsgPairCancelled,
	MsgEnterLogin,
	MsgCheckingLogin,
	MsgSignedIn,
	MsgResetTitle,
	MsgResetConfirm,
	MsgResetting,
	MsgResetDone,
	MsgResetFailed,
	MsgAdminCancelled,
	MsgSelectClientFirst,
	MsgUnpairTitle,
	MsgUnpairConfirm,
	MsgUnpairing,
	MsgUnpaired,
	MsgRestartingSvc,
	MsgSvcRunning,
	MsgSvcRestarted,
	MsgSvcStartFailed,
	MsgCheckingUpdates,
	MsgNoLanIp,
	MsgCopiedIp,
	MsgAutoOptOn,
	MsgAutoOptOff,
	MsgOptimizing,
	MsgApplyingEncoder,
	MsgRefreshing,
	MsgNewGpuOpt,
	MsgUpdateAvailTitle,
	MsgUpdateAvailPrompt,
	MsgUpdateAvailShort,
	MsgUpToDate,
	MsgUpdateFailed,
	SvcConfiguring,
	BtnYes,
	BtnNo,
	MsgOptimizedSummary,
	PresetAutoRecommended,
	PresetAutoGeneric,
	PresetSlowest,
	PresetSlower,
	PresetSlow,
	PresetMedium,
	PresetFast,
	PresetFaster,
	PresetFastest,
	PresetQuality,
	PresetBalanced,
	PresetSpeed,
	PresetDescAutoNvenc,
	PresetDescAutoHw,
	PresetDescAutoGeneric,
	PresetDescHighQuality,
	PresetDescBalanced,
	PresetDescLowLatency,
	AdvChkStartupUpdates,
	MsgUpdatingTuning,
	UpdHeading,
	UpdSubheading,
	UpdNoNotes,
	UpdDismissHint,
	UpdBtnGitHub,
	UpdBtnSkip,
	UpdBtnClose,
	UpdBtnDownloadInstall,
	UpdBtnDownloadRelease,
	UpdDownloading,
	UpdDownloadingPct,
	UpdVerifying,
	UpdCancelling,
	UpdCancelled,
	UpdLaunching,
	UpdLaunchFailed,
	UpdSavedSettings,
	AdvNicLabel,
	AdvNicAuto,
	AdvNicHint,
	Count
};

// Detects OS UI language (or honors optional explicit override like "tr", "de", "zh-CN", "uk", "ja").
void initSenderLanguage(const std::string &overrideCode = {});
SenderLang currentSenderLanguage();
const char *currentSenderLanguageCode();

// Returns raw table pointer for a specific language (nullptr if slot is empty; used by parity tests).
const char *rawTr(SenderLang lang, StrId id);

// Returns localized UTF-8 string (always non-null; falls back to English if missing).
const char *tr(StrId id);

// Replaces %1 and optionally %2 in the localized template string.
std::string trFmt(StrId id, const std::string &arg1);
std::string trFmt(StrId id, const std::string &arg1, const std::string &arg2);

// Localizes a Sunshine encoder preset option label & detail for the active Sender language.
void localizePresetOption(const std::string &presetId, bool isNvidia, bool isKnownHw, std::string &outLabel,
			  std::string &outDetail);

} // namespace moonlight_sender
