/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_gui.h Windows of the corporate layer: what the main toolbar, the console and the
 * windows themselves call to open them.
 *
 * The windows read game state through the systems' `*_func.h` queries only and change it only by
 * posting commands. They are told about changes by invalidation: the stock exchange invalidates
 * #WC_STOCK_EXCHANGE, #WC_COMPANY_SHARES, #WC_STOCK_ORDER and #WC_FOUNDERS_LEAGUE after every daily
 * price step and every change of holdings; the climate invalidates #WC_ECONOMIC_CLIMATE monthly.
 */

#ifndef CORPORATE_GUI_H
#define CORPORATE_GUI_H

#include "../company_type.h"
#include "../dropdown_type.h"
#include "../window_type.h"

/* The Corporate menu of the main toolbar (corporate_toolbar_gui.cpp). */

bool IsCorporateToolbarMenuAvailable();
DropDownList GetCorporateToolbarMenu();
int GetCorporateToolbarMenuDefault();
void AppendCorporateToolbarMenu(DropDownList &list);
bool HandleCorporateToolbarMenu(int index);
void ShowCorporateToolbarMenuDefault();

/* The windows. */

void ShowStockExchangeWindow();
void ShowCompanySharesWindow(CompanyID company);
void ShowEconomicClimateWindow();
void ShowFoundersLeagueWindow();

/** The orders an order dialog of the stock exchange places. The first five are a company's actions on its own shares. */
enum class StockOrder : uint8_t {
	Ipo, ///< Go public.
	Issue, ///< Follow-on issue of new shares.
	Buyback, ///< Buy shares back from the public.
	Inject, ///< Founder capital injection from the fortune.
	Dividend, ///< Set the quarterly dividend.
	Buy, ///< Buy shares of another company.
	Sell, ///< Sell shares of another company.
	Merge, ///< Merge a controlled company into one's own.

	End, ///< End marker.
};

void ShowStockOrderWindow(Window *parent, CompanyID issuer, StockOrder order);

/* Developer console (corporate_gui_console.cpp). */

void RegisterCorporateGuiConsoleCommands();

#endif /* CORPORATE_GUI_H */
