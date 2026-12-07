/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 Tulantro LLC (Paragon Tweaks)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#include "config/identity-manager.hpp"
#include "config/plugin-config.hpp"
#include "network/host-discovery.hpp"
#include "network/nv-http.hpp"
#include "obs/moonlight-source.hpp"
#include "plugin-support.h"
#include "ui/update-dialog.hpp"
#include "update/update-checker.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/bmem.h>

#include <QMetaObject>
#include <QPointer>
#include <QWidget>

#include <atomic>
#include <string>
#include <thread>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

MODULE_EXPORT const char *obs_module_name(void)
{
	return "Moonlight OBS";
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return "Native zero-window, zero-copy D3D11 Moonlight / Sunshine / Apollo video & audio source plugin for OBS Studio, by Paragon Tweaks.";
}

namespace {

std::atomic<bool> g_shuttingDown{false};
std::thread g_startupUpdateThread;

void joinStartupUpdateThread()
{
	g_shuttingDown.store(true);
	if (g_startupUpdateThread.joinable()) {
		g_startupUpdateThread.join();
	}
}

void onToolsMenuClicked(void * /*private_data*/)
{
	moonlight_obs::openSettingsDialog();
}

void startStartupUpdateCheck()
{
	if (!moonlight_obs::PluginConfig::instance().autoCheckUpdates()) {
		return;
	}
	if (g_startupUpdateThread.joinable()) {
		return;
	}

	g_shuttingDown.store(false);
	g_startupUpdateThread = std::thread([]() {
		auto res = moonlight_obs::UpdateChecker::checkForUpdates(PLUGIN_VERSION);
		if (g_shuttingDown.load()) {
			return;
		}
		if (res.status != moonlight_obs::UpdateCheckStatus::UpdateAvailable) {
			return;
		}

		std::string dismissed = moonlight_obs::PluginConfig::instance().dismissedUpdateVersion();
		if (!moonlight_obs::UpdateChecker::shouldPromptOnStartup(PLUGIN_VERSION, res.latest.version,
									 dismissed)) {
			obs_log(LOG_INFO, "Update v%s available, skipped startup popup (dismissed by user).",
				res.latest.version.c_str());
			return;
		}

		obs_log(LOG_INFO, "Update available: v%s -> v%s", PLUGIN_VERSION, res.latest.version.c_str());
		auto *mainWin = static_cast<QWidget *>(obs_frontend_get_main_window());
		if (!mainWin || g_shuttingDown.load()) {
			return;
		}

		QPointer<QWidget> winGuard(mainWin);
		moonlight_obs::ReleaseInfo release = res.latest;
		QMetaObject::invokeMethod(
			mainWin,
			[winGuard, release]() {
				if (g_shuttingDown.load() || !winGuard) {
					return;
				}
				auto *dlg = new moonlight_obs::UpdateDialog(PLUGIN_VERSION, release, true,
									    winGuard.data());
				dlg->setAttribute(Qt::WA_DeleteOnClose, true);
				dlg->show();
			},
			Qt::QueuedConnection);
	});
}

void onFrontendEvent(enum obs_frontend_event event, void * /*private_data*/)
{
	if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING) {
		startStartupUpdateCheck();
	} else if (event == OBS_FRONTEND_EVENT_EXIT) {
		joinStartupUpdateThread();
	}
}

} // namespace

bool obs_module_load(void)
{
	moonlight_obs::NvHttp::ensureSocketsInitialized();

	char *cfgPath = obs_module_config_path("config.json");
	if (cfgPath) {
		moonlight_obs::PluginConfig::instance().loadFromFile(std::string(cfgPath));
		bfree(cfgPath);
	}

	std::string idErr;
	if (!moonlight_obs::IdentityManager::instance().ensureInitialized(&idErr)) {
		obs_log(LOG_ERROR, "Failed to initialize Moonlight client identity: %s", idErr.c_str());
	} else {
		obs_log(LOG_INFO, "Client identity ready (uniqueId=%s, name='%s')",
			moonlight_obs::IdentityManager::instance().uniqueId().c_str(),
			moonlight_obs::PluginConfig::instance().clientName().c_str());
	}

	moonlight_obs::HostDiscovery::instance().start();
	moonlight_obs::registerMoonlightSource();

	obs_frontend_add_tools_menu_item(obs_module_text("ToolsMenu"), onToolsMenuClicked, nullptr);
	obs_frontend_add_event_callback(onFrontendEvent, nullptr);

	obs_log(LOG_INFO, "plugin loaded successfully (version %s)", PLUGIN_VERSION);
	return true;
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(onFrontendEvent, nullptr);
	joinStartupUpdateThread();
	moonlight_obs::HostDiscovery::instance().stop();
	obs_log(LOG_INFO, "plugin unloaded");
}
