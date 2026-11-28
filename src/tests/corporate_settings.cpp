/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file corporate_settings.cpp Tests that the settings of the corporate layer are registered and shown. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../corporate/corporate_hooks.h"
#include "../settingentry_gui.h"
#include "../settings_internal.h"
#include "../settings_type.h"

#include "table/strings.h"

#include "../safeguards.h"

TEST_CASE("Corporate settings - master switch is registered", "[corporate]")
{
	/* Lookup by name covers the config file, the console and the settings window. */
	const SettingDesc *sd = GetSettingFromName("corporate.enabled");
	REQUIRE(sd != nullptr);
	REQUIRE(sd->IsIntSetting());
	const IntSettingDesc *setting = sd->AsIntSetting();
	CHECK(setting->IsBoolSetting());
	CHECK(setting->GetDefaultValue() == 1);
	CHECK(setting->flags.Test(SettingFlag::NewgameOnly));
	CHECK(setting->str == STR_CORPORATE_CONFIG_SETTING_ENABLED);

	/* The setting is stored in _settings_game.corporate.enabled. */
	const bool backup = _settings_game.corporate.enabled;
	_settings_game.corporate.enabled = true;
	CHECK(setting->Read(&_settings_game) == 1);
	_settings_game.corporate.enabled = false;
	CHECK(setting->Read(&_settings_game) == 0);
	_settings_game.corporate.enabled = backup;

	/* It is part of the savegame settings (PATS). */
	bool in_savegame = false;
	for (const auto &desc : GetSaveLoadSettingTable()) {
		if (GetSettingDesc(desc)->GetName() == "corporate.enabled") in_savegame = true;
	}
	CHECK(in_savegame);
}

TEST_CASE("Corporate settings - settings window page", "[corporate]")
{
	SettingsContainer main;
	AddCorporateSettingsPage(main);
	main.Init();

	REQUIRE(main.entries.size() == 1);
	SettingsPage *page = dynamic_cast<SettingsPage *>(main.entries[0]);
	REQUIRE(page != nullptr);
	CHECK(page->title == STR_CORPORATE_CONFIG_SETTING_PAGE);

	REQUIRE(page->entries.size() == 1);
	const SettingEntry *entry = dynamic_cast<const SettingEntry *>(page->entries[0]);
	REQUIRE(entry != nullptr);
	CHECK(entry->setting == GetSettingFromName("corporate.enabled"));

	for (BaseSettingEntry *item : page->entries) delete item;
	delete page;
}
