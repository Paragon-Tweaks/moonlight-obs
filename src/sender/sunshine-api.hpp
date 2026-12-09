/*
 * moonlight-obs - Moonlight OBS Sender (Gaming PC Companion & Native Pairing App)
 * Copyright (C) 2026 Tulantro LLC (Paragon Tweaks)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace moonlight_sender {

struct PendingPairing {
	std::string id;
	std::string name;
	std::string address;
};

struct PairedClient {
	std::string uuid;
	std::string name;
};

enum class SunshineServiceState {
	NotInstalled = 0,
	Stopped,
	Starting,
	Running,
	Unknown,
};

enum class GpuVendor {
	Unknown = 0,
	Nvidia,
	Amd,
	Intel,
};

enum class GpuTier {
	OlderOrSingleEnc = 0,
	ModernHighEnd,
};

struct EncoderPresetOption {
	std::string id;     // "auto", "p7".."p1", "quality"/"balanced"/"speed", "slow".."veryfast"
	std::string label;  // Dropdown display text
	std::string detail; // Short technical summary shown underneath
};

struct GpuInfo {
	GpuVendor vendor = GpuVendor::Unknown;
	GpuTier tier = GpuTier::OlderOrSingleEnc;
	uint32_t vendorId = 0;
	uint32_t deviceId = 0;
	uint64_t vramMb = 0;
	std::string name = "Unknown GPU";
	std::string fingerprint; // e.g. "10DE:2684:NVIDIA GeForce RTX 4090"
	bool primaryIsWifi = false;
	uint32_t primaryRefreshHz = 60;
};

struct NetworkInterfaceInfo {
	std::string ip;
	std::string name;        // Friendly adapter name (e.g. "Ethernet 2" on Windows, "enp5s0" on Linux)
	std::string description; // Hardware description when available
	bool isWifi = false;
	bool hasGateway = false;
	bool isLinkLocal = false;
	bool isVirtual = false;
	int score = 0;
};

struct DisplayOutputInfo {
	std::string outputId;     // Value for Sunshine's output_name (Windows "{GUID}" or "\\.\DISPLAY#", Linux connector)
	std::string deviceName;   // Short display tag (e.g. "DISPLAY2", "DP-1")
	std::string friendlyName; // Monitor model name (e.g. "XG27AQDMES", "LG ULTRAGEAR")
	int width = 0;
	int height = 0;
	int refreshHz = 0;
	bool isPrimary = false;
};

struct SenderSettings {
	bool autoOptimize = true;
	std::string encoderPreset = "auto";
	std::string lastOptimizedGpuFingerprint;
	int lastOptimizedConfigRevision = 0;
	bool checkUpdatesOnStartup = true;
	std::string dismissedUpdateVersion;
	std::string preferredLanIp; // Empty = Auto (highest-ranked physical LAN NIC)
};

struct ApiPollResult {
	bool reachable = false;
	bool authRequired = false;
	bool needsInitialSetup = false;
	std::string errorMessage;
	std::vector<PendingPairing> pendingPairings;
	std::vector<PairedClient> pairedClients;
};

struct SunshineCredentials {
	std::string username;
	std::string password;
	bool valid() const { return !username.empty() && !password.empty(); }
	bool operator==(const SunshineCredentials &o) const { return username == o.username && password == o.password; }
	bool operator!=(const SunshineCredentials &o) const { return !(*this == o); }
};

class SunshineApi {
public:
	static constexpr uint16_t kDefaultWebPort = 47990;
	// Bump per-platform whenever recommended Sunshine defaults change on that OS
	// (Windows rev 2 explicitly disables nvenc_realtime_hags; Linux has no HAGS setting and stays at rev 1)
	// so Auto-Optimize re-applies updated defaults once after upgrading without no-op restarts on other OSes.
#ifdef _WIN32
	static constexpr int kCurrentConfigRevision = 2;
#else
	static constexpr int kCurrentConfigRevision = 1;
#endif

	// Hardware & network detection (DXGI GPU + Ethernet/Wi-Fi + monitor refresh)
	static GpuInfo detectHardware();
	static std::vector<EncoderPresetOption> availablePresetsForGpu(const GpuInfo &gpu);
	static std::string describeOptimalPreset(const GpuInfo &gpu, const std::string &presetId);
	static std::map<std::string, std::string> recommendedConfigForGpu(const GpuInfo &gpu,
									  const std::string &presetId);
	static bool needsOptimization(const SenderSettings &settings, const GpuInfo &gpu);
	static bool shouldReoptimizeAfterAdvancedSave(const std::string &oldPreset, const std::string &newPreset,
						      bool oldStartupUpdates, bool newStartupUpdates,
						      const SenderSettings &settings, const GpuInfo &gpu,
						      bool nonEncoderSettingChanged = false);
	static std::string serializeSettingsJson(const SenderSettings &settings, bool machineDefaultsScope = false);
	static bool parseSettingsJson(const std::string &text, SenderSettings &outSettings);

	// Locates Sunshine installation folder (defaults to C:\Program Files\Sunshine).
	static std::wstring findSunshineInstallDir();

	// Queries Windows Service Control Manager for SunshineService status.
	static SunshineServiceState queryServiceState();
	static bool startOrRestartService(bool restartIfRunning, std::string &outError);

	// Enumerates active IPv4 LAN interfaces sorted by streaming preference (wired + gateway first,
	// followed by secondary/direct-connect NICs without gateway and physical link-local 169.254.x.x).
	static std::vector<NetworkInterfaceInfo> listLanInterfaces();
	// Resolves the active Stream IP, honoring preferredIp when present on an active interface.
	static std::string resolveSelectedLanIp(const std::string &preferredIp, bool *outIsWifi = nullptr,
						std::string *outAdapterName = nullptr);
	// Pure helper used by resolveSelectedLanIp() and unit tests.
	static std::string selectLanIpFromInterfaces(const std::vector<NetworkInterfaceInfo> &ifaces,
						     const std::string &preferredIp, bool *outIsWifi = nullptr,
						     std::string *outAdapterName = nullptr);
	// Detects the primary wired/Wi-Fi LAN IPv4 address (skips VirtualBox, VPN, WSL, loopback).
	static std::string getPrimaryLanIp(bool *outIsWifi = nullptr);
	static std::string getComputerNameUtf8();

	// Enumerates active displays and matches Sunshine persistent output_name IDs (Windows GUIDs / Linux DRM connectors).
	static std::vector<DisplayOutputInfo> parseSunshineDisplayLogJson(const std::string &logText);
	static std::string formatDisplayOutputLabel(const DisplayOutputInfo &disp, const std::string &primaryTag);
	static std::vector<DisplayOutputInfo> listDisplayOutputs(const SunshineCredentials &creds,
								 uint16_t webPort = kDefaultWebPort);
	static std::string getCurrentOutputName(const SunshineCredentials &creds, uint16_t webPort = kDefaultWebPort);
	static bool applyOutputName(const SunshineCredentials &creds, const std::string &outputName,
				    bool restartSunshine, std::string &outError, uint16_t webPort = kDefaultWebPort);

	// Persisted sender settings (auto-optimize flag, advanced preset, last optimized GPU fingerprint).
	static SenderSettings loadSettings();
	static bool saveSettings(const SenderSettings &settings);
	static bool setAutoTuneStartupEntry(bool enable);

	// DPAPI-encrypted credential persistence (%LOCALAPPDATA% or %PROGRAMDATA%\MoonlightOBS\sender.dat).
	static bool loadCredentials(SunshineCredentials &outCreds);
	static bool saveCredentials(const SunshineCredentials &creds, bool preferMachineScope, std::string &outError);
	static void clearLocalSenderData();

	// Applies GPU-tailored dual-PC optimal settings to Sunshine (via live REST /api/config + /api/restart,
	// or direct sunshine.conf write + service restart if offline). Clears stale GPU/encoder overrides on GPU swaps.
	static bool applyOptimalSettings(const SunshineCredentials &creds, const GpuInfo &gpu,
					 const std::string &presetId, bool preferLiveApi, std::string &outSummary,
					 std::string &outError, uint16_t webPort = kDefaultWebPort);

	// Runs silent first-time dual-PC configuration (--setup-sunshine).
	static bool setupSunshineForDualPc(std::string &outLog);

	// Completely resets Sunshine's local password, paired state, and sunshine.conf, then sets up fresh
	// auto-managed credentials and optimal dual-PC settings (--reset-sunshine; requires Admin).
	static bool resetSunshineLoginAndConfig(std::string &outLog);

	// Elevated uninstaller cleanup: safely deletes ProgramData\MoonlightOBS files without following junctions.
	static bool uninstallProgramDataCleanup();

	// Silent boot/login GPU swap check (--auto-tune): exits fast if GPU unchanged; re-optimizes automatically on swap.
	static bool runSilentAutoTuneIfNeeded(std::string &outLog);

	// Loopback HTTPS REST API calls to https://127.0.0.1:47990
	static ApiPollResult pollStatus(const SunshineCredentials &creds, uint16_t webPort = kDefaultWebPort);
	static bool getPendingPairings(const SunshineCredentials &creds, std::vector<PendingPairing> &outPairings,
				       bool &outAuthRequired, std::string &outError,
				       uint16_t webPort = kDefaultWebPort);
	static bool submitPin(const SunshineCredentials &creds, const std::string &pairingId, const std::string &pin,
			      const std::string &clientName, std::string &outError, uint16_t webPort = kDefaultWebPort);
	static bool cancelPairing(const SunshineCredentials &creds, const std::string &pairingId, std::string &outError,
				  uint16_t webPort = kDefaultWebPort);
	static bool unpairClient(const SunshineCredentials &creds, const std::string &uuid, std::string &outError,
				 uint16_t webPort = kDefaultWebPort);
	static bool testCredentials(const SunshineCredentials &creds, std::string &outError,
				    uint16_t webPort = kDefaultWebPort);
	static bool changeCredentials(const SunshineCredentials &currentCreds, const SunshineCredentials &newCreds,
				      std::string &outError, uint16_t webPort = kDefaultWebPort);
};

} // namespace moonlight_sender
