/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_toolbar_gui.cpp The Corporate menu of the main toolbar.
 *
 * The full toolbar has a Corporate button (WID_TN_CORPORATE); the split toolbars of narrow screens
 * have none, so its entries join the graphs menu there, as upstream's league entries do. To add an
 * entry: a value in #CorporateMenuEntry, a line in GetCorporateToolbarMenu() and a case in
 * HandleCorporateToolbarMenu(). Nothing in upstream's toolbar changes.
 */

#include "../stdafx.h"
#include "bank_func.h"
#include "corporate_gui.h"
#include "debt_func.h"
#include "tender_func.h"

#include "../company_base.h"
#include "../company_func.h"

#include "../dropdown_func.h"
#include "../settings_type.h"
#include "../strings_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Entries of the Corporate menu. Negative and far from upstream's entries of the graphs menu
 * (-1 to -9, and league table IDs from 0), which they join on a split toolbar.
 */
enum CorporateMenuEntry : int {
	CMN_STOCK_EXCHANGE = -101, ///< The stock exchange.
	CMN_ECONOMY = -102, ///< The economic climate.
	CMN_FOUNDERS_LEAGUE = -103, ///< The founders' league.
	CMN_BANKING = -104, ///< The local company's banking (credit: banks, bonds, the court).
	CMN_TAKEOVERS = -105, ///< Deals between companies: tender offers, their results and the waiting periods.
	CMN_COMPANY_LOANS = -106, ///< Deals between companies: the local company's loans between companies and their offers.
	CMN_AUCTIONS = -107, ///< Deals between companies: auctions and companies for sale.
};

/**
 * Count the offers and requests of loans that await the local company's answer, for the menu.
 * @return The number; zero for a spectator.
 */
static uint CountLoanOffersAwaitingAnswer()
{
	if (!Company::IsValidID(_local_company)) return 0;
	uint count = 0;
	for (const LoanOfferInfo &info : GetLoanOffers(_local_company)) {
		if (info.to == _local_company) count++;
	}
	return count;
}

/**
 * Check whether the Corporate menu has anything to show: the corporate layer is on in this game.
 * @return True when the button is enabled.
 */
bool IsCorporateToolbarMenuAvailable()
{
	return _settings_game.corporate.enabled;
}

/**
 * Get the entries of the Corporate menu.
 * @return The menu.
 */
DropDownList GetCorporateToolbarMenu()
{
	DropDownList list;
	list.push_back(MakeDropDownListStringItem(STR_CORPORATE_MENU_STOCK_EXCHANGE, CMN_STOCK_EXCHANGE));
	list.push_back(MakeDropDownListStringItem(STR_CORPORATE_MENU_ECONOMY, CMN_ECONOMY));
	list.push_back(MakeDropDownListStringItem(STR_CORPORATE_MENU_FOUNDERS_LEAGUE, CMN_FOUNDERS_LEAGUE));
	/* Credit: the local company's own finances; shaded for a spectator (another company's banking opens from its shares window) and while banking is off. */
	list.push_back(MakeDropDownListDividerItem());
	list.push_back(MakeDropDownListStringItem(STR_CORPORATE_MENU_BANKING, CMN_BANKING, !IsBankingEnabled() || !Company::IsValidID(_local_company)));
	/* Deals between companies: offers for control, loans, auctions; what awaits an answer says so in the menu. */
	list.push_back(MakeDropDownListDividerItem());
	list.push_back(MakeDropDownListStringItem(STR_CORPORATE_MENU_TAKEOVERS, CMN_TAKEOVERS, !AreTenderOffersEnabled()));
	const uint waiting = CountLoanOffersAwaitingAnswer();
	list.push_back(MakeDropDownListStringItem(waiting > 0 ? GetString(STR_CORPORATE_MENU_COMPANY_LOANS_WAITING, waiting) : GetString(STR_CORPORATE_MENU_COMPANY_LOANS), CMN_COMPANY_LOANS,
			!IsBankingEnabled() || !Company::IsValidID(_local_company)));
	list.push_back(MakeDropDownListStringItem(STR_CORPORATE_MENU_AUCTIONS, CMN_AUCTIONS, !IsBankingEnabled()));
	return list;
}

/**
 * Get the entry the Corporate menu opens on.
 * @return The stock exchange.
 */
int GetCorporateToolbarMenuDefault()
{
	return CMN_STOCK_EXCHANGE;
}

/**
 * Add the Corporate menu to another menu (the graphs menu of a split toolbar), after a divider.
 * @param list The menu to extend.
 */
void AppendCorporateToolbarMenu(DropDownList &list)
{
	if (!IsCorporateToolbarMenuAvailable()) return;
	list.push_back(MakeDropDownListDividerItem());
	for (auto &item : GetCorporateToolbarMenu()) list.push_back(std::move(item));
}

/**
 * Open what an entry of the Corporate menu stands for.
 * @param index The entry chosen.
 * @return True when it was an entry of the Corporate menu.
 */
bool HandleCorporateToolbarMenu(int index)
{
	switch (index) {
		case CMN_STOCK_EXCHANGE: ShowStockExchangeWindow(); return true;
		case CMN_ECONOMY: ShowEconomicClimateWindow(); return true;
		case CMN_FOUNDERS_LEAGUE: ShowFoundersLeagueWindow(); return true;
		case CMN_BANKING: if (IsBankingEnabled()) ShowBankingWindow(_local_company); return true;
		case CMN_TAKEOVERS: ShowTakeoversWindow(); return true;
		case CMN_COMPANY_LOANS: if (IsBankingEnabled() && Company::IsValidID(_local_company)) ShowCompanyLoansWindow(); return true;
		case CMN_AUCTIONS: if (IsBankingEnabled()) ShowAuctionsWindow(); return true;
		default: return false;
	}
}

/** Open the first entry of the Corporate menu, for the toolbar's hotkey. */
void ShowCorporateToolbarMenuDefault()
{
	if (IsCorporateToolbarMenuAvailable()) HandleCorporateToolbarMenu(GetCorporateToolbarMenuDefault());
}
