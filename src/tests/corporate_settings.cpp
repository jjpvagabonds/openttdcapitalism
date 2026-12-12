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
#include "../corporate/finance_director_type.h"
#include "../settingentry_gui.h"
#include "../settings_internal.h"
#include "../settings_type.h"

#include "table/strings.h"

#include "../safeguards.h"

/**
 * Check that a boolean corporate setting is registered as a new-game-only setting, stored in its
 * member of _settings_game and saved in the savegame.
 * @param name Name of the setting.
 * @param member The member of _settings_game that stores it.
 * @param str Its name string.
 */
static void CheckNewgameBoolSetting(std::string_view name, bool &member, StringID str)
{
	/* Lookup by name covers the config file, the console and the settings window. */
	const SettingDesc *sd = GetSettingFromName(name);
	REQUIRE(sd != nullptr);
	REQUIRE(sd->IsIntSetting());
	const IntSettingDesc *setting = sd->AsIntSetting();
	CHECK(setting->IsBoolSetting());
	CHECK(setting->GetDefaultValue() == 1);
	CHECK(setting->flags.Test(SettingFlag::NewgameOnly));
	CHECK(setting->str == str);

	/* The setting is stored in the given member of _settings_game. */
	const bool backup = member;
	member = true;
	CHECK(setting->Read(&_settings_game) == 1);
	member = false;
	CHECK(setting->Read(&_settings_game) == 0);
	member = backup;

	/* It is part of the savegame settings (PATS). */
	bool in_savegame = false;
	for (const auto &desc : GetSaveLoadSettingTable()) {
		if (GetSettingDesc(desc)->GetName() == name) in_savegame = true;
	}
	CHECK(in_savegame);
}

TEST_CASE("Corporate settings - master switch is registered", "[corporate]")
{
	CheckNewgameBoolSetting("corporate.enabled", _settings_game.corporate.enabled, STR_CORPORATE_CONFIG_SETTING_ENABLED);
}

TEST_CASE("Corporate settings - business cycle switch is registered", "[corporate]")
{
	CheckNewgameBoolSetting("corporate.business_cycle", _settings_game.corporate.business_cycle, STR_CORPORATE_CONFIG_SETTING_BUSINESS_CYCLE);
}

TEST_CASE("Corporate settings - stock exchange switch is registered", "[corporate]")
{
	CheckNewgameBoolSetting("corporate.stock_exchange", _settings_game.corporate.stock_exchange, STR_CORPORATE_CONFIG_SETTING_STOCK_EXCHANGE);
}

TEST_CASE("Corporate settings - banking switch is registered", "[corporate]")
{
	CheckNewgameBoolSetting("corporate.banking", _settings_game.corporate.banking, STR_CORPORATE_CONFIG_SETTING_BANKING);
}

TEST_CASE("Corporate settings - loans between companies switch is registered", "[corporate]")
{
	/* A server may switch loans between companies off during a game: loans already made run to maturity. */
	const SettingDesc *sd = GetSettingFromName("corporate.company_loans");
	REQUIRE(sd != nullptr);
	REQUIRE(sd->IsIntSetting());
	const IntSettingDesc *toggle = sd->AsIntSetting();
	CHECK(toggle->IsBoolSetting());
	CHECK(toggle->GetDefaultValue() == 1);
	CHECK_FALSE(toggle->flags.Test(SettingFlag::NewgameOnly));
	CHECK(toggle->str == STR_CORPORATE_CONFIG_SETTING_COMPANY_LOANS);
}

TEST_CASE("Corporate settings - finance director settings are registered", "[corporate]")
{
	/* The directors' switch may change during a game: they only stop or start acting. */
	const SettingDesc *sd = GetSettingFromName("corporate.finance_director");
	REQUIRE(sd != nullptr);
	REQUIRE(sd->IsIntSetting());
	const IntSettingDesc *toggle = sd->AsIntSetting();
	CHECK(toggle->IsBoolSetting());
	CHECK(toggle->GetDefaultValue() == 1);
	CHECK_FALSE(toggle->flags.Test(SettingFlag::NewgameOnly));
	CHECK(toggle->str == STR_CORPORATE_CONFIG_SETTING_FINANCE_DIRECTOR);

	/* The aggression is a drop-down over every DirectorAggression, normal by default. */
	sd = GetSettingFromName("corporate.ai_finance_aggression");
	REQUIRE(sd != nullptr);
	REQUIRE(sd->IsIntSetting());
	const IntSettingDesc *aggression = sd->AsIntSetting();
	CHECK(aggression->flags.Test(SettingFlag::GuiDropdown));
	CHECK(aggression->min == 0);
	CHECK(aggression->max == static_cast<uint32_t>(DIRECTOR_AGGRESSION_COUNT - 1));
	CHECK(aggression->GetDefaultValue() == to_underlying(DirectorAggression::Normal));
	CHECK(aggression->str_val == STR_CORPORATE_CONFIG_SETTING_AI_FINANCE_AGGRESSION_PASSIVE);
	CHECK(STR_CORPORATE_CONFIG_SETTING_AI_FINANCE_AGGRESSION_AGGRESSIVE == aggression->str_val + to_underlying(DirectorAggression::Aggressive));

	const uint8_t backup = _settings_game.corporate.ai_finance_aggression;
	_settings_game.corporate.ai_finance_aggression = to_underlying(DirectorAggression::Aggressive);
	CHECK(aggression->Read(&_settings_game) == to_underlying(DirectorAggression::Aggressive));
	_settings_game.corporate.ai_finance_aggression = backup;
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

	const std::array<std::string_view, 7> expected{"corporate.enabled", "corporate.business_cycle", "corporate.stock_exchange", "corporate.banking", "corporate.company_loans", "corporate.finance_director", "corporate.ai_finance_aggression"};
	REQUIRE(page->entries.size() == expected.size());
	for (size_t i = 0; i < expected.size(); i++) {
		const SettingEntry *entry = dynamic_cast<const SettingEntry *>(page->entries[i]);
		REQUIRE(entry != nullptr);
		CHECK(entry->setting == GetSettingFromName(expected[i]));
	}

	for (BaseSettingEntry *item : page->entries) delete item;
	delete page;
}
