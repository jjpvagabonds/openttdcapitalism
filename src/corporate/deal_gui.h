/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file deal_gui.h The parts of the windows of deals between companies: the tender panel of the shares
 * window, and the orders of tender offers, loans between companies, collateral and auctions in the order
 * dialog (corporate_order_gui.h).
 *
 * Builders turn query results (tender_func.h, debt_func.h, insolvency_func.h) into text and tables; they
 * compute nothing a rule decides. The windows lay them out and draw them.
 */

#ifndef DEAL_GUI_H
#define DEAL_GUI_H

#include "corporate_gui_common.h"
#include "debt_func.h"
#include "tender_func.h"

/** What the shares window shows of the tender offers for its company, queried once per invalidation (tender_panel_gui.cpp). */
struct SharesTenderView {
	CompanyID company = CompanyID::Invalid(); ///< The company shown: the target.
	CompanyID viewer = CompanyID::Invalid(); ///< The local company the view was built for.
	bool open = false; ///< Whether an offer for the company is open: the panel shows.
	bool owner = false; ///< Whether the viewer is the target: it sees the defences.
	CorporatePanel summary{}; ///< The contest in words: the best offer, the public's expected acceptance, the chance, the close.
	CorporateTable offers{}; ///< The open offers for the company, best first.
	std::vector<uint32_t> offer_ids{}; ///< The offer of each row of #offers.
	int selected = -1; ///< The row of #offers the viewer's actions apply to.
	CorporatePanel position{}; ///< What the selected offer means to the viewer: its holding, its own offer, or its defences.
	std::vector<PriceChartLine> chart_lines{}; ///< The offers' prices, for the price chart.

	uint32_t own_offer = 0; ///< The viewer's own open offer for the company; zero for none.
	std::string bid_refusal{}; ///< Why the viewer may not launch (or raise) an offer now; empty when it may.
	std::string tender_refusal{}; ///< Why it may not tender to the selected offer now.
	std::string untender_refusal{}; ///< Why it may not take back what it tendered to the selected offer.
	std::string withdraw_refusal{}; ///< Why it may not withdraw its offer.
	std::array<std::string, 3> defence_refusals{}; ///< Why the owner may not buy back, inject or set the dividend now; empty when it may.
};

void BuildSharesTenderView(SharesTenderView &view, CompanyID company, CompanyID viewer, uint32_t selected_offer);

std::string GetTenderConditionText(BasisPoints condition);
std::string GetLoanSecurityText(const AssetRef &security);
void AddCompanyLoanEvaluation(CorporateFigures &figures, CompanyID viewer, CompanyID lender, CompanyID borrower, const CompanyLoanTerms &terms);
std::string GetTenderOutcomeText(const TenderResult &result);

/* The orders (tender_order_gui.cpp, company_loan_order_gui.cpp, collateral_order_gui.cpp, auction_order_gui.cpp). */

void ShowTenderOrderWindow(Window *parent, CompanyID target, TenderAction action, uint32_t offer);
void ShowCompanyLoanOrderWindow(Window *parent, CompanyLoanAction action, uint32_t subject, CompanyID counterparty);
void ShowCollateralOrderWindow(Window *parent, CollateralAction action, uint32_t subject, CompanyID issuer);
void ShowAuctionBidWindow(Window *parent, CollateralAction action, uint32_t auction);
void ShowBuyCompanyOrderWindow(Window *parent, CompanyID company);

#endif /* DEAL_GUI_H */
