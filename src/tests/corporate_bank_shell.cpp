/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_bank_shell.cpp Tests of the banks' shell with real companies: the command (test
 * run against execution; the Crown loan as upstream's loan), the ledger and upstream's loan interest,
 * total debt in every consumer, the rating's effect on the stock valuation, no dividends in arrears,
 * and banking switched off.
 */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../company_base.h"
#include "../company_func.h"
#include "../core/backup_type.hpp"
#include "../corporate/bank_base.h"
#include "../corporate/bank_cmd.h"
#include "../corporate/debt_base.h"
#include "../corporate/corporate_hooks.h"
#include "../corporate/finance_director_calc.h"
#include "../corporate/ledger_func.h"
#include "../corporate/stock_base.h"
#include "../corporate/stock_func.h"
#include "../economy_func.h"
#include "../misc_cmd.h"
#include "../settings_type.h"
#include "../timer/timer_game_economy.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Found a company with three years of steady profits.
 * @param cash Its cash.
 * @param loan Its (Crown) loan.
 * @param quarterly_profit Its profit per quarter.
 * @return The company.
 */
static Company *FoundBankTestCompany(Money cash, Money loan, Money quarterly_profit)
{
	Company *c = new Company();
	c->money = cash;
	c->current_loan = loan;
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
 * Run the bank command's test run and execution as the command framework does.
 * @param company The acting company.
 * @param action Draw or repay.
 * @param lender The bank.
 * @param amount The principal.
 * @return The result of the execution, or the test run's error.
 */
static CommandCost RunBankCommand(CompanyID company, BankAction action, Lender lender, Money amount)
{
	AutoRestoreBackup cur_company(_current_company, company);
	const CommandCost test = CmdBankFacility(DoCommandFlags{}, action, lender, amount);
	if (test.Failed()) return test;
	const CommandCost exec = CmdBankFacility(DoCommandFlags{DoCommandFlag::Execute}, action, lender, amount);
	CHECK(exec.Succeeded());
	CHECK(exec.GetCost() == test.GetCost());
	CHECK(exec.GetCost() == 0);
	return exec;
}

/**
 * Check whether upstream's loan command accepts an amount, without executing it.
 * @param company The company.
 * @param increase Whether to borrow (otherwise repay).
 * @param amount The amount.
 * @return Whether upstream accepts it.
 */
static bool UpstreamLoanAccepts(CompanyID company, bool increase, Money amount)
{
	AutoRestoreBackup cur_company(_current_company, company);
	return (increase ? CmdIncreaseLoan(DoCommandFlags{}, LoanCommand::Amount, amount) : CmdDecreaseLoan(DoCommandFlags{}, LoanCommand::Amount, amount)).Succeeded();
}

/**
 * Amount of a ledger category in the current year.
 * @param company The company.
 * @param category The category.
 * @return The amount.
 */
static Money BankLedgerAmount(CompanyID company, LedgerCategory category)
{
	return GetCompanyLedger(company).years[0].amounts[to_underlying(category)];
}

/** Saves and restores what the bank shell tests change. */
struct BankShellBackup {
	CorporateSettings settings = _settings_game.corporate; ///< The corporate settings.
	uint8_t interest = _settings_game.difficulty.initial_interest; ///< Upstream's interest setting.
	TimerGameEconomy::Month month = TimerGameEconomy::month; ///< The economy month.
	uint days = TimerGameEconomy::days_since_last_month; ///< Days of the month so far.

	/** Prepare a game with the corporate layer, the stock exchange and banking on. */
	BankShellBackup()
	{
		CorporateOnInitializeGame();
		_settings_game.corporate = {};
		_settings_game.corporate.enabled = true;
		_settings_game.corporate.stock_exchange = true;
		_settings_game.corporate.banking = true;
		_settings_game.difficulty.initial_interest = 2;
		TimerGameEconomy::month = 1;
		TimerGameEconomy::days_since_last_month = 30;
	}

	/** Restore everything. */
	~BankShellBackup()
	{
		_settings_game.corporate = this->settings;
		_settings_game.difficulty.initial_interest = this->interest;
		TimerGameEconomy::month = this->month;
		TimerGameEconomy::days_since_last_month = this->days;
		CorporateOnInitializeGame();
	}
};

TEST_CASE("Bank shell - the Crown loan is upstream's loan, served by the same rules", "[corporate]")
{
	BankShellBackup backup;
	REQUIRE(Company::CanAllocateItem(1));
	Company *c = FoundBankTestCompany(200'000, 100'000, 50'000);
	const CompanyID id = c->index;
	REQUIRE(_credit_market.HasCompany(id));
	CHECK(CorporateOwnsLoanInterest());

	/* The quote agrees with upstream's loan commands on every amount. */
	const Money max_loan = c->GetMaxLoan();
	for (Money amount : {Money{1}, Money{LOAN_INTERVAL}, Money{LOAN_INTERVAL + 1}, Money{5 * LOAN_INTERVAL}, max_loan - c->current_loan, max_loan, Money{-LOAN_INTERVAL}}) {
		INFO("amount " << amount);
		CHECK(QuoteBankAction(id, Lender::CrownSavings, BankAction::Draw, amount, StockQueryBasis::Now).IsAllowed() == UpstreamLoanAccepts(id, true, amount));
		CHECK(QuoteBankAction(id, Lender::CrownSavings, BankAction::Repay, amount, StockQueryBasis::Now).IsAllowed() == UpstreamLoanAccepts(id, false, amount));
	}

	/* The command moves upstream's loan exactly as upstream's command does; the ledger does not see the principal. */
	const Money money = c->money;
	REQUIRE(RunBankCommand(id, BankAction::Draw, Lender::CrownSavings, 2 * LOAN_INTERVAL).Succeeded());
	CHECK(c->current_loan == 100'000 + 2 * LOAN_INTERVAL);
	CHECK(c->money == money + 2 * LOAN_INTERVAL);
	CHECK(BankLedgerAmount(id, LedgerCategory::BankLoans) == 0);
	CHECK(RunBankCommand(id, BankAction::Draw, Lender::CrownSavings, LOAN_INTERVAL + 1).GetErrorMessage() == STR_ERROR_BANK_LOAN_STEP);
	REQUIRE(RunBankCommand(id, BankAction::Repay, Lender::CrownSavings, LOAN_INTERVAL).Succeeded());
	CHECK(c->current_loan == 100'000 + LOAN_INTERVAL);

	/* The quote of an unknown bank or action is refused, as a client may send any number. */
	CHECK(QuoteBankAction(id, Lender::End, BankAction::Draw, LOAN_INTERVAL, StockQueryBasis::Now).refusal == BankRefusal::InvalidLender);
	CHECK(QuoteBankAction(id, Lender::CrownSavings, BankAction::End, LOAN_INTERVAL, StockQueryBasis::Now).refusal == BankRefusal::InvalidAction);
	CHECK(QuoteBankAction(CompanyID::Invalid(), Lender::CrownSavings, BankAction::Draw, LOAN_INTERVAL, StockQueryBasis::Now).refusal == BankRefusal::InvalidCompany);

	delete c;
	CHECK_FALSE(_credit_market.HasCompany(id));
}

TEST_CASE("Bank shell - interest is upstream's loan interest, counted once", "[corporate]")
{
	BankShellBackup backup;
	REQUIRE(Company::CanAllocateItem(1));
	Company *c = FoundBankTestCompany(1'000'000, 300'000, 100'000);
	const CompanyID id = c->index;
	REQUIRE(RunBankCommand(id, BankAction::Draw, Lender::UnionCommercial, 200'000).Succeeded());
	CHECK(BankLedgerAmount(id, LedgerCategory::BankLoans) == 200'000);
	CHECK(c->cur_economy.expenses == 0);

	/* A month of daily accrual, then the month's charge. */
	for (int day = 0; day < 30; day++) _bank_subsystem.economy_day();
	const Money expected = GetMonthlyInterest(300'000, GetBankRateCharged(id, Lender::CrownSavings)) + GetMonthlyInterest(200'000, GetBankRateCharged(id, Lender::UnionCommercial));
	const Money money = c->money;
	_debt_subsystem.economy_month(); // the monthly debt service of every creditor, the banks first
	CHECK(money - c->money == expected);
	CHECK(c->yearly_expenses[0][EXPENSES_LOAN_INTEREST] == expected);
	CHECK(c->cur_economy.expenses == -expected);
	CHECK(BankLedgerAmount(id, LedgerCategory::BankInterest) == -expected);
	CHECK(_credit_market.Get(id).interest_paid[0] == expected);
	CHECK(_credit_market.FindInconsistency() == std::nullopt);

	delete c;
}

TEST_CASE("Bank shell - every consumer sees the total debt", "[corporate]")
{
	BankShellBackup backup;
	REQUIRE(Company::CanAllocateItem(1));
	Company *c = FoundBankTestCompany(1'000'000, 300'000, 100'000);
	const CompanyID id = c->index;
	const Money value_before = CalculateCompanyValue(c);
	const Money book_before = GatherCompanyFundamentals(id, StockQueryBasis::Now).cash - GatherCompanyFundamentals(id, StockQueryBasis::Now).debt;
	REQUIRE(RunBankCommand(id, BankAction::Draw, Lender::MeridianCapital, 250'000).Succeeded());

	CHECK(GetCompanyTotalDebt(id) == 550'000);
	CHECK(GetCompanyBankDebt(id) == 250'000);
	/* Upstream's company value: the cash came with the debt, so it is unchanged; without debts, both loans are left out. */
	CHECK(CalculateCompanyValue(c) == value_before);
	CHECK(CalculateCompanyValue(c, false) - CalculateCompanyValue(c) == 550'000);
	/* The stock exchange's book value counts the total debt. */
	const CompanyFundamentals fundamentals = GatherCompanyFundamentals(id, StockQueryBasis::Now);
	CHECK(fundamentals.debt == 550'000);
	CHECK(fundamentals.cash - fundamentals.debt == book_before);
	CHECK(fundamentals.credit_adjustment == GetCompanyCreditValuationAdjustment(id));
	/* The balance sheet's net assets are the stock exchange's book value. */
	const CompanyBalanceSheet sheet = GetCompanyBalanceSheet(id, StockQueryBasis::Now);
	CHECK(GetTotalDebt(sheet) == 550'000);
	CHECK(GetNetAssets(sheet) == fundamentals.vehicle_value + fundamentals.cash - fundamentals.debt + GetStockHoldingsFairValue(id));
	/* The finance directors' spare cash: borrowed money is never spare, from any bank. */
	DirectorOwnCompany own;
	own.cash = c->money;
	own.loan = GetCompanyTotalDebt(id);
	own.max_loan = c->GetMaxLoan();
	CHECK(AssessDirectorFinances(own).spare == own.cash - 550'000 - AssessDirectorFinances(own).reserve);

	delete c;
}

TEST_CASE("Bank shell - a weak rating depresses the share price; arrears stop dividends", "[corporate]")
{
	BankShellBackup backup;
	REQUIRE(Company::CanAllocateItem(2));
	Company *strong = FoundBankTestCompany(2'000'000, 0, 200'000);
	Company *weak = FoundBankTestCompany(2'000'000, 0, 200'000);
	const CompanyID strong_id = strong->index;
	const CompanyID weak_id = weak->index;

	/* The weak one borrows all Meridian lends and loses the cash: its rating falls, and with it its multiple. */
	const BankRange range = GetBankActionRange(weak_id, Lender::MeridianCapital, BankAction::Draw, StockQueryBasis::Now);
	REQUIRE_FALSE(range.IsEmpty());
	REQUIRE(RunBankCommand(weak_id, BankAction::Draw, Lender::MeridianCapital, range.max).Succeeded());
	weak->money = 0;
	_bank_subsystem.economy_quarter();
	REQUIRE(IsCreditGradeAtLeast(GetCompanyCreditGrade(strong_id), GetCompanyCreditGrade(weak_id)));
	REQUIRE(GetCompanyCreditGrade(strong_id) != GetCompanyCreditGrade(weak_id));
	CHECK(GatherCompanyFundamentals(weak_id, StockQueryBasis::Now).credit_adjustment < GatherCompanyFundamentals(strong_id, StockQueryBasis::Now).credit_adjustment);
	_stock_subsystem.economy_month();
	CHECK(GetStockQuote(weak_id).earnings_multiple < GetStockQuote(strong_id).earnings_multiple);

	/* The rating explains itself: the last review's components add up to its score. */
	const CreditRatingInfo rating = GetCreditRating(weak_id, StockQueryBasis::Now);
	REQUIRE(rating.rated);
	int sum = 0;
	for (const CreditComponentScore &component : rating.review) sum += component.points;
	CHECK(sum == rating.score);
	CHECK(rating.upgrade_score > rating.score);

	/* With no cash the month's interest is missed: arrears, and no dividend may be declared. */
	CHECK(QuoteStockCapitalAction(weak_id, StockCapitalAction::SetDividend, 0, StockQueryBasis::Now).IsAllowed());
	for (int day = 0; day < 30; day++) _bank_subsystem.economy_day();
	_debt_subsystem.economy_month(); // the monthly debt service of every creditor, the banks first
	REQUIRE(IsCompanyInArrears(weak_id));
	CHECK(GetCompanyCreditGrade(weak_id) == CreditGrade::C);
	CHECK(QuoteStockCapitalAction(weak_id, StockCapitalAction::SetDividend, 1, StockQueryBasis::Now).refusal == StockRefusal::InArrears);
	CHECK(QuoteStockCapitalAction(weak_id, StockCapitalAction::SetDividend, 0, StockQueryBasis::Now).IsAllowed());
	CHECK(GetStockCapitalActionRange(weak_id, StockCapitalAction::SetDividend, StockQueryBasis::Now).max == 0);
	CHECK(QuoteBankAction(weak_id, Lender::UnionCommercial, BankAction::Draw, 1, StockQueryBasis::Now).refusal == BankRefusal::InArrears);
	CHECK(GetBankRefusalMessage(BankRefusal::InArrears) == STR_ERROR_BANK_IN_ARREARS);
	/* A company in arrears merges nothing: the buy-out would spend its creditors' money (M2 review). */
	CHECK(QuoteStockMerger(weak_id, strong_id, StockQueryBasis::Now).refusal == StockRefusal::MergerInArrears);
	CHECK(GetStockRefusalMessage(StockRefusal::MergerInArrears) == STR_ERROR_STOCK_MERGER_IN_ARREARS);

	/* Paying cures it. */
	weak->money = 10'000'000;
	REQUIRE(RunBankCommand(weak_id, BankAction::Repay, Lender::MeridianCapital, GetCompanyArrears(weak_id)).Succeeded());
	CHECK_FALSE(IsCompanyInArrears(weak_id));
	CHECK(QuoteStockMerger(weak_id, strong_id, StockQueryBasis::Now).refusal != StockRefusal::MergerInArrears);
	CHECK(_credit_market.FindInconsistency() == std::nullopt);

	delete weak;
	delete strong;
}

TEST_CASE("Bank shell - a draw on the Crown loan through upstream's command is reviewed as borrowing", "[corporate]")
{
	/* The finance window, the banking window's Crown order and scripts post upstream's loan command. Before the M2
	 * review it reviewed nothing: repay before a quarterly review, be upgraded, borrow it all back and keep the grade. */
	BankShellBackup backup;
	REQUIRE(Company::CanAllocateItem(1));
	Company *c = FoundBankTestCompany(100'000, 0, 10'000);
	const CompanyID id = c->index;
	const CreditRatingInfo before = GetCreditRating(id, StockQueryBasis::Now);
	REQUIRE(before.rated);
	/* The review keeps whether each component was measured: a company without debt has no interest to cover (the Rating tab showed "0.0x"). */
	CHECK(before.review[to_underlying(CreditComponent::InterestCover)].measure == CreditMeasure::NotNeeded);
	{
		AutoRestoreBackup cur_company(_current_company, id);
		REQUIRE(CmdIncreaseLoan(DoCommandFlags{DoCommandFlag::Execute}, LoanCommand::Amount, Money{500'000}).Succeeded());
	}
	const CreditRatingInfo after = GetCreditRating(id, StockQueryBasis::Now);
	/* The interest now eats into a small profit: the review saw it at once, as a draw at the other banks is seen. */
	CHECK(after.score < before.score);
	CHECK(after.score == after.now.score);
	CHECK(IsCreditGradeAtLeast(before.grade, after.grade));
	CHECK(after.review[to_underlying(CreditComponent::InterestCover)].measure == CreditMeasure::Measured);
	/* A repayment is no borrowing: no review needed (the quarterly review sees it). */
	{
		AutoRestoreBackup cur_company(_current_company, id);
		REQUIRE(CmdDecreaseLoan(DoCommandFlags{DoCommandFlag::Execute}, LoanCommand::Amount, Money{500'000}).Succeeded());
	}
	CHECK(GetCreditRating(id, StockQueryBasis::Now).score == after.score);
	CHECK(_credit_market.FindInconsistency() == std::nullopt);
	delete c;
}

TEST_CASE("Bank shell - banking off: upstream's loan only, neutral ratings", "[corporate]")
{
	BankShellBackup backup;
	_settings_game.corporate.banking = false;
	REQUIRE(Company::CanAllocateItem(1));
	Company *c = FoundBankTestCompany(1'000'000, 300'000, 100'000);
	const CompanyID id = c->index;

	CHECK_FALSE(IsBankingEnabled());
	CHECK_FALSE(CorporateOwnsLoanInterest());
	CHECK(RunBankCommand(id, BankAction::Draw, Lender::UnionCommercial, 1'000).GetErrorMessage() == STR_ERROR_BANK_DISABLED);
	CHECK(RunBankCommand(id, BankAction::Draw, Lender::CrownSavings, LOAN_INTERVAL).GetErrorMessage() == STR_ERROR_BANK_DISABLED);
	CHECK_FALSE(GetCreditRating(id, StockQueryBasis::Now).rated);
	CHECK(GetCompanyCreditGrade(id) == CREDIT_NEUTRAL_GRADE);
	CHECK(GetCompanyCreditValuationAdjustment(id) == BASIS_POINTS_NONE);
	CHECK(GetCompanyTotalDebt(id) == 300'000);
	CHECK(GetCompanyBankDebt(id) == 0);
	/* Upstream's own interest: a twelfth of the setting's 2 %. */
	CHECK(GetCompanyMonthlyInterest(id) == 500);
	/* No periodic work. */
	const Money money = c->money;
	_bank_subsystem.economy_day();
	_debt_subsystem.economy_month(); // the monthly debt service of every creditor, the banks first
	CHECK(c->money == money);

	delete c;
}
