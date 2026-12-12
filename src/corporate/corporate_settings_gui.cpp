/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file corporate_settings_gui.cpp The "Corporate economy" page of the settings window. */

#include "../stdafx.h"
#include "corporate_hooks.h"

#include "../settingentry_gui.h"

#include "../table/strings.h"

#include "../safeguards.h"

void AddCorporateSettingsPage(SettingsContainer &main)
{
	SettingsPage *corporate = main.Add(new SettingsPage(STR_CORPORATE_CONFIG_SETTING_PAGE));
	corporate->Add(new SettingEntry("corporate.enabled"));
	corporate->Add(new SettingEntry("corporate.business_cycle"));
	corporate->Add(new SettingEntry("corporate.stock_exchange"));
	corporate->Add(new SettingEntry("corporate.banking"));
	corporate->Add(new SettingEntry("corporate.company_loans"));
	corporate->Add(new SettingEntry("corporate.finance_director"));
	corporate->Add(new SettingEntry("corporate.ai_finance_aggression"));
}
