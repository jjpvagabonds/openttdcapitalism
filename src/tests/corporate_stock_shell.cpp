/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_stock_shell.cpp Tests of the stock exchange's shell with real companies: the
 * commands (test run against execution), the ledger bookings, the queries, upstream's company value
 * and the merger through upstream's acquisition.
 */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../company_base.h"
#include "../company_func.h"
#include "../core/backup_type.hpp"
#include "../corporate/corporate_hooks.h"
#include "../corporate/ledger_func.h"
#include "../corporate/stock_base.h"
#include "../corporate/stock_cmd.h"
#include "../corporate/stock_func.h"
#include "../economy_cmd.h"
#include "../settings_type.h"

#include "../table/strings.h"
#include "../timer/timer_game_economy.h"

#include "../safeguards.h"

/**
 * Found a company with three years of accounts.
 * @param cash Its cash.
 * @param loan Its loan.
 * @param quarterly_profit Its profit per quarter.
 * @return The company.
 */
static Company *FoundTestCompany(Money cash, Money loan, Money quarterly_profit)
{
	Company *c = new Company();
	c->money = cash;
	c->current_loan = loan;
	c->num_valid_stat_ent = 12;
	for (CompanyEconomyEntry &quarter : c->old_economy) {
		quarter.income = quarterly_profit * 2;
		quarter.expenses = -quarterly_profit;
	}
	CorporateOnCompanyCreated(c->index);
	return c;
}

/**
 * Run a command's test run and execution as the command framework does, and check that the test predicted the result.
 * @param company The acting company.
 * @param command Calls the command with the given flags.
 * @return The result of the execution.
 */
template <typename TCommand>
static CommandCost RunCommand(CompanyID company, TCommand &&command)
{
	AutoRestoreBackup cur_company(_current_company, company);
	const CommandCost test = command(DoCommandFlags{});
	if (test.Failed()) return test;
	const CommandCost exec = command(DoCommandFlags{DoCommandFlag::Execute});
	CHECK(exec.Succeeded());
	CHECK(exec.GetCost() == test.GetCost());
	CHECK(exec.GetCost() == 0);
	return exec;
}

/**
 * Amount of a ledger category in the current year.
 * @param company The company.
 * @param category The category.
 * @return The amount.
 */
static Money LedgerAmount(CompanyID company, LedgerCategory category)
{
	return GetCompanyLedger(company).years[0].amounts[to_underlying(category)];
}

TEST_CASE("Stock shell - commands, ledger, queries and a merger through upstream's acquisition", "[corporate]")
{
	CorporateOnInitializeGame();
	const CorporateSettings settings_backup = _settings_game.corporate;
	_settings_game.corporate = {};
	REQUIRE(Company::CanAllocateItem(2));

	/* The acquirer first, so the target is never company 0 (the local company of the test binary). */
	Company *beta = FoundTestCompany(50'000'000, 300'000, 200'000);
	Company *alpha = FoundTestCompany(2'000'000, 500'000, 100'000);
	const CompanyID alpha_id = alpha->index;
	const CompanyID beta_id = beta->index;

	/* With the exchange closed, every action is refused and the founder's net worth is the private value:
	 * the book value of 1.5M and the earnings value (60 % of 400k a year at the neutral 12x) less the private discount. */
	CHECK(QuoteStockCapitalAction(alpha_id, StockCapitalAction::Ipo, 1'000).refusal == StockRefusal::ExchangeDisabled);
	CHECK(RunCommand(alpha_id, [](DoCommandFlags flags) { return CmdStockCapital(flags, StockCapitalAction::Ipo, 1'000); }).GetErrorMessage() == STR_ERROR_STOCK_EXCHANGE_DISABLED);
	CHECK(GetFounderNetWorth(alpha_id) == 1'500'000 + 2'880'000 - ApplyBasisPoints(2'880'000, STOCK_PRIVATE_COMPANY_DISCOUNT, Rounding::Up));

	_settings_game.corporate.enabled = true;
	_settings_game.corporate.stock_exchange = true;

	/* Upstream's hostile takeover is replaced by the exchange. */
	{
		AutoRestoreBackup cur_company(_current_company, beta_id);
		CHECK(CmdBuyCompany({}, alpha_id, true).GetErrorMessage() == STR_ERROR_STOCK_TAKEOVER_THROUGH_SHARES);
	}

	/* IPO: the quote predicts the cash, and the flows are in the ledger. */
	const StockRange ipo_range = GetStockCapitalActionRange(alpha_id, StockCapitalAction::Ipo);
	REQUIRE_FALSE(ipo_range.IsEmpty());
	const StockQuote ipo = QuoteStockCapitalAction(alpha_id, StockCapitalAction::Ipo, ipo_range.max);
	REQUIRE(ipo.IsAllowed());
	const Money alpha_money = alpha->money;
	REQUIRE(RunCommand(alpha_id, [&](DoCommandFlags flags) { return CmdStockCapital(flags, StockCapitalAction::Ipo, ipo_range.max); }).Succeeded());
	CHECK(alpha->money - alpha_money == ipo.cash);
	CHECK(LedgerAmount(alpha_id, LedgerCategory::ShareIssue) == ipo.value);
	CHECK(LedgerAmount(alpha_id, LedgerCategory::UnderwritingFees) == -ipo.fee);
	CHECK(alpha->cur_economy.expenses == -ipo.fee);
	CHECK(GetStockQuote(alpha_id).listed);
	CHECK(GetStockShareholders(alpha_id).public_float == ShareCount{ipo_range.max});

	/* Refusals come with their reason. */
	CHECK(RunCommand(alpha_id, [](DoCommandFlags flags) { return CmdStockCapital(flags, StockCapitalAction::Ipo, 1'000); }).GetErrorMessage() == STR_ERROR_STOCK_ALREADY_LISTED);
	CHECK(RunCommand(alpha_id, [&](DoCommandFlags flags) { return CmdStockTrade(flags, StockTradeAction::Buy, alpha_id, ShareCount{1}); }).GetErrorMessage() == STR_ERROR_STOCK_OWN_SHARES);
	CHECK(RunCommand(beta_id, [&](DoCommandFlags flags) { return CmdStockControl(flags, StockControlAction::Merge, alpha_id); }).GetErrorMessage() == STR_ERROR_STOCK_NO_CONTROL);
	CHECK(RunCommand(beta_id, [&](DoCommandFlags flags) { return CmdStockTrade(flags, StockTradeAction::Sell, alpha_id, ShareCount{1}); }).GetErrorMessage() == STR_ERROR_STOCK_NOT_ENOUGH_SHARES);

	/* Two follow-on issues put more than half of the shares outside the founder's hands. */
	for (int year = 0; year < 2; year++) {
		_stock_market.StartYear();
		const StockRange issue = GetStockCapitalActionRange(alpha_id, StockCapitalAction::Issue);
		REQUIRE_FALSE(issue.IsEmpty());
		REQUIRE(RunCommand(alpha_id, [&](DoCommandFlags flags) { return CmdStockCapital(flags, StockCapitalAction::Issue, issue.max); }).Succeeded());
	}

	/* Beta buys: cash and holdings move, upstream's company value counts the holding at market value. */
	const Money value_before = CalculateCompanyValue(beta);
	const StockRange buy_range = GetStockTradeRange(beta_id, StockTradeAction::Buy, alpha_id);
	const StockQuote buy = QuoteStockTrade(beta_id, StockTradeAction::Buy, alpha_id, ShareCount{buy_range.max});
	REQUIRE(buy.IsAllowed());
	REQUIRE(RunCommand(beta_id, [&](DoCommandFlags flags) { return CmdStockTrade(flags, StockTradeAction::Buy, alpha_id, ShareCount{buy_range.max}); }).Succeeded());
	CHECK(LedgerAmount(beta_id, LedgerCategory::ShareTrading) == -buy.value);
	CHECK(LedgerAmount(beta_id, LedgerCategory::BrokerFees) == -buy.fee);
	CHECK(CalculateCompanyValue(beta) - value_before == buy.cash + GetStockHoldingsMarketValue(beta_id));
	CHECK(GetStockHoldingsMarketValue(beta_id) == GetSharesValue(ShareCount{buy_range.max}, buy.price_after, Rounding::Down));
	REQUIRE(GetStockPortfolio(beta_id).size() == 1);
	CHECK(GetStockPortfolio(beta_id)[0].issuer == alpha_id);
	/* The monthly volume is used up until the next month, however many days pass. */
	_stock_subsystem.economy_day();
	CHECK(QuoteStockTrade(beta_id, StockTradeAction::Buy, alpha_id, ShareCount{1}).refusal == StockRefusal::MonthlyVolumeExceeded);

	/* Dividends at the quarter: Beta's part is operating income, the founder's part is banked. */
	REQUIRE(RunCommand(alpha_id, [](DoCommandFlags flags) { return CmdStockCapital(flags, StockCapitalAction::SetDividend, SHARE_PRICE_SCALE); }).Succeeded());
	const Money beta_income = beta->cur_economy.income;
	_stock_subsystem.economy_quarter();
	CHECK(LedgerAmount(beta_id, LedgerCategory::DividendsReceived) == Money{buy_range.max});
	CHECK(beta->cur_economy.income - beta_income == Money{buy_range.max});
	CHECK(GetFounderFortune(alpha_id) == Money{STOCK_FOUNDER_SHARES.base()});

	/* Beta builds control month by month. (Executing the merger needs upstream's acquisition, whose news
	 * formats company names; without a language pack that does not return, so the headless game
	 * verifies the execution, see DEV_NOTES.md.) */
	const ShareCount total = GetStockShareholders(alpha_id).total;
	for (int month = 0; month < 100 && GetStockShareholders(alpha_id).companies[beta_id.base()].base() * 2 <= total.base(); month++) {
		_stock_subsystem.economy_day();
		_stock_subsystem.economy_month();
		const StockRange range = GetStockTradeRange(beta_id, StockTradeAction::Buy, alpha_id);
		REQUIRE_FALSE(range.IsEmpty());
		REQUIRE(RunCommand(beta_id, [&](DoCommandFlags flags) { return CmdStockTrade(flags, StockTradeAction::Buy, alpha_id, ShareCount{range.max}); }).Succeeded());
	}
	REQUIRE(GetStockStakeLevel(beta_id, alpha_id) == StakeLevel::Control);
	REQUIRE(GetStockPriceHistory(alpha_id, StockHistoryPeriod::Daily).size() > 0);

	/* The merger quote: everyone but Beta bought out at no less than the market price plus the premium. */
	const StockQuote merger = QuoteStockMerger(beta_id, alpha_id);
	REQUIRE(merger.IsAllowed());
	CHECK(merger.price >= ScaleSharePrice(GetStockQuote(alpha_id).price, BASIS_POINTS_FULL + STOCK_MERGER_PREMIUM, Rounding::Up));
	CHECK(merger.shares == total - GetStockShareholders(alpha_id).companies[beta_id.base()]);
	CHECK(merger.cash == -merger.value);
	CHECK(QuoteStockMerger(alpha_id, beta_id).refusal == StockRefusal::NotListed);
	CHECK(_stock_market.FindInconsistency() == std::nullopt);

	/* Closing a company retires its founder with the fortune; Beta's holding is written off. */
	const Money fortune = GetFounderFortune(alpha_id);
	delete alpha;
	CHECK_FALSE(_stock_market.HasCompany(alpha_id));
	REQUIRE(GetRetiredFounders().size() == 1);
	CHECK(GetRetiredFounders()[0].exit == FounderExit::Closure);
	CHECK(GetRetiredFounders()[0].company == alpha_id);
	CHECK(GetRetiredFounders()[0].net_worth == fortune);
	CHECK(GetStockPortfolio(beta_id).empty());
	CHECK(GetStockHoldingsMarketValue(beta_id) == 0);
	CHECK(_stock_market.FindInconsistency() == std::nullopt);
	delete beta;
	CHECK(GetRetiredFounders().size() == 2);

	_settings_game.corporate = settings_backup;
	CorporateOnInitializeGame();
}

TEST_CASE("Stock shell - the exchange's flows on the first day of a quarter count for the new quarter", "[corporate]")
{
	CorporateOnInitializeGame();
	const CorporateSettings settings_backup = _settings_game.corporate;
	const TimerGameEconomy::Month month_backup = TimerGameEconomy::month;
	_settings_game.corporate = {};
	_settings_game.corporate.enabled = true;
	_settings_game.corporate.stock_exchange = true;
	REQUIRE(Company::CanAllocateItem(2));
	Company *beta = FoundTestCompany(50'000'000, 0, 200'000);
	Company *alpha = FoundTestCompany(2'000'000, 0, 100'000);
	const CompanyID alpha_id = alpha->index;
	const CompanyID beta_id = beta->index;
	const StockRange ipo = GetStockCapitalActionRange(alpha_id, StockCapitalAction::Ipo);
	REQUIRE(RunCommand(alpha_id, [&](DoCommandFlags flags) { return CmdStockCapital(flags, StockCapitalAction::Ipo, ipo.max); }).Succeeded());

	/* The first day of a quarter: upstream's monthly statistics have closed the quarter's accounts,
	 * then every monthly callback runs (the finance directors trade there), then the quarterly ones. */
	TimerGameEconomy::month = 3;
	_stock_subsystem.economy_month();
	const StockQuote buy = QuoteStockTrade(beta_id, StockTradeAction::Buy, alpha_id, ShareCount{100});
	REQUIRE(buy.IsAllowed());
	const Money expenses_before = beta->cur_economy.expenses;
	REQUIRE(RunCommand(beta_id, [&](DoCommandFlags flags) { return CmdStockTrade(flags, StockTradeAction::Buy, alpha_id, ShareCount{100}); }).Succeeded());
	_stock_subsystem.economy_quarter();

	/* The fee is in upstream's new quarter, and so is its correction for valuations, not in the quarter that just closed. */
	CHECK(beta->cur_economy.expenses - expenses_before == -buy.fee);
	CHECK(_stock_market.Get(beta_id).profit_adjustments[0] == buy.fee);
	CHECK(_stock_market.Get(beta_id).profit_adjustments[1] == 0);

	delete alpha;
	delete beta;
	TimerGameEconomy::month = month_backup;
	_settings_game.corporate = settings_backup;
	CorporateOnInitializeGame();
}
