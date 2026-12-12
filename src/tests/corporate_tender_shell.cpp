/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_tender_shell.cpp Tests of tender offers with real companies: the command (test run
 * against execution, the actor is always the company posting it), the escrow upstream cannot spend
 * (GetAvailableMoney(), CheckCompanyHasMoney()), trading suspended in the target, the queries, the close
 * through the subsystem; and the insolvency rule that sells a company's free holdings before its default.
 */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../company_base.h"
#include "../company_func.h"
#include "../core/backup_type.hpp"
#include "../corporate/bank_base.h"
#include "../corporate/bank_func.h"
#include "../corporate/corporate_hooks.h"
#include "../corporate/credit_func.h"
#include "../corporate/debt_base.h"
#include "../corporate/insolvency_base.h"
#include "../corporate/stock_base.h"
#include "../corporate/stock_cmd.h"
#include "../corporate/tender_base.h"
#include "../corporate/tender_cmd.h"
#include "../corporate/tender_func.h"
#include "../settings_type.h"
#include "../timer/timer_game_economy.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Found a company with three years of steady profits.
 * @param cash Its cash.
 * @param quarterly_profit Its profit per quarter.
 * @return The company.
 */
static Company *FoundTenderTestCompany(Money cash, Money quarterly_profit)
{
	Company *c = new Company();
	c->money = cash;
	c->max_loan = 500'000;
	c->num_valid_stat_ent = 12;
	for (CompanyEconomyEntry &quarter : c->old_economy) {
		quarter.income = quarterly_profit * 2;
		quarter.expenses = -quarterly_profit;
	}
	CorporateOnCompanyCreated(c->index);
	return c;
}

/**
 * List a company with a public float, as an IPO would have, and value it.
 * @param company The company.
 * @param public_shares The float besides the founder's shares.
 */
static void ListTenderTestCompany(CompanyID company, int64_t public_shares)
{
	StockIssuer &issuer = _stock_market.issuers.Get(company);
	issuer.listed = true;
	issuer.public_shares = ShareCount{public_shares};
	issuer.total_shares = issuer.founder_shares + issuer.public_shares;
	RevalueStockCompanyNow(company);
}

/**
 * Move shares of a company from the float to a holder.
 * @param holder The holder.
 * @param issuer The company.
 * @param shares The shares.
 */
static void GiveTenderTestShares(CompanyID holder, CompanyID issuer, int64_t shares)
{
	StockIssuer &target = _stock_market.issuers.Get(issuer);
	target.public_shares -= ShareCount{shares};
	target.holdings[holder] += ShareCount{shares};
}

/**
 * Run the tender command as the command framework does: the test run, then the execution.
 * @param company The acting company.
 * @param request The action (its actor is ignored: the company acts).
 * @return The result of the execution, or the test run's error.
 */
static CommandCost RunTenderCommand(CompanyID company, const TenderRequest &request)
{
	AutoRestoreBackup cur_company(_current_company, company);
	const CommandCost test = CmdTenderOffer(DoCommandFlags{}, request.action, request.offer, request.target, request.price, request.shares, request.condition, request.lender, request.borrow);
	if (test.Failed()) return test;
	const CommandCost exec = CmdTenderOffer(DoCommandFlags{DoCommandFlag::Execute}, request.action, request.offer, request.target, request.price, request.shares, request.condition, request.lender, request.borrow);
	CHECK(exec.Succeeded());
	CHECK(exec.GetCost() == 0);
	return exec;
}

/** Saves and restores what the shell tests change. */
struct TenderShellBackup {
	CorporateSettings settings = _settings_game.corporate; ///< The corporate settings.
	TimerGameEconomy::Date date = TimerGameEconomy::date; ///< The economy date.

	/** Prepare a game with the corporate layer, the stock exchange and banking on. */
	TenderShellBackup()
	{
		CorporateOnInitializeGame();
		_settings_game.corporate = {};
		_settings_game.corporate.enabled = true;
		_settings_game.corporate.stock_exchange = true;
		_settings_game.corporate.banking = true;
		_settings_game.corporate.company_loans = true;
		TimerGameEconomy::date = TimerGameEconomy::ConvertYMDToDate(TimerGameEconomy::Year{2000}, 0, 15);
	}

	/** Restore everything. */
	~TenderShellBackup()
	{
		_settings_game.corporate = this->settings;
		TimerGameEconomy::date = this->date;
		CorporateOnInitializeGame();
	}
};

TEST_CASE("Tender shell - the command, the escrow upstream cannot spend, suspended trading and the close", "[corporate]")
{
	TenderShellBackup backup;
	REQUIRE(Company::CanAllocateItem(3));
	Company *bidder = FoundTenderTestCompany(3'000'000, 200'000);
	Company *target = FoundTenderTestCompany(500'000, 50'000);
	Company *holder = FoundTenderTestCompany(500'000, 50'000);
	ListTenderTestCompany(target->index, 15'000);
	GiveTenderTestShares(bidder->index, target->index, 6'500);
	GiveTenderTestShares(holder->index, target->index, 2'000);

	const SharePrice market = _stock_market.Get(target->index).GetUndisturbedPrice();
	TenderRequest launch;
	launch.action = TenderAction::Launch;
	launch.target = target->index;
	launch.price = ScaleSharePrice(market, BasisPoints{12'500}, Rounding::Up);
	launch.shares = ShareCount{8'500};
	launch.condition = BasisPoints{5'000};

	/* The holder has too small a stake to put the target in play; the bidder may. */
	CHECK(RunTenderCommand(holder->index, launch).GetErrorMessage() == STR_ERROR_TENDER_STAKE_TOO_SMALL);
	const TenderPreview preview = PreviewTenderAction(bidder->index, launch);
	REQUIRE(preview.quote.IsAllowed());
	CHECK(preview.acceptance.expected > 0);
	CHECK(preview.stake_before == BasisPoints{2'600});
	CHECK(preview.stake_if_filled == BasisPoints{6'000});
	CHECK(preview.financing_limits[to_underlying(Lender::MeridianCapital)] > 0);
	CHECK(preview.financing_limits[to_underlying(Lender::CrownSavings)] == 0);
	const Money money = bidder->money;
	REQUIRE(RunTenderCommand(bidder->index, launch).Succeeded());
	REQUIRE(_tender_book.offers.size() == 1);
	const uint32_t id = _tender_book.offers.front().id;
	const Money escrow = _tender_book.offers.front().escrow;
	CHECK(escrow == GetTenderConsideration(launch.price, launch.shares));

	/* The escrow stays in the bidder's cash but nothing may spend it, upstream's commands included. */
	CHECK(bidder->money == money - GetTenderAdviserFee(escrow));
	CHECK(GetAvailableMoney(bidder->index) == bidder->money - escrow);
	CHECK(CorporateGetReservedMoney(bidder->index) == escrow);
	{
		AutoRestoreBackup cur_company(_current_company, bidder->index);
		CommandCost cost(EXPENSES_CONSTRUCTION, bidder->money - escrow + 1);
		CHECK_FALSE(CheckCompanyHasMoney(cost));
		CommandCost affordable(EXPENSES_CONSTRUCTION, bidder->money - escrow);
		CHECK(CheckCompanyHasMoney(affordable));
	}

	/* The target is in play: nobody trades it, it issues nothing, the queries show the offer. */
	CHECK(IsCompanyInTender(target->index));
	CHECK(QuoteStockTrade(holder->index, StockTradeAction::Sell, target->index, ShareCount{100}).refusal == StockRefusal::TenderOpen);
	CHECK(QuoteStockCapitalAction(target->index, StockCapitalAction::Issue, 100, StockQueryBasis::Now).refusal == StockRefusal::TenderOpen);
	const std::vector<TenderOfferInfo> offers = GetTenderOffers(holder->index);
	REQUIRE(offers.size() == 1);
	CHECK(offers.front().viewer_held == ShareCount{2'000});
	CHECK(offers.front().viewer_free == ShareCount{2'000});
	CHECK(offers.front().best);
	const TenderDefenceCosts defence = GetTenderDefenceCosts(target->index);
	CHECK(defence.in_play);
	CHECK(defence.best_bidder == bidder->index);
	CHECK(defence.issue_refusal == StockRefusal::TenderOpen);

	/* Only the company posting the command acts: the bidder cannot tender the holder's shares. */
	TenderRequest tender;
	tender.action = TenderAction::Tender;
	tender.offer = id;
	tender.shares = ShareCount{2'000};
	CHECK(RunTenderCommand(bidder->index, tender).GetErrorMessage() == STR_ERROR_TENDER_IS_BIDDER);
	REQUIRE(RunTenderCommand(holder->index, tender).Succeeded());
	const TenderHolderView view = GetTenderHolderView(holder->index, id);
	CHECK(view.tendered == ShareCount{2'000});
	CHECK(view.proceeds_if_filled == GetSharesValue(ShareCount{2'000}, launch.price, Rounding::Down));
	TenderRequest untender;
	untender.action = TenderAction::Untender;
	untender.offer = id;
	REQUIRE(RunTenderCommand(holder->index, untender).Succeeded());
	CHECK(_tender_book.offers.front().tendered[holder->index] == ShareCount{0});
	REQUIRE(RunTenderCommand(holder->index, tender).Succeeded());
	/* With the holder's shares control is within reach: the market prices the target towards the offer. */
	CHECK(GetTenderOffers(holder->index).front().quoted_price > market);
	CHECK(GetTenderOffers(holder->index).front().success_chance == BASIS_POINTS_FULL);

	/* The close, on its day, through the subsystem. */
	TimerGameEconomy::date = _tender_book.offers.front().closes;
	const Money holder_money = holder->money;
	_tender_subsystem.economy_month();
	CHECK(_tender_book.offers.empty());
	CHECK(CorporateGetReservedMoney(bidder->index) == 0);
	CHECK(_stock_market.Get(target->index).holdings[holder->index] == ShareCount{0});
	CHECK(holder->money == holder_money + GetSharesValue(ShareCount{2'000}, launch.price, Rounding::Down));
	CHECK(_stock_market.Get(target->index).holdings[bidder->index] > ShareCount{8'500});
	CHECK(_stock_market.Get(target->index).GetSettledPrice() == _stock_market.Get(target->index).GetUndisturbedPrice());
	CHECK_FALSE(_stock_market.FindInconsistency().has_value());

	delete holder;
	delete target;
	delete bidder;
}

TEST_CASE("Tender shell - a target that files for restructuring ends the offers for it, their financing repaid", "[corporate]")
{
	TenderShellBackup backup;
	REQUIRE(Company::CanAllocateItem(3));
	Company *bidder = FoundTenderTestCompany(3'000'000, 200'000);
	Company *target = FoundTenderTestCompany(500'000, 50'000);
	Company *holder = FoundTenderTestCompany(500'000, 50'000);
	ListTenderTestCompany(target->index, 15'000);
	GiveTenderTestShares(bidder->index, target->index, 6'500);
	GiveTenderTestShares(holder->index, target->index, 2'000);

	/* A leveraged offer for the target, which a holder tendered to. */
	TenderRequest launch;
	launch.action = TenderAction::Launch;
	launch.target = target->index;
	launch.price = ScaleSharePrice(_stock_market.Get(target->index).GetUndisturbedPrice(), BasisPoints{12'500}, Rounding::Up);
	launch.shares = ShareCount{8'500};
	launch.lender = Lender::MeridianCapital;
	launch.borrow = 100'000;
	REQUIRE(RunTenderCommand(bidder->index, launch).Succeeded());
	REQUIRE(_tender_book.offers.size() == 1);
	TenderRequest tender;
	tender.action = TenderAction::Tender;
	tender.offer = _tender_book.offers.front().id;
	tender.shares = ShareCount{2'000};
	REQUIRE(RunTenderCommand(holder->index, tender).Succeeded());
	const BankFacility &meridian = _credit_market.Get(bidder->index).facilities[to_underlying(Lender::MeridianCapital)];
	REQUIRE(meridian.drawn >= 100'000);

	/* The target falls into arrears (an overdraft beyond what the Crown lends) and files: it is before the court, so every offer for it ends. */
	target->money = -650'000;
	REQUIRE(IsCompanyInArrears(target->index));
	ExecuteInsolvencyAction(target->index, InsolvencyAction::File, 0, 0);
	REQUIRE(GetCompanyCourtRestriction(target->index) == CourtRestriction::Probation);
	CHECK(_tender_book.offers.empty());
	CHECK_FALSE(IsCompanyInTender(target->index));
	CHECK(CorporateGetReservedMoney(bidder->index) == 0);
	/* Not the bidder's doing: no cost, no wait, and the bank's financing repaid from the escrow. */
	CHECK(meridian.drawn == 0);
	CHECK(GetTenderCooldownEnd(bidder->index, target->index) == TimerGameEconomy::Date{});
	/* Nothing changed hands: the holder keeps its shares. */
	CHECK(_stock_market.Get(target->index).holdings[holder->index] == ShareCount{2'000});
	CHECK(_stock_market.Get(target->index).holdings[bidder->index] == ShareCount{6'500});
	CHECK_FALSE(_stock_market.FindInconsistency().has_value());
	CHECK_FALSE(_tender_book.FindInconsistency().has_value());

	delete holder;
	delete target;
	delete bidder;
}

TEST_CASE("Tender shell - a company in arrears sells its free holdings before its default", "[corporate]")
{
	TenderShellBackup backup;
	REQUIRE(Company::CanAllocateItem(2));
	Company *debtor = FoundTenderTestCompany(0, 20'000);
	Company *issuer = FoundTenderTestCompany(1'000'000, 100'000);
	ListTenderTestCompany(issuer->index, 15'000);
	GiveTenderTestShares(debtor->index, issuer->index, 5'000);
	/* It owes Union, is two months in arrears, and holds shares worth far more than it owes. */
	CompanyCredit &credit = _credit_market.companies.Get(debtor->index);
	credit.facilities[to_underlying(Lender::UnionCommercial)].drawn = 30'000;
	credit.facilities[to_underlying(Lender::UnionCommercial)].arrears = 5'000;
	credit.record.in_arrears = true;
	credit.record.arrears_months = CREDIT_DEFAULT_GRACE_MONTHS - 1;
	REQUIRE(GetStockHoldingsMarketValue(debtor->index) > 30'000);

	SellHoldingsBeforeDefault(debtor->index);
	/* Some shares were sold to the public, enough to pay what falls due; the rest it keeps. */
	const ShareCount left = _stock_market.Get(issuer->index).holdings[debtor->index];
	CHECK(left < ShareCount{5'000});
	CHECK(left > ShareCount{0});
	CHECK(debtor->money > 5'000);
	CHECK_FALSE(_stock_market.FindInconsistency().has_value());

	/* A company not yet at its last month of grace keeps its shares. */
	credit.record.arrears_months = 0;
	SellHoldingsBeforeDefault(debtor->index);
	CHECK(_stock_market.Get(issuer->index).holdings[debtor->index] == left);

	delete issuer;
	delete debtor;
}
