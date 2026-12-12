/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file banking_gui.h The banking windows' parts: what the banking window shows, built from the queries
 * of the credit systems (bank_func.h, credit_func.h, debt_func.h, insolvency_func.h) by one builder per
 * panel, and the orders of the banks, the bonds and the court in the order dialog.
 *
 * The builders turn query results into text, tables and panels (corporate_gui_common.h); they compute
 * nothing a rule decides. The window (banking_gui.cpp) only lays them out and draws them.
 */

#ifndef BANKING_GUI_H
#define BANKING_GUI_H

#include "bank_type.h"
#include "bond_balance.h"
#include "corporate_gui_common.h"
#include "insolvency_func.h"

/** The tabs of the banking window, in the order of their buttons. */
enum class BankingTab : uint8_t {
	Rating, ///< The credit rating and why.
	Banks, ///< The three banks.
	Bonds, ///< Bonds on offer and outstanding.
	Maturities, ///< What falls due when.
	Collateral, ///< The holdings and what is pledged to whom.
	Distress, ///< The insolvency ladder; only while the company is on it, in distress or restructured.

	End, ///< End marker.
};

/** Everything the banking window shows, queried once per invalidation. */
struct BankingView {
	CompanyID company = CompanyID::Invalid(); ///< The company shown.
	CompanyID viewer = CompanyID::Invalid(); ///< The local company the view was built for.
	bool own = false; ///< Whether the viewer owns the company: only then may it place orders.
	CompanyDisclosure disclosure{}; ///< What the viewer may see of the company (disclosure_func.h).
	bool banking = false; ///< Whether banking is on in this game.
	InsolvencyStatus status{}; ///< Where the company stands on the insolvency ladder.

	CorporateFigures summary_left{}; ///< The position at a glance, left half: rating, debt, interest.
	CorporateFigures summary_right{}; ///< Right half: cash, what the banks still lend, what falls due soon.
	std::string alert{}; ///< The ladder in one sentence; empty while the company is solvent and not in distress.
	TextColour alert_colour = TC_RED; ///< Red for arrears and the court, orange for distress and probation.
	bool distress = false; ///< Whether the distress tab is shown.

	CorporatePanel rating{}; ///< The rating, its components, their levers and what earns the next grade.

	CorporateTable banks{}; ///< The banks side by side: a column of labels, then one column per bank.
	CorporatePanel bank_notes{}; ///< What an outsider may not see of the banks; empty for the company and its insiders.
	std::array<std::string, LENDER_COUNT> bank_characters{}; ///< Each bank's character, for its column's tooltip.
	std::array<std::string, LENDER_COUNT * 2> bank_refusals{}; ///< Why each draw and repayment (alternating, in #Lender order) is not possible now; empty when it is.

	CorporatePanel bond_offers{}; ///< The terms on offer for each maturity and why the company may (not) issue.
	std::array<std::string, BOND_TERM_COUNT> issue_refusals{}; ///< Why each term may not be issued now; empty when it may.
	CorporateTable bonds{}; ///< The bonds outstanding.
	std::vector<uint32_t> bond_ids{}; ///< The bond of each row of #bonds.
	std::vector<std::string> redeem_refusals{}; ///< Why each bond may not be redeemed now; empty when it may.

	CorporatePanel ladder{}; ///< What falls due when.

	CorporatePanel collateral{}; ///< The holdings: held, pledged, free, value; and the rules.
	CorporateTable liens{}; ///< The pledges: to whom, for which debt, value, lending value, owed.
	std::vector<uint32_t> lien_ids{}; ///< The lien of each row of #liens.
	std::vector<std::string> release_refusals{}; ///< Why each pledge may not be released now; empty when it may.
	std::string pledge_refusal{}; ///< Why the company may not pledge now; empty when it may.

	CorporatePanel distress_panel{}; ///< The ladder: arrears and their creditors, the next step, the restructuring preview, the probation, the restructured loan.
	bool has_preview = false; ///< Whether #preview is filled in.
	RestructuringPreview preview{}; ///< The restructuring preview; refreshed on changes only, as it walks the vehicles.
	std::string file_refusal{}; ///< Why the company may not file now; empty when it may.
	uint32_t restructured_loan = 0; ///< The restructured loan the company owes; zero for none.
	std::string repay_refusal{}; ///< Why it may not repay that loan early now; empty when it may.

	std::string footer{}; ///< What the viewer may do here.
};

void BuildBankingSummary(BankingView &view);
void BuildCreditRatingPanel(BankingView &view);
void BuildBankPanel(BankingView &view);
void BuildBondPanel(BankingView &view);
void BuildMaturityPanel(BankingView &view);
void BuildCollateralPanel(BankingView &view);
void BuildDistressPanel(BankingView &view, bool with_preview);

std::string GetCreditorName(const Creditor &creditor, const DebtRef &debt);

/* The orders (banking_order_gui.cpp, insolvency_order_gui.cpp). */

void ShowBankOrderWindow(Window *parent, CompanyID company, Lender lender, BankAction action);
void ShowBondOrderWindow(Window *parent, CompanyID company, BondAction action, uint32_t subject);
void ShowInsolvencyOrderWindow(Window *parent, CompanyID company, InsolvencyAction action, uint32_t subject);

#endif /* BANKING_GUI_H */
