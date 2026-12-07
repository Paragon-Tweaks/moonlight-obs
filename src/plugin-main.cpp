/*
 * moonlight-obs - Native Moonlight/Sunshine OBS Studio Source Plugin
 * Copyright (C) 2026 moonlight-obs contributors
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

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/bmem.h>

#include <string>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

MODULE_EXPORT const char *obs_module_name(void)
{
	return "Moonlight OBS";
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return "Native zero-window Moonlight / Sunshine / Apollo video & audio source plugin for OBS Studio.";
}

namespace {

void onToolsMenuClicked(void * /*private_data*/)
{
	moonlight_obs::openSettingsDialog();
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

	obs_log(LOG_INFO, "plugin loaded successfully (version %s)", PLUGIN_VERSION);
	return true;
}

void obs_module_unload(void)
{
	moonlight_obs::HostDiscovery::instance().stop();
	obs_log(LOG_INFO, "plugin unloaded");
}
