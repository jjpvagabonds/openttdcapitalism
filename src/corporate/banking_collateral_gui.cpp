/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file banking_collateral_gui.cpp The banking window's collateral panel: the company's holdings in other
 * companies (held, pledged, free to sell or pledge, their value), every pledge (to whom, for which debt, what
 * the shares are worth, what a bank lends against them, what is owed, whether it may be released or has
 * been seized), and what is pledged to the company by its borrowers. From GetStockPortfolio(),
 * GetHoldingPledgeStatus() and GetCompanyLiens(). Pledges are private: an outsider sees a note.
 */

#include "../stdafx.h"
#include "bank_calc.h"
#include "bank_func.h"
#include "banking_gui.h"
#include "debt_func.h"

#include "../company_base.h"
#include "../strings_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Build the collateral panel: the holdings and the pledges, and why a pledge or a release is not possible.
 * @param view The view.
 */
void BuildCollateralPanel(BankingView &view)
{
	CorporatePanel &panel = view.collateral;
	panel.blocks.clear();
	view.liens = {};
	view.lien_ids.clear();
	view.release_refusals.clear();
	view.pledge_refusal.clear();
	if (!view.disclosure.IsFull()) {
		panel.AddText(GetString(STR_BANKING_COLLATERAL_PRIVATE, view.company));
		view.pledge_refusal = GetString(STR_BANKING_COLLATERAL_PRIVATE, view.company);
		return;
	}

	CorporateTable holdings;
	holdings.headers = {GetString(STR_BANKING_COLLATERAL_COLUMN_HOLDING), GetString(STR_BANKING_COLLATERAL_COLUMN_HELD), GetString(STR_BANKING_COLLATERAL_COLUMN_PLEDGED),
			GetString(STR_BANKING_COLLATERAL_COLUMN_FREE), GetString(STR_BANKING_COLLATERAL_COLUMN_VALUE)};
	ShareCount free_total{0};
	for (const StockPosition &position : GetStockPortfolio(view.company)) {
		const HoldingPledgeStatus status = GetHoldingPledgeStatus(view.company, position.issuer);
		free_total += status.free;
		holdings.AddRow({
			{GetString(STR_BANKING_COLLATERAL_HOLDING, GetCorporateCompanyName(position.issuer), GetCorporatePercentString(position.stake)), TC_GOLD},
			{GetCorporateSharesString(status.held)},
			{GetCorporateSharesString(status.pledged), status.pledged > 0 ? TC_ORANGE : TC_WHITE},
			{GetCorporateSharesString(status.free)},
			{GetCorporateMoneyString(position.market_value)},
		});
	}
	if (holdings.rows.empty()) {
		panel.AddText(GetString(STR_BANKING_COLLATERAL_NO_HOLDINGS));
	} else {
		panel.AddTable(std::move(holdings));
	}

	view.liens.headers = {GetString(STR_BANKING_COLLATERAL_COLUMN_PLEDGE), GetString(STR_BANKING_COLLATERAL_COLUMN_TO), GetString(STR_BANKING_COLLATERAL_COLUMN_VALUE),
			GetString(STR_BANKING_COLLATERAL_COLUMN_LENDS), GetString(STR_BANKING_COLLATERAL_COLUMN_OWED), GetString(STR_BANKING_COLLATERAL_COLUMN_STATE)};
	const std::string na = GetCorporateNotApplicableString();
	for (const LienInfo &info : GetCompanyLiens(view.company)) {
		const Lien &lien = info.lien;
		const bool pledgor = lien.owner == view.company;
		std::string state;
		TextColour colour = TC_WHITE;
		if (lien.state == LienState::Seized) {
			state = GetString(STR_BANKING_COLLATERAL_SEIZED);
			colour = TC_RED;
		} else if (!pledgor) {
			state = GetString(STR_BANKING_COLLATERAL_PLEDGED_TO_YOU, GetCorporateCompanyName(lien.owner));
		} else if (info.release_refusal == DebtRefusal::None) {
			state = GetString(STR_BANKING_COLLATERAL_RELEASABLE);
			colour = TC_GREEN;
		} else {
			state = GetString(info.release_refusal == DebtRefusal::NotReleasable ? STR_BANKING_COLLATERAL_UNTIL_REPAID : STR_BANKING_COLLATERAL_NEEDED);
			colour = TC_ORANGE;
		}
		view.liens.AddRow({
			{GetString(STR_BANKING_COLLATERAL_SHARES_OF, lien.asset.quantity, GetCorporateCompanyName(lien.asset.issuer)), pledgor ? TC_GOLD : TC_GREY},
			{pledgor ? GetCreditorName(lien.creditor, lien.debt) : GetString(STR_BANKING_COLLATERAL_FROM, GetCorporateCompanyName(lien.owner))},
			{GetCorporateMoneyString(info.value)},
			{info.lending_value > 0 ? GetCorporateMoneyString(info.lending_value) : na},
			{GetCorporateMoneyString(info.owed)},
			{state, colour},
		});
		view.lien_ids.push_back(lien.id);
		view.release_refusals.push_back(!pledgor ? GetString(STR_BANKING_COLLATERAL_NOT_YOURS) : (info.release_refusal == DebtRefusal::None ? std::string{} : GetDebtRefusalReason(info.release_refusal)));
	}

	if (!view.own) {
		view.pledge_refusal = GetString(STR_BANKING_ONLY_OWNER, view.company);
	} else if (!IsBankingEnabled()) {
		view.pledge_refusal = GetDebtRefusalReason(DebtRefusal::BankingDisabled);
	} else if (free_total <= 0) {
		view.pledge_refusal = GetString(STR_BANKING_COLLATERAL_NOTHING_FREE);
	}
	panel.AddText(GetString(STR_BANKING_COLLATERAL_RULES, GetCorporatePercentString(GetLenderProfile(Lender::UnionCommercial).collateral_advance),
			GetCorporatePercentString(GetLenderProfile(Lender::MeridianCapital).collateral_advance)), TC_BLACK, FS_SMALL);
}
