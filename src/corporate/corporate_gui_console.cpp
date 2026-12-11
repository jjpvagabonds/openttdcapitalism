/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_gui_console.cpp Developer console command "corporate": open the windows of the
 * corporate layer from a script, and a screenshot tour that shows every window and dialog in turn.
 *
 * Used by dev/gui_screens.sh (visual checks), dev/gui_scenario.sh and headless crash tests. "view"
 * switches the local company as upstream's "switch company" cheat does; "rename" and "give" post
 * upstream's real rename and give-money commands as a company (single player only, like the
 * "stock" command), "money" upstream's money cheat (a rich raider for dev/stock_scenario.sh);
 * "found" gives a spectator a new company, as loading a single-player game without one does
 * (dev/stock_scenario.sh needs it after the local player was taken over). Nothing else touches
 * game state.
 */

#include "../stdafx.h"
#include "bank_base.h"
#include "banking_gui.h"
#include "corporate_gui.h"
#include "deal_gui.h"
#include "debt_func.h"
#include "stock_base.h"
#include "stock_func.h"
#include "tender_base.h"

#include "../command_func.h"
#include "../company_base.h"
#include "../company_cmd.h"
#include "../company_func.h"
#include "../company_gui.h"
#include "../console_func.h"
#include "../console_internal.h"
#include "../core/backup_type.hpp"
#include "../core/string_consumer.hpp"
#include "../gfx_func.h"
#include "../misc_cmd.h"
#include "../network/network.h"
#include "../openttd.h"
#include "../screenshot.h"
#include "../settings_type.h"
#include "../timer/timer.h"
#include "../timer/timer_window.h"
#include "../window_func.h"
#include "../window_gui.h"
#include "../zoom_func.h"

#include "../widgets/banking_widget.h"
#include "../widgets/deal_widget.h"
#include "../widgets/stock_widget.h"
#include "../widgets/toolbar_widget.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Upstream's founding of a company (company_cmd.cpp), declared there for its other callers in the
 * same way (openttd.cpp, afterload.cpp).
 * @param is_ai Whether the company is an AI company.
 * @param company The slot to found it in; invalid for the first free one.
 * @return The new company.
 */
extern Company *DoStartupNewCompany(bool is_ai, CompanyID company);

/** Real time between two steps of the screenshot tour: one to show a window, one to take its picture. */
static constexpr std::chrono::milliseconds TOUR_STEP_INTERVAL{250};
/** How much the tour enlarges the stock exchange to check resizing, in pixels at 1x zoom. */
static constexpr int TOUR_RESIZE_X = 160;
/** Extra intervals the tour waits before taking a screenshot of a news item, which slides in from the bottom. */
static constexpr uint TOUR_NEWS_WAITS = 8;
/** How many rows the tour adds to the stock exchange to check resizing. */
static constexpr int TOUR_RESIZE_ROWS = 4;

/** The window classes of the corporate layer. */
static constexpr WindowClass CORPORATE_WINDOW_CLASSES[] = {WC_CORPORATE_ORDER, WC_COMPANY_SHARES, WC_STOCK_EXCHANGE, WC_ECONOMIC_CLIMATE, WC_FOUNDERS_LEAGUE, WC_BANKING, WC_BALANCE_SHEET,
		WC_TAKEOVERS, WC_COMPANY_LOANS, WC_AUCTIONS};

/** Close every window of the corporate layer, the dropdown menus and the news. */
static void CloseCorporateWindows()
{
	for (WindowClass cls : CORPORATE_WINDOW_CLASSES) CloseWindowByClass(cls);
	CloseWindowByClass(WC_DROPDOWN_MENU);
	CloseWindowByClass(WC_NEWS_WINDOW);
}

/** Clear the screen for a screenshot: also error messages, script debug windows (a loaded AI may fail to continue) and the finances a new year opens. */
static void ClearTourScreen()
{
	CloseCorporateWindows();
	CloseWindowByClass(WC_ERRMSG);
	CloseWindowByClass(WC_SCRIPT_DEBUG);
	CloseWindowByClass(WC_FINANCES);
}

/**
 * Parse a company id as the console shows them (company 1 is CompanyID 0), or "me" for the local company.
 * @param arg The argument.
 * @return The company, if it exists.
 */
static std::optional<CompanyID> ParseCorporateConsoleCompany(std::string_view arg)
{
	if (arg == "me") return Company::IsValidID(_local_company) ? std::optional<CompanyID>{_local_company} : std::nullopt;
	const std::optional<uint32_t> number = ParseInteger(arg);
	if (!number.has_value() || *number < 1 || *number > MAX_COMPANIES) return std::nullopt;
	const CompanyID company{static_cast<CompanyID::BaseType>(*number - 1)};
	if (!Company::IsValidID(company)) return std::nullopt;
	return company;
}

/** Console names of the orders, in #StockOrder order. */
static constexpr std::array<std::string_view, to_underlying(StockOrder::End)> STOCK_ORDER_NAMES{"ipo", "issue", "buyback", "inject", "dividend", "buy", "sell", "merge"};

/**
 * Parse the name of an order.
 * @param arg The argument.
 * @return The order, if the name is known.
 */
static std::optional<StockOrder> ParseStockOrder(std::string_view arg)
{
	for (size_t i = 0; i < STOCK_ORDER_NAMES.size(); i++) {
		if (arg == STOCK_ORDER_NAMES[i]) return static_cast<StockOrder>(i);
	}
	return std::nullopt;
}

/**
 * Click a widget of a window, as the player would.
 * @param cls The window's class.
 * @param number The window's number.
 * @param widget The widget.
 */
static void ClickCorporateWidget(WindowClass cls, WindowNumber number, WidgetID widget)
{
	Window *w = FindWindowById(cls, number);
	if (w == nullptr || w->GetWidget<NWidgetBase>(widget) == nullptr) return;
	const Rect r = w->GetWidget<NWidgetBase>(widget)->GetCurrentRect();
	w->OnClick({r.left + r.Width() / 2, r.top + r.Height() / 2}, widget, 1);
}

/* The screenshot tour. */

/** One step of the screenshot tour. */
struct TourStep {
	std::string name; ///< Name of its screenshot.
	std::function<void()> show; ///< Shows what the screenshot is of.
	uint waits = 0; ///< Further intervals to wait before the screenshot, for windows that slide in.
};

/** The screenshot tour in progress. */
struct Tour {
	std::vector<TourStep> steps{}; ///< The steps; empty while no tour runs.
	size_t next = 0; ///< The step to show next.
	bool shown = false; ///< Whether the current step is shown and waits for its screenshot.
	uint waits = 0; ///< Intervals still to wait before the screenshot of the current step.
};

/** The screenshot tour, if one runs. */
static Tour _tour;

/**
 * Find a rival of the local company for the tour: one it holds shares in, else a listed one, else any.
 * @return The rival, or invalid when the local company is alone.
 */
static CompanyID FindTourRival()
{
	CompanyID listed = CompanyID::Invalid();
	CompanyID any = CompanyID::Invalid();
	for (const Company *c : Company::Iterate()) {
		if (c->index == _local_company) continue;
		if (GetStockShareholders(c->index).companies[_local_company.base()] > 0) return c->index;
		if (listed == CompanyID::Invalid() && GetStockQuote(c->index).listed) listed = c->index;
		if (any == CompanyID::Invalid()) any = c->index;
	}
	return listed != CompanyID::Invalid() ? listed : any;
}

/**
 * Find a company that may go public now, to show the dialog of a possible listing.
 * @return The company, or invalid when none may.
 */
static CompanyID FindListableCompany()
{
	for (const Company *c : Company::Iterate()) {
		if (!GetStockQuote(c->index).listed && !GetStockCapitalActionRange(c->index, StockCapitalAction::Ipo, StockQueryBasis::LastValuation).IsEmpty()) return c->index;
	}
	return CompanyID::Invalid();
}

/** Console names of the banks, in #Lender order. */
static constexpr std::array<std::string_view, LENDER_COUNT> LENDER_CONSOLE_NAMES{"crown", "union", "meridian"};

/**
 * Parse the console name of a bank.
 * @param arg The argument.
 * @return The bank, if the name is known.
 */
static std::optional<Lender> ParseConsoleLender(std::string_view arg)
{
	for (size_t i = 0; i < LENDER_CONSOLE_NAMES.size(); i++) {
		if (arg == LENDER_CONSOLE_NAMES[i]) return static_cast<Lender>(i);
	}
	return std::nullopt;
}

/**
 * Open the banking window of a company on a tab.
 * @param company The company.
 * @param tab The tab's button.
 */
static void ShowBankingTab(CompanyID company, WidgetID tab)
{
	ShowBankingWindow(company);
	ClickCorporateWidget(WC_BANKING, company, tab);
}

/**
 * Add the steps of the banking windows to the screenshot tour: every tab and every order dialog of the
 * local company, its balance sheet and upstream's finance window, the same company seen by a rival, and
 * the advice items of credit.
 * @param add Adds a step.
 * @param own The local company.
 * @param rival A rival, or invalid.
 */
static void AddBankingTourSteps(const std::function<void(std::string_view, std::function<void()>, uint)> &add, CompanyID own, CompanyID rival)
{
	if (!Company::IsValidID(own) || !IsBankingEnabled()) return;
	static constexpr std::array<std::pair<std::string_view, WidgetID>, 5> TABS{{
		{"banking_rating", WID_BK_TAB_RATING}, {"banking_banks", WID_BK_TAB_BANKS}, {"banking_bonds", WID_BK_TAB_BONDS},
		{"banking_maturities", WID_BK_TAB_MATURITIES}, {"banking_distress", WID_BK_TAB_DISTRESS},
	}};
	for (const auto &[name, tab] : TABS) {
		if (tab == WID_BK_TAB_DISTRESS && GetInsolvencyStatus(own).rung == InsolvencyRung::Solvent && !GetInsolvencyStatus(own).in_distress && GetInsolvencyStatus(own).restructured_debt <= 0) continue;
		add(name, [own, tab] { ClearTourScreen(); ShowBankingTab(own, tab); }, 0);
	}
	auto banking = [own] { return FindWindowById(WC_BANKING, own); };
	for (Lender lender : {Lender::CrownSavings, Lender::UnionCommercial, Lender::MeridianCapital}) {
		for (BankAction action : {BankAction::Draw, BankAction::Repay}) {
			add(fmt::format("order_{}_{}", action == BankAction::Draw ? "draw" : "repay", LENDER_CONSOLE_NAMES[to_underlying(lender)]),
					[own, lender, action, banking] { ClearTourScreen(); ShowBankingTab(own, WID_BK_TAB_BANKS); ShowBankOrderWindow(banking(), own, lender, action); }, 0);
		}
	}
	add("order_issue_bond", [own, banking] { ClearTourScreen(); ShowBankingTab(own, WID_BK_TAB_BONDS); ShowBondOrderWindow(banking(), own, BondAction::Issue, BOND_TERMS_YEARS[1]); }, 0);
	const std::vector<BondInfo> bonds = GetCompanyBonds(own);
	if (!bonds.empty()) {
		const uint32_t bond = bonds.front().bond.id;
		add("order_redeem_bond", [own, bond, banking] { ClearTourScreen(); ShowBankingTab(own, WID_BK_TAB_BONDS); ShowBondOrderWindow(banking(), own, BondAction::Redeem, bond); }, 0);
	}
	const InsolvencyStatus status = GetInsolvencyStatus(own);
	if (status.rung == InsolvencyRung::Solvent || status.rung == InsolvencyRung::Arrears) {
		add("order_file", [own, banking] { ClearTourScreen(); ShowBankingTab(own, WID_BK_TAB_DISTRESS); ShowInsolvencyOrderWindow(banking(), own, InsolvencyAction::File, 0); }, 0);
	}
	for (const RestructuredLoanInfo &info : GetRestructuredLoans(own)) {
		if (info.loan.debtor != own) continue;
		const uint32_t loan = info.loan.id;
		add("order_repay_restructured", [own, loan, banking] { ClearTourScreen(); ShowBankingTab(own, WID_BK_TAB_DISTRESS); ShowInsolvencyOrderWindow(banking(), own, InsolvencyAction::RepayRestructured, loan); }, 0);
		break;
	}
	add("balance_sheet", [own] { ClearTourScreen(); ShowBalanceSheetWindow(own); }, 0);
	add("finances_balance_button", [own] { ClearTourScreen(); ShowCompanyFinances(own); }, 0);
	if (rival != CompanyID::Invalid()) {
		add("banking_seen_by_rival", [own, rival] { ClearTourScreen(); SetLocalCompany(rival); ShowBankingTab(own, WID_BK_TAB_BANKS); }, 0);
		add("banking_rival_rating", [own] { ClickCorporateWidget(WC_BANKING, own, WID_BK_TAB_RATING); }, 0);
		add("banking_back_to_own", [own] { ClearTourScreen(); SetLocalCompany(own); ShowBankingTab(own, WID_BK_TAB_RATING); }, 0);
	}
	for (uint sample = 0; sample < CREDIT_NEWS_SAMPLES; sample++) {
		add(fmt::format("credit_news_{}", sample), [sample] { ClearTourScreen(); PostCreditNewsSample(sample); }, TOUR_NEWS_WAITS);
	}
}

/* Deals between companies: finding their subjects for the console and the tour. */

/**
 * Find an open tender offer for a target, as the local company sees it.
 * @param target The target.
 * @param own True for the local company's own offer, false for the best offer (the first, best first).
 * @return The offer; zero for none.
 */
static uint32_t FindTenderOffer(CompanyID target, bool own)
{
	uint32_t best = 0;
	SharePrice best_price{0};
	for (const TenderOfferInfo &info : GetTenderOffers(_local_company)) {
		if (info.offer.target != target) continue;
		if (own && info.offer.bidder == _local_company) return info.offer.id;
		if (!own && info.offer.price > best_price) {
			best = info.offer.id;
			best_price = info.offer.price;
		}
	}
	return own ? 0 : best;
}

/**
 * Find a company with an open tender offer for it: the local company itself when it is a target, else
 * one it bids for, else any.
 * @return The target, or invalid when no offer is open.
 */
static CompanyID FindTenderTarget()
{
	CompanyID any = CompanyID::Invalid();
	CompanyID bid = CompanyID::Invalid();
	for (const TenderOfferInfo &info : GetTenderOffers(_local_company)) {
		if (info.offer.target == _local_company) return _local_company;
		if (info.offer.bidder == _local_company && bid == CompanyID::Invalid()) bid = info.offer.target;
		if (any == CompanyID::Invalid()) any = info.offer.target;
	}
	return bid != CompanyID::Invalid() ? bid : any;
}

/**
 * Find the local company's first offer of a loan addressed to it, or made by it.
 * @param received True for one addressed to it, false for one it made.
 * @return The offer; zero for none.
 */
static uint32_t FindLoanOffer(bool received)
{
	if (!Company::IsValidID(_local_company)) return 0;
	for (const LoanOfferInfo &info : GetLoanOffers(_local_company)) {
		if ((info.to == _local_company) == received) return info.id;
	}
	return 0;
}

/**
 * Find the local company's first loan between companies as borrower, or as lender.
 * @param borrowed True for one it owes, false for one it lent.
 * @return The loan; zero for none.
 */
static uint32_t FindCompanyLoan(bool borrowed)
{
	if (!Company::IsValidID(_local_company)) return 0;
	for (const CompanyLoanInfo &info : GetCompanyLoans(_local_company)) {
		if ((info.loan.borrower == _local_company) == borrowed) return info.loan.id;
	}
	return 0;
}

/**
 * Find the local company's first pledge to a bank.
 * @return The lien; zero for none.
 */
static uint32_t FindBankLien()
{
	if (!Company::IsValidID(_local_company)) return 0;
	for (const LienInfo &info : GetCompanyLiens(_local_company)) {
		if (info.lien.owner == _local_company && info.lien.creditor.kind == CreditorKind::Bank) return info.lien.id;
	}
	return 0;
}

/**
 * Find the first open auction.
 * @return The auction; zero for none.
 */
static uint32_t FindAuction()
{
	const std::vector<AuctionInfo> lots = GetAuctions(_local_company);
	return lots.empty() ? 0 : lots.front().id;
}

/**
 * Find the first company for sale.
 * @return The company, or invalid.
 */
static CompanyID FindCompanyForSale()
{
	const std::vector<CompanyForSale> sales = GetCompaniesForSale(_local_company);
	return sales.empty() ? CompanyID::Invalid() : sales.front().company;
}

/**
 * Find a company of which the local company holds less than an insider's stake, and one of which it holds
 * at least that much, to show both views of disclosure.
 * @param insider True for an insider's stake.
 * @return The company, or invalid.
 */
static CompanyID FindDisclosureSubject(bool insider)
{
	for (const Company *c : Company::Iterate()) {
		if (c->index == _local_company) continue;
		if (GetCompanyDisclosure(_local_company, c->index).IsFull() == insider) return c->index;
	}
	return CompanyID::Invalid();
}

/**
 * Add the steps of the windows of deals between companies to the screenshot tour: the Corporate menu, the
 * tender panel of every party (target, bidder, holder) with its orders, the Takeovers window, the loans
 * window with every order, the collateral tab with pledge and release, the auctions window with a bid and
 * a purchase, what an outsider and an insider see, the deal advice samples, and the windows as a spectator.
 * Steps whose subject the save does not have are left out.
 * @param add Adds a step.
 * @param own The local company.
 * @param rival A rival, or invalid.
 */
static void AddDealTourSteps(const std::function<void(std::string_view, std::function<void()>, uint)> &add, CompanyID own, CompanyID rival)
{
	add("toolbar_menu", [] { ClearTourScreen(); ClickCorporateWidget(WC_MAIN_TOOLBAR, 0, WID_TN_CORPORATE); }, 0);
	const CompanyID target = FindTenderTarget();
	if (target != CompanyID::Invalid()) {
		auto shares = [target] { return FindWindowById(WC_COMPANY_SHARES, target); };
		add("tender_panel", [target] { ClearTourScreen(); ShowCompanySharesWindow(target); }, 0);
		if (Company::IsValidID(own) && target != own) {
			const bool bids = FindTenderOffer(target, true) != 0;
			add(bids ? "order_tender_raise" : "order_tender_launch", [target, shares] {
				ClearTourScreen();
				ShowCompanySharesWindow(target);
				const uint32_t offer = FindTenderOffer(target, true);
				ShowTenderOrderWindow(shares(), target, offer != 0 ? TenderAction::Raise : TenderAction::Launch, offer);
			}, 0);
			add("order_tender_shares", [target, shares] { ClearTourScreen(); ShowCompanySharesWindow(target); ShowTenderOrderWindow(shares(), target, TenderAction::Tender, FindTenderOffer(target, false)); }, 0);
			if (bids) add("order_tender_withdraw", [target, shares] { ClearTourScreen(); ShowCompanySharesWindow(target); ShowTenderOrderWindow(shares(), target, TenderAction::Withdraw, FindTenderOffer(target, true)); }, 0);
		}
		if (target == own) {
			add("order_defend_inject", [own, shares] { ClearTourScreen(); ShowCompanySharesWindow(own); ShowStockOrderWindow(shares(), own, StockOrder::Inject); }, 0);
		}
	}
	add("takeovers", [] { ClearTourScreen(); ShowTakeoversWindow(); }, 0);
	if (Company::IsValidID(own) && IsBankingEnabled()) {
		auto loans = [] { return FindWindowById(WC_COMPANY_LOANS, 0); };
		add("loans", [] { ClearTourScreen(); ShowCompanyLoansWindow(FindLoanOffer(true)); }, 0);
		if (FindCompanyLoan(true) != 0) add("loans_borrowed", [] { ClearTourScreen(); ShowCompanyLoansWindow(FindCompanyLoan(true)); }, 0);
		add("order_loan_offer", [rival, loans] { ClearTourScreen(); ShowCompanyLoansWindow(); ShowCompanyLoanOrderWindow(loans(), CompanyLoanAction::Offer, 0, rival); }, 0);
		add("order_loan_request", [rival, loans] { ClearTourScreen(); ShowCompanyLoansWindow(); ShowCompanyLoanOrderWindow(loans(), CompanyLoanAction::Request, 0, rival); }, 0);
		if (FindLoanOffer(true) != 0) add("order_loan_accept", [loans] { ClearTourScreen(); ShowCompanyLoansWindow(); ShowCompanyLoanOrderWindow(loans(), CompanyLoanAction::Accept, FindLoanOffer(true), CompanyID::Invalid()); }, 0);
		if (FindCompanyLoan(true) != 0) add("order_loan_repay", [loans] { ClearTourScreen(); ShowCompanyLoansWindow(); ShowCompanyLoanOrderWindow(loans(), CompanyLoanAction::Repay, FindCompanyLoan(true), CompanyID::Invalid()); }, 0);
		auto banking = [own] { return FindWindowById(WC_BANKING, own); };
		add("banking_collateral", [own] { ClearTourScreen(); ShowBankingTab(own, WID_BK_TAB_COLLATERAL); }, 0);
		add("order_pledge", [own, banking] { ClearTourScreen(); ShowBankingTab(own, WID_BK_TAB_COLLATERAL); ShowCollateralOrderWindow(banking(), CollateralAction::Pledge, 0, CompanyID::Invalid()); }, 0);
		if (FindBankLien() != 0) add("order_release", [own, banking] { ClearTourScreen(); ShowBankingTab(own, WID_BK_TAB_COLLATERAL); ShowCollateralOrderWindow(banking(), CollateralAction::Release, FindBankLien(), CompanyID::Invalid()); }, 0);
		add("banking_banks_own", [own] { ClearTourScreen(); ShowBankingTab(own, WID_BK_TAB_BANKS); }, 0);
		add("order_draw_meridian_covenants", [own, banking] { ClearTourScreen(); ShowBankingTab(own, WID_BK_TAB_BANKS); ShowBankOrderWindow(banking(), own, Lender::MeridianCapital, BankAction::Draw); }, 0);
		auto auctions = [] { return FindWindowById(WC_AUCTIONS, 0); };
		add("auctions", [] { ClearTourScreen(); ShowAuctionsWindow(); }, 0);
		if (FindAuction() != 0) add("order_bid", [auctions] { ClearTourScreen(); ShowAuctionsWindow(); ShowAuctionBidWindow(auctions(), CollateralAction::Bid, FindAuction()); }, 0);
		if (FindCompanyForSale() != CompanyID::Invalid()) add("order_buy_company", [auctions] { ClearTourScreen(); ShowAuctionsWindow(); ShowBuyCompanyOrderWindow(auctions(), FindCompanyForSale()); }, 0);
	}
	/* Disclosure: a company the local company sees as an outsider, and one it holds an insider's stake in. */
	const CompanyID outsider = FindDisclosureSubject(false);
	const CompanyID insider = FindDisclosureSubject(true);
	if (outsider != CompanyID::Invalid() && IsBankingEnabled()) {
		add("outsider_banking", [outsider] { ClearTourScreen(); ShowBankingTab(outsider, WID_BK_TAB_BANKS); }, 0);
		add("outsider_rating", [outsider] { ClickCorporateWidget(WC_BANKING, outsider, WID_BK_TAB_RATING); }, 0);
		add("outsider_balance_sheet", [outsider] { ClearTourScreen(); ShowBalanceSheetWindow(outsider); }, 0);
		add("outsider_shares", [outsider] { ClearTourScreen(); ShowCompanySharesWindow(outsider); }, 0);
	}
	if (insider != CompanyID::Invalid() && IsBankingEnabled()) add("insider_banking", [insider] { ClearTourScreen(); ShowBankingTab(insider, WID_BK_TAB_BANKS); }, 0);
	if (Company::IsValidID(own) && rival != CompanyID::Invalid()) {
		for (uint sample = 0; sample < DEAL_NEWS_SAMPLES; sample++) {
			add(fmt::format("deal_news_{}", sample), [sample, rival] { ClearTourScreen(); PostDealNewsSample(sample, rival); }, TOUR_NEWS_WAITS);
		}
	}
	add("spectator_takeovers", [] { ClearTourScreen(); if (_local_company != COMPANY_SPECTATOR) SetLocalCompany(COMPANY_SPECTATOR); ShowTakeoversWindow(); }, 0);
	if (target != CompanyID::Invalid()) add("spectator_tender_panel", [target] { ClearTourScreen(); ShowCompanySharesWindow(target); }, 0);
	add("spectator_loans", [] { ClearTourScreen(); ShowCompanyLoansWindow(); }, 0);
	add("spectator_auctions", [] { ClearTourScreen(); ShowAuctionsWindow(); }, 0);
	add("back_to_own", [own] { ClearTourScreen(); if (Company::IsValidID(own)) SetLocalCompany(own); }, 0);
}

/**
 * Build the steps of the screenshot tour: the Corporate menu, every window, every order dialog of
 * the local company and of a rival, the listing of a company that may list, sample news, and the
 * windows as a spectator.
 * @param prefix Prefix of the screenshot names.
 * @return The steps.
 */
static std::vector<TourStep> BuildTour(const std::string &prefix, std::string_view kind)
{
	const bool banking_only = kind == "banking";
	const CompanyID own = _local_company;
	const CompanyID rival = FindTourRival();
	const CompanyID listable = FindListableCompany();
	std::vector<TourStep> steps;
	auto add = [&](std::string_view name, std::function<void()> show, uint waits = 0) {
		steps.push_back({fmt::format("{}{:02}_{}", prefix, steps.size() + 1, name), std::move(show), waits});
	};
	if (banking_only) {
		add("toolbar_menu", [] { ClearTourScreen(); ClickCorporateWidget(WC_MAIN_TOOLBAR, 0, WID_TN_CORPORATE); });
		AddBankingTourSteps(add, own, rival);
		return steps;
	}
	if (kind == "deals") {
		AddDealTourSteps(add, own, rival);
		return steps;
	}

	add("toolbar_menu", [] { ClearTourScreen(); ClickCorporateWidget(WC_MAIN_TOOLBAR, 0, WID_TN_CORPORATE); });
	add("exchange", [] { ClearTourScreen(); ShowStockExchangeWindow(); });
	add("exchange_by_price", [] { ClickCorporateWidget(WC_STOCK_EXCHANGE, 0, WID_SE_COLUMN_PRICE); });
	add("exchange_resized", [] {
		Window *w = FindWindowById(WC_STOCK_EXCHANGE, 0);
		/* Whole steps, as dragging the resize box gives: the list grows by rows. */
		if (w != nullptr) ResizeWindow(w, ScaleGUITrad(TOUR_RESIZE_X), w->resize.step_height * TOUR_RESIZE_ROWS);
	});
	if (Company::IsValidID(own)) {
		add("shares_own", [own] { ClearTourScreen(); ShowCompanySharesWindow(own); });
		add("shares_own_monthly", [own] { ClickCorporateWidget(WC_COMPANY_SHARES, own, WID_CS_CHART_MONTHLY); });
		/* A disabled button says why. Tooltips appear at the cursor, and only while it is in the game's window (which may be minimised): put it on the button, as hovering does. */
		add("tooltip_go_public", [own] {
			Window *w = FindWindowById(WC_COMPANY_SHARES, own);
			if (w == nullptr) return;
			const Rect r = w->GetWidget<NWidgetBase>(WID_CS_IPO)->GetCurrentRect();
			_cursor.pos = {w->left + (r.left + r.right) / 2, w->top + (r.top + r.bottom) / 2};
			_cursor.in_window = true;
			w->OnTooltip(_cursor.pos, WID_CS_IPO, TCC_NONE);
		});
		for (StockOrder order : {StockOrder::Ipo, StockOrder::Issue, StockOrder::Buyback, StockOrder::Inject, StockOrder::Dividend}) {
			add(fmt::format("order_{}", STOCK_ORDER_NAMES[to_underlying(order)]), [own, order] { ShowStockOrderWindow(FindWindowById(WC_COMPANY_SHARES, own), own, order); });
		}
		/* Upstream's finance window, whose loan interest line shows the Crown Savings Bank's variable rate. */
		add("finances", [own] { ClearTourScreen(); ShowCompanyFinances(own); });
	}
	if (rival != CompanyID::Invalid()) {
		add("shares_rival", [rival] { ClearTourScreen(); ShowCompanySharesWindow(rival); });
		if (Company::IsValidID(own)) {
			for (StockOrder order : {StockOrder::Buy, StockOrder::Sell, StockOrder::Merge}) {
				add(fmt::format("order_{}", STOCK_ORDER_NAMES[to_underlying(order)]), [rival, order] { ShowStockOrderWindow(FindWindowById(WC_COMPANY_SHARES, rival), rival, order); });
			}
		}
	}
	if (Company::IsValidID(own) && listable != CompanyID::Invalid()) {
		add("shares_listable", [listable] { ClearTourScreen(); SetLocalCompany(listable); ShowCompanySharesWindow(listable); });
		add("order_ipo_possible", [listable] { ShowStockOrderWindow(FindWindowById(WC_COMPANY_SHARES, listable), listable, StockOrder::Ipo); });
		add("shares_listable_spectated", [own, listable] { CloseWindowByClass(WC_CORPORATE_ORDER); SetLocalCompany(own); ShowCompanySharesWindow(listable); });
	}
	add("economy", [] { ClearTourScreen(); ShowEconomicClimateWindow(); });
	add("league", [] { ShowFoundersLeagueWindow(); });
	if (Company::IsValidID(own) && rival != CompanyID::Invalid()) {
		for (uint sample = 0; sample < STOCK_NEWS_SAMPLES; sample++) {
			add(fmt::format("news_{}", sample), [sample, rival] { ClearTourScreen(); PostStockNewsSample(sample, rival); }, TOUR_NEWS_WAITS);
		}
	}
	add("spectator_exchange", [] {
		ClearTourScreen();
		if (_local_company != COMPANY_SPECTATOR) SetLocalCompany(COMPANY_SPECTATOR);
		ShowStockExchangeWindow();
	});
	if (rival != CompanyID::Invalid()) add("spectator_shares", [rival] { ClearTourScreen(); ShowCompanySharesWindow(rival); });
	if (rival != CompanyID::Invalid() && IsBankingEnabled()) add("spectator_banking", [rival] { ClearTourScreen(); ShowBankingWindow(rival); });
	return steps;
}

/** Advance the screenshot tour: show a step, then take its screenshot; quit after the last one. Real time, so it also runs while the game is paused. */
static const IntervalTimer<TimerWindow> _tour_interval(TOUR_STEP_INTERVAL, [](auto) {
	if (_tour.steps.empty()) return;
	if (_tour.shown) {
		if (_tour.waits > 0) {
			_tour.waits--;
			return;
		}
		/* The confirmation of the previous screenshot would be in this one. */
		CloseWindowByClass(WC_ERRMSG);
		MakeScreenshot(SC_VIEWPORT, _tour.steps[_tour.next].name);
		_tour.shown = false;
		_tour.next++;
		return;
	}
	if (_tour.next >= _tour.steps.size()) {
		_tour = {};
		_exit_game = true;
		return;
	}
	CloseWindowByClass(WC_TOOLTIPS);
	_tour.steps[_tour.next].show();
	_tour.shown = true;
	_tour.waits = _tour.steps[_tour.next].waits;
});

/* The console command. */

/** Print the usage of the corporate console command. */
static void PrintCorporateHelp()
{
	IConsolePrint(CC_HELP, "Developer access to the windows of the corporate layer. Company ids as in the company list (company 1 is 1).");
	IConsolePrint(CC_HELP, "  corporate open exchange|economy|league        open a window");
	IConsolePrint(CC_HELP, "  corporate open shares <company>               open a company's shares window");
	IConsolePrint(CC_HELP, "  corporate open order <company> <order>        order dialog of the local company: ipo, issue, buyback, inject, dividend, buy, sell, merge");
	IConsolePrint(CC_HELP, "  corporate open banking <company> [<tab>]      a company's banking window: rating, banks, bonds, maturities, distress");
	IConsolePrint(CC_HELP, "  corporate open balance <company>              a company's balance sheet");
	IConsolePrint(CC_HELP, "  corporate open bank <company> crown|union|meridian draw|repay   a bank order of the local company");
	IConsolePrint(CC_HELP, "  corporate open bond <company> issue <years>|redeem <bond>       a bond order of the local company");
	IConsolePrint(CC_HELP, "  corporate open file|restructured <company>    file for restructuring, repay the restructured loan (local company)");
	IConsolePrint(CC_HELP, "  corporate open takeovers|loans|auctions [<offer>|<auction>]   the windows of deals (the local company's loans)");
	IConsolePrint(CC_HELP, "  corporate open tender <target> launch|raise|tender|untender|withdraw   a tender order of the local company");
	IConsolePrint(CC_HELP, "  corporate open loan offer|request [<company>] | accept|repay   a loan order of the local company (its first offer or loan)");
	IConsolePrint(CC_HELP, "  corporate open pledge|release|bid|unbid      a collateral or auction order of the local company (its first lien or lot)");
	IConsolePrint(CC_HELP, "  corporate open buy <company>                  buy a company the court offers (local company)");
	IConsolePrint(CC_HELP, "  corporate close                               close every corporate window");
	IConsolePrint(CC_HELP, "  corporate view <company>|spectator            play as another company or watch (single player, as the cheat does)");
	IConsolePrint(CC_HELP, "  corporate found                               a spectator founds a new company in the first free slot (single player)");
	IConsolePrint(CC_HELP, "  corporate rename <company> <name>             rename a company (single player)");
	IConsolePrint(CC_HELP, "  corporate give <company> <company> <money>|max  one company gives money to another, as players can (network: your own, 'me'); max: its cash beyond all its debts");
	IConsolePrint(CC_HELP, "  corporate money <company> <money>            upstream's money cheat for a company (single player)");
	IConsolePrint(CC_HELP, "  corporate drain <company>                    the money cheat takes all its cash (single player; a company that spends everything)");
	IConsolePrint(CC_HELP, "  corporate tour [<prefix> [banking|deals]]     screenshot every window (or the banking windows, or the deals) in turn into the screenshot folder, then quit");
	IConsolePrint(CC_HELP, "  corporate speed <percent>                     game speed, as fast forward sets it (also on a network server; 0 = as fast as it goes)");
}

/**
 * Open a window from the console.
 * @param argv The arguments after "open".
 * @return False when the usage should be shown.
 */
static bool ConCorporateOpen(std::span<std::string_view> argv)
{
	if (argv.empty()) return false;
	if (argv[0] == "exchange") { ShowStockExchangeWindow(); return true; }
	if (argv[0] == "economy") { ShowEconomicClimateWindow(); return true; }
	if (argv[0] == "league") { ShowFoundersLeagueWindow(); return true; }
	if (argv[0] == "takeovers") { ShowTakeoversWindow(); return true; }
	if (argv[0] == "loans" || argv[0] == "auctions") {
		const uint32_t select = argv.size() >= 2 ? ParseInteger<uint32_t>(argv[1]).value_or(0) : 0;
		if (argv[0] == "loans") {
			ShowCompanyLoansWindow(select);
		} else {
			ShowAuctionsWindow(select);
		}
		return true;
	}
	if (argv[0] == "loan" && !argv.empty() && argv.size() >= 2) {
		ShowCompanyLoansWindow();
		Window *loans = FindWindowById(WC_COMPANY_LOANS, 0);
		const std::optional<CompanyID> other = argv.size() >= 3 ? ParseCorporateConsoleCompany(argv[2]) : std::nullopt;
		if (argv[1] == "offer" || argv[1] == "request") {
			ShowCompanyLoanOrderWindow(loans, argv[1] == "offer" ? CompanyLoanAction::Offer : CompanyLoanAction::Request, 0, other.value_or(CompanyID::Invalid()));
		} else if (argv[1] == "accept") {
			ShowCompanyLoanOrderWindow(loans, CompanyLoanAction::Accept, FindLoanOffer(true), CompanyID::Invalid());
		} else if (argv[1] == "repay") {
			ShowCompanyLoanOrderWindow(loans, CompanyLoanAction::Repay, FindCompanyLoan(true), CompanyID::Invalid());
		} else {
			return false;
		}
		return true;
	}
	if (argv[0] == "pledge" || argv[0] == "release") {
		if (!Company::IsValidID(_local_company)) return true;
		ShowBankingTab(_local_company, WID_BK_TAB_COLLATERAL);
		ShowCollateralOrderWindow(FindWindowById(WC_BANKING, _local_company), argv[0] == "pledge" ? CollateralAction::Pledge : CollateralAction::Release, FindBankLien(), CompanyID::Invalid());
		return true;
	}
	if (argv[0] == "bid" || argv[0] == "unbid") {
		ShowAuctionsWindow();
		ShowAuctionBidWindow(FindWindowById(WC_AUCTIONS, 0), argv[0] == "bid" ? CollateralAction::Bid : CollateralAction::WithdrawBid, FindAuction());
		return true;
	}
	if (argv.size() < 2) return false;

	const std::optional<CompanyID> company = ParseCorporateConsoleCompany(argv[1]);
	if (!company.has_value()) {
		IConsolePrint(CC_ERROR, "Company '{}' does not exist.", argv[1]);
		return true;
	}
	if (argv[0] == "shares") {
		ShowCompanySharesWindow(*company);
		return true;
	}
	if (argv[0] == "banking") {
		static constexpr std::array<std::pair<std::string_view, WidgetID>, 5> TABS{{
			{"rating", WID_BK_TAB_RATING}, {"banks", WID_BK_TAB_BANKS}, {"bonds", WID_BK_TAB_BONDS}, {"maturities", WID_BK_TAB_MATURITIES}, {"distress", WID_BK_TAB_DISTRESS},
		}};
		ShowBankingWindow(*company);
		for (const auto &[name, tab] : TABS) {
			if (argv.size() >= 3 && argv[2] == name) ClickCorporateWidget(WC_BANKING, *company, tab);
		}
		return true;
	}
	if (argv[0] == "balance") {
		ShowBalanceSheetWindow(*company);
		return true;
	}
	if (argv[0] == "buy") {
		ShowAuctionsWindow();
		ShowBuyCompanyOrderWindow(FindWindowById(WC_AUCTIONS, 0), *company);
		return true;
	}
	if (argv[0] == "tender" && argv.size() >= 3) {
		static constexpr std::array<std::pair<std::string_view, TenderAction>, 5> ACTIONS{{
			{"launch", TenderAction::Launch}, {"raise", TenderAction::Raise}, {"tender", TenderAction::Tender}, {"untender", TenderAction::Untender}, {"withdraw", TenderAction::Withdraw},
		}};
		for (const auto &[name, action] : ACTIONS) {
			if (argv[2] != name) continue;
			ShowCompanySharesWindow(*company);
			const bool own = action == TenderAction::Raise || action == TenderAction::Withdraw;
			ShowTenderOrderWindow(FindWindowById(WC_COMPANY_SHARES, *company), *company, action, action == TenderAction::Launch ? 0 : FindTenderOffer(*company, own));
			return true;
		}
		return false;
	}
	if (argv[0] == "bank" && argv.size() >= 4) {
		const std::optional<Lender> lender = ParseConsoleLender(argv[2]);
		if (!lender.has_value() || (argv[3] != "draw" && argv[3] != "repay")) return false;
		ShowBankingTab(*company, WID_BK_TAB_BANKS);
		ShowBankOrderWindow(FindWindowById(WC_BANKING, *company), *company, *lender, argv[3] == "draw" ? BankAction::Draw : BankAction::Repay);
		return true;
	}
	if (argv[0] == "bond" && argv.size() >= 4) {
		const std::optional<uint32_t> subject = ParseInteger<uint32_t>(argv[3]);
		if (!subject.has_value() || (argv[2] != "issue" && argv[2] != "redeem")) return false;
		ShowBankingTab(*company, WID_BK_TAB_BONDS);
		ShowBondOrderWindow(FindWindowById(WC_BANKING, *company), *company, argv[2] == "issue" ? BondAction::Issue : BondAction::Redeem, *subject);
		return true;
	}
	if (argv[0] == "file" || argv[0] == "restructured") {
		ShowBankingWindow(*company);
		uint32_t loan = 0;
		for (const RestructuredLoanInfo &info : GetRestructuredLoans(*company)) {
			if (info.loan.debtor == *company && loan == 0) loan = info.loan.id;
		}
		ShowInsolvencyOrderWindow(FindWindowById(WC_BANKING, *company), *company, argv[0] == "file" ? InsolvencyAction::File : InsolvencyAction::RepayRestructured, loan);
		return true;
	}
	if (argv[0] == "order" && argv.size() >= 3) {
		const std::optional<StockOrder> order = ParseStockOrder(argv[2]);
		if (!order.has_value()) return false;
		ShowCompanySharesWindow(*company);
		ShowStockOrderWindow(FindWindowById(WC_COMPANY_SHARES, *company), *company, *order);
		return true;
	}
	return false;
}

/**
 * The console command "corporate".
 * @param argv The arguments.
 * @return False when the usage should be shown.
 */
static bool ConCorporate(std::span<std::string_view> argv)
{
	if (argv.size() < 2) {
		PrintCorporateHelp();
		return true;
	}
	const std::string_view verb = argv[1];

	if (verb == "open") {
		if (!ConCorporateOpen(argv.subspan(2))) PrintCorporateHelp();
		return true;
	}
	if (verb == "close") {
		CloseCorporateWindows();
		return true;
	}
	if (verb == "tour") {
		_tour = {};
		_tour.steps = BuildTour(argv.size() >= 3 ? std::string{argv[2]} : std::string{"magnate_"}, argv.size() >= 4 ? argv[3] : std::string_view{});
		IConsolePrint(CC_INFO, "Screenshot tour of {} steps started; the game quits when it is done.", _tour.steps.size());
		return true;
	}

	if (verb == "speed" && argv.size() >= 3) {
		/* The server sets the pace of a network game and the clients follow its frames: the speed is no game state, so it cannot desync. */
		if (_networking && !_network_server) {
			IConsolePrint(CC_ERROR, "Only the server sets the speed of a network game.");
			return true;
		}
		const std::optional<uint32_t> percent = ParseInteger<uint32_t>(argv[2]);
		if (!percent.has_value() || *percent > UINT16_MAX) {
			IConsolePrint(CC_ERROR, "Usage: corporate speed <percent>, 100 is normal speed, 0 as fast as the computer can.");
			return true;
		}
		_game_speed = static_cast<uint16_t>(*percent);
		if (*percent == 0) {
			IConsolePrint(CC_INFO, "Game speed: as fast as the computer can.");
		} else {
			IConsolePrint(CC_INFO, "Game speed {}%.", *percent);
		}
		return true;
	}

	if (verb == "give" && argv.size() >= 5) {
		const std::optional<CompanyID> from = ParseCorporateConsoleCompany(argv[2]);
		const std::optional<CompanyID> to = ParseCorporateConsoleCompany(argv[3]);
		std::optional<int64_t> money = ParseInteger<int64_t>(argv[4]);
		/* "max": the most a company may give (CmdGiveMoney()): its cash beyond every debt and its escrow (M2 review; upstream kept back only its loan). */
		if (argv[4] == "max" && from.has_value()) {
			const Company *c = Company::Get(*from);
			money = static_cast<int64_t>(_settings_game.corporate.enabled ? c->money - GetTenderEscrow(c->index) - GetCompanyTotalDebt(c->index) : c->money - c->current_loan);
			if (*money <= 0) {
				IConsolePrint(CC_INFO, "Company {} has nothing to give.", from->base() + 1);
				return true;
			}
		}
		if (!from.has_value() || !to.has_value() || !money.has_value()) {
			IConsolePrint(CC_ERROR, "Usage: corporate give <company> <company> <money>|max.");
			return true;
		}
		/* Upstream's own command, which every player may post: in a network game a client gives only its own company's money. */
		if (_networking && *from != _local_company) {
			IConsolePrint(CC_ERROR, "In a network game you give only your own company's money ('me').");
			return true;
		}
		AutoRestoreBackup cur_company(_current_company, *from);
		if (!Command<CMD_GIVE_MONEY>::Post(STR_ERROR_CAN_T_GIVE_MONEY, Money{*money}, *to)) IConsolePrint(CC_ERROR, "Command failed.");
		return true;
	}

	if (_networking) {
		IConsolePrint(CC_ERROR, "'corporate {}' is available in single player only.", verb);
		return true;
	}
	if (verb == "view" && argv.size() >= 3) {
		/* As the cheat, from the interface only: inside the game loop (a scheduled script) the current company is not the local one. */
		if (_current_company != _local_company) {
			IConsolePrint(CC_ERROR, "'corporate view' works from the console or scripts/game_start.scr, not from a scheduled script.");
			return true;
		}
		if (argv[2] == "spectator") {
			SetLocalCompany(COMPANY_SPECTATOR);
			return true;
		}
		const std::optional<CompanyID> company = ParseCorporateConsoleCompany(argv[2]);
		if (!company.has_value()) {
			IConsolePrint(CC_ERROR, "Company '{}' does not exist.", argv[2]);
			return true;
		}
		SetLocalCompany(*company);
		return true;
	}
	if (verb == "found") {
		/* What loading a single-player game without a human company does (AfterLoadGame()), for a
		 * player whose company was taken over and who stays a spectator when the game is loaded. */
		if (_current_company != _local_company) {
			IConsolePrint(CC_ERROR, "'corporate found' works from the console or scripts/game_start.scr, not from a scheduled script.");
			return true;
		}
		if (Company::IsValidID(_local_company)) {
			IConsolePrint(CC_ERROR, "You play a company already; 'corporate view spectator' first.");
			return true;
		}
		if (!Company::CanAllocateItem()) {
			IConsolePrint(CC_ERROR, "Every company slot is taken.");
			return true;
		}
		Company *c = DoStartupNewCompany(false, CompanyID::Invalid());
		c->settings = _settings_client.company;
		SetLocalCompany(c->index);
		IConsolePrint(CC_INFO, "Founded company {}.", c->index.base() + 1);
		return true;
	}
	if (verb == "rename" && argv.size() >= 4) {
		const std::optional<CompanyID> company = ParseCorporateConsoleCompany(argv[2]);
		if (!company.has_value()) {
			IConsolePrint(CC_ERROR, "Company '{}' does not exist.", argv[2]);
			return true;
		}
		AutoRestoreBackup cur_company(_current_company, *company);
		if (!Command<CMD_RENAME_COMPANY>::Post(STR_ERROR_CAN_T_CHANGE_COMPANY_NAME, std::string{argv[3]})) IConsolePrint(CC_ERROR, "Command failed (names have at most 31 characters).");
		return true;
	}
	if (verb == "money" && argv.size() >= 4) {
		/* Upstream's money cheat, as the cheat window posts it: a sandbox for test scenarios that need a rich company. */
		const std::optional<CompanyID> company = ParseCorporateConsoleCompany(argv[2]);
		const std::optional<int64_t> money = ParseInteger<int64_t>(argv[3]);
		if (!company.has_value() || !money.has_value() || _networking) {
			IConsolePrint(CC_ERROR, "Usage: corporate money <company> <money> (single player).");
			return true;
		}
		AutoRestoreBackup cur_company(_current_company, *company);
		if (!Command<CMD_MONEY_CHEAT>::Post(Money{*money})) IConsolePrint(CC_ERROR, "Command failed.");
		return true;
	}
	if (verb == "drain" && argv.size() >= 3) {
		/* Upstream's money cheat takes the company's whole cash: test scenarios of companies in trouble (a company in arrears may not give money away). */
		const std::optional<CompanyID> company = ParseCorporateConsoleCompany(argv[2]);
		if (!company.has_value() || _networking) {
			IConsolePrint(CC_ERROR, "Usage: corporate drain <company> (single player).");
			return true;
		}
		const Money cash = Company::Get(*company)->money;
		if (cash <= 0) {
			IConsolePrint(CC_INFO, "Company {} has no cash.", company->base() + 1);
			return true;
		}
		AutoRestoreBackup cur_company(_current_company, *company);
		if (!Command<CMD_MONEY_CHEAT>::Post(-cash)) IConsolePrint(CC_ERROR, "Command failed.");
		return true;
	}
	PrintCorporateHelp();
	return true;
}

/** Register the console command of the corporate windows. */
void RegisterCorporateGuiConsoleCommands()
{
	IConsole::CmdRegister("corporate", ConCorporate);
}
