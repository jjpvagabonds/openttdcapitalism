/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_debt_shell.cpp Tests of the debt instruments' shell with real companies: the three
 * commands (test run against execution), the ledger, the debt in every consumer (total debt,
 * upstream's company value), pledged shares on the stock exchange, and the switches.
 */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../company_base.h"
#include "../company_func.h"
#include "../core/backup_type.hpp"
#include "../corporate/bank_base.h"
#include "../corporate/bank_func.h"
#include "../corporate/corporate_hooks.h"
#include "../corporate/debt_base.h"
#include "../corporate/debt_cmd.h"
#include "../corporate/ledger_func.h"
#include "../corporate/stock_base.h"
#include "../corporate/tender_base.h"
#include "../economy_func.h"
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
static Company *FoundDebtTestCompany(Money cash, Money quarterly_profit)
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
 * Run the loan command's test run and execution as the command framework does.
 * @param company The acting company.
 * @param action The action.
 * @param counterparty The other company.
 * @param subject The offer or the loan.
 * @param terms The terms (unsecured).
 * @return The result of the execution, or the test run's error.
 */
static CommandCost RunLoanCommand(CompanyID company, CompanyLoanAction action, CompanyID counterparty, uint32_t subject, const CompanyLoanTerms &terms)
{
	AutoRestoreBackup cur_company(_current_company, company);
	const CompanyID issuer = terms.security.IsValid() ? terms.security.issuer : CompanyID::Invalid();
	const ShareCount shares{terms.security.IsValid() ? terms.security.quantity : 0};
	const CommandCost test = CmdCompanyLoan(DoCommandFlags{}, action, counterparty, subject, terms.principal, terms.rate, terms.term_months, issuer, shares, terms.keep_collateral);
	if (test.Failed()) return test;
	const CommandCost exec = CmdCompanyLoan(DoCommandFlags{DoCommandFlag::Execute}, action, counterparty, subject, terms.principal, terms.rate, terms.term_months, issuer, shares, terms.keep_collateral);
	CHECK(exec.Succeeded());
	CHECK(exec.GetCost() == test.GetCost());
	CHECK(exec.GetCost() == 0);
	return exec;
}

/** Saves and restores what the shell tests change. */
struct DebtShellBackup {
	CorporateSettings settings = _settings_game.corporate; ///< The corporate settings.
	uint8_t interest = _settings_game.difficulty.initial_interest; ///< Upstream's interest setting.

	/** Prepare a game with the corporate layer, the stock exchange, banking and loans between companies on. */
	DebtShellBackup()
	{
		CorporateOnInitializeGame();
		_settings_game.corporate = {};
		_settings_game.corporate.enabled = true;
		_settings_game.corporate.stock_exchange = true;
		_settings_game.corporate.banking = true;
		_settings_game.corporate.company_loans = true;
		_settings_game.difficulty.initial_interest = 2;
	}

	/** Restore everything. */
	~DebtShellBackup()
	{
		_settings_game.corporate = this->settings;
		_settings_game.difficulty.initial_interest = this->interest;
		CorporateOnInitializeGame();
	}
};

TEST_CASE("Debt shell - a loan between companies through the command, in every consumer of debt", "[corporate]")
{
	DebtShellBackup backup;
	REQUIRE(Company::CanAllocateItem(2));
	Company *lender = FoundDebtTestCompany(2'000'000, 100'000);
	Company *borrower = FoundDebtTestCompany(100'000, 50'000);
	const Money value_lender = CalculateCompanyValue(lender);
	const Money value_borrower = CalculateCompanyValue(borrower);
	const CompanyLoanTerms terms{300'000, BasisPoints{GetCreditContext().base_rate.base() + 200}, 24, {}, false};

	/* The lender offers; only the borrower may accept, with the terms it saw. */
	CHECK(RunLoanCommand(lender->index, CompanyLoanAction::Offer, borrower->index, 0, terms).Succeeded());
	const std::vector<LoanOfferInfo> offers = GetLoanOffers(borrower->index);
	REQUIRE(offers.size() == 1);
	CHECK(offers[0].accept_refusal == DebtRefusal::None);
	CHECK(RunLoanCommand(lender->index, CompanyLoanAction::Accept, CompanyID::Invalid(), offers[0].id, terms).GetErrorMessage() == STR_ERROR_DEBT_NOT_ADDRESSEE);
	CompanyLoanTerms stale = terms;
	stale.rate = BasisPoints{terms.rate.base() + 1};
	CHECK(RunLoanCommand(borrower->index, CompanyLoanAction::Accept, CompanyID::Invalid(), offers[0].id, stale).GetErrorMessage() == STR_ERROR_DEBT_TERMS_CHANGED);
	CHECK(RunLoanCommand(borrower->index, CompanyLoanAction::Accept, CompanyID::Invalid(), offers[0].id, terms).Succeeded());

	/* The money moved through the ledger; the debt is in the total debt and upstream's company value. */
	CHECK(lender->money == 1'700'000);
	CHECK(borrower->money == 400'000);
	CHECK(GetCompanyLedger(borrower->index).years[0].amounts[to_underlying(LedgerCategory::CompanyLoans)] == 300'000);
	CHECK(GetCompanyLedger(lender->index).years[0].amounts[to_underlying(LedgerCategory::CompanyLoans)] == -300'000);
	CHECK(GetCompanyTotalDebt(borrower->index) == 300'000);
	CHECK(GetCompanyDebtBesidesLoan(borrower->index) == 300'000);
	CHECK(CalculateCompanyValue(borrower) == value_borrower);
	CHECK(CalculateCompanyValue(lender) <= value_lender);
	CHECK(CalculateCompanyValue(lender) >= value_lender - 300'000 + ApplyBasisPoints(300'000, COMPANY_LOAN_RECOVERY.back(), Rounding::Down));
	const std::vector<CompanyLoanInfo> loans = GetCompanyLoans(lender->index);
	REQUIRE(loans.size() == 1);
	CHECK(loans[0].loan.borrower == borrower->index);
	CHECK(GetCompanyDebtClaims(borrower->index).size() == 1);

	/* Switched off during a game: no new loan, but the borrower still repays. */
	_settings_game.corporate.company_loans = false;
	CHECK(RunLoanCommand(lender->index, CompanyLoanAction::Offer, borrower->index, 0, terms).GetErrorMessage() == STR_ERROR_DEBT_COMPANY_LOANS_DISABLED);
	CompanyLoanTerms repay;
	repay.principal = 100'000;
	CHECK(RunLoanCommand(lender->index, CompanyLoanAction::Repay, CompanyID::Invalid(), loans[0].loan.id, repay).GetErrorMessage() == STR_ERROR_DEBT_NOT_BORROWER);
	CHECK(RunLoanCommand(borrower->index, CompanyLoanAction::Repay, CompanyID::Invalid(), loans[0].loan.id, repay).Succeeded());
	CHECK(GetCompanyTotalDebt(borrower->index) == 200'000);

	delete lender;
	delete borrower;
}

TEST_CASE("Debt shell - bonds and collateral through the commands; pledged shares on the exchange", "[corporate]")
{
	DebtShellBackup backup;
	REQUIRE(Company::CanAllocateItem(2));
	Company *holder = FoundDebtTestCompany(1'000'000, 100'000);
	Company *issuer = FoundDebtTestCompany(1'000'000, 100'000);

	/* An unlisted company issues no bonds. */
	{
		AutoRestoreBackup cur_company(_current_company, holder->index);
		CHECK(CmdBond(DoCommandFlags{}, BondAction::Issue, 5, Money{100'000}).GetErrorMessage() == STR_ERROR_DEBT_NOT_LISTED);
		CHECK(CmdBond(DoCommandFlags{}, BondAction::Issue, 7, Money{100'000}).Failed());
		CHECK(CmdBond(DoCommandFlags{}, BondAction::End, 5, Money{100'000}).GetErrorMessage() == STR_ERROR_DEBT_INVALID_ACTION);
	}

	/* The holder owns shares of the (listed) issuer; it pledges some to Meridian Capital. */
	StockIssuer &listing = _stock_market.issuers.Get(issuer->index);
	listing.listed = true;
	listing.public_shares = ShareCount{2'000};
	listing.holdings[holder->index] = ShareCount{3'000};
	listing.total_shares = listing.founder_shares + listing.public_shares + listing.holdings[holder->index];
	{
		AutoRestoreBackup cur_company(_current_company, holder->index);
		const DoCommandFlags execute{DoCommandFlag::Execute};
		CHECK(CmdCollateral(DoCommandFlags{}, CollateralAction::Pledge, 0, Lender::CrownSavings, issuer->index, ShareCount{1'000}, Money{0}).GetErrorMessage() == STR_ERROR_DEBT_NO_PLEDGES_TAKEN);
		CHECK(CmdCollateral(DoCommandFlags{}, CollateralAction::Pledge, 0, Lender::MeridianCapital, issuer->index, ShareCount{3'001}, Money{0}).GetErrorMessage() == STR_ERROR_DEBT_NOT_ENOUGH_FREE_ASSETS);
		CHECK(CmdCollateral(DoCommandFlags{}, CollateralAction::Pledge, 0, Lender::MeridianCapital, holder->index, ShareCount{1}, Money{0}).GetErrorMessage() == STR_ERROR_DEBT_INVALID_SECURITY);
		CHECK(CmdCollateral(DoCommandFlags{}, CollateralAction::Pledge, 0, Lender::MeridianCapital, issuer->index, ShareCount{2'000}, Money{0}).Succeeded());
		CHECK(CmdCollateral(execute, CollateralAction::Pledge, 0, Lender::MeridianCapital, issuer->index, ShareCount{2'000}, Money{0}).Succeeded());
	}
	CHECK(GetPledgedShares(holder->index, issuer->index) == 2'000);
	const HoldingPledgeStatus status = GetHoldingPledgeStatus(holder->index, issuer->index);
	CHECK(status.held == ShareCount{3'000});
	CHECK(status.free == ShareCount{1'000});
	const std::vector<StockPosition> portfolio = GetStockPortfolio(holder->index);
	REQUIRE(portfolio.size() == 1);
	CHECK(portfolio[0].pledged == ShareCount{2'000});

	/* The exchange refuses to sell pledged shares, in words, and sells only the free ones. */
	CHECK(QuoteStockTrade(holder->index, StockTradeAction::Sell, issuer->index, ShareCount{1'001}).refusal == StockRefusal::Pledged);
	CHECK(QuoteStockTrade(holder->index, StockTradeAction::Sell, issuer->index, ShareCount{100}).IsAllowed());
	CHECK(GetStockTradeRange(holder->index, StockTradeAction::Sell, issuer->index).max <= 1'000);
	CHECK(GetStockRefusalMessage(StockRefusal::Pledged) == STR_ERROR_STOCK_PLEDGED);

	/* Nothing borrowed against it: the pledge can be released. */
	const std::vector<LienInfo> liens = GetCompanyLiens(holder->index);
	REQUIRE(liens.size() == 1);
	CHECK(liens[0].release_refusal == DebtRefusal::None);
	{
		AutoRestoreBackup cur_company(_current_company, holder->index);
		CHECK(CmdCollateral(DoCommandFlags{DoCommandFlag::Execute}, CollateralAction::Release, liens[0].lien.id, Lender::End, CompanyID::Invalid(), ShareCount{0}, Money{0}).Succeeded());
	}
	CHECK(GetPledgedShares(holder->index, issuer->index) == 0);

	/* Banking off: every instrument is refused. */
	_settings_game.corporate.banking = false;
	{
		AutoRestoreBackup cur_company(_current_company, holder->index);
		CHECK(CmdBond(DoCommandFlags{}, BondAction::Issue, 5, Money{100'000}).GetErrorMessage() == STR_ERROR_DEBT_BANKING_DISABLED);
		CHECK(CmdCollateral(DoCommandFlags{}, CollateralAction::Pledge, 0, Lender::MeridianCapital, issuer->index, ShareCount{1}, Money{0}).GetErrorMessage() == STR_ERROR_DEBT_BANKING_DISABLED);
	}
	CHECK(GetAuctions(holder->index).empty());
	CHECK(GetPledgedShares(holder->index, issuer->index) == 0);

	listing.holdings[holder->index] = ShareCount{0};
	listing.public_shares += ShareCount{3'000};
	delete holder;
	delete issuer;
}

TEST_CASE("Debt shell - fees booked as capital are losses the dividends cannot pay out", "[corporate]")
{
	DebtShellBackup backup;
	REQUIRE(Company::CanAllocateItem(1));
	Company *c = FoundDebtTestCompany(1'000'000, 100'000);
	_stock_market.SetRetainedEarnings(c->index, 50'000);

	/* A bond's underwriting fee (or an early redemption's premium) is a capital flow: not in upstream's profit, but gone for good. */
	DebtSettlement bond;
	bond.flows.push_back({DebtParty::Company, c->index, LedgerCategory::BondFees, -2'000});
	bond.flows.push_back({DebtParty::Fees, CompanyID::Invalid(), LedgerCategory::End, 2'000});
	ApplyDebtSettlement(bond);
	CHECK(GetStockQuote(c->index).retained_earnings == 48'000);
	CHECK(c->money == 998'000);

	/* Other capital flows (principal received) are not earnings either way. */
	DebtSettlement principal;
	principal.flows.push_back({DebtParty::Company, c->index, LedgerCategory::BondPrincipal, 100'000});
	principal.flows.push_back({DebtParty::Public, CompanyID::Invalid(), LedgerCategory::End, -100'000});
	ApplyDebtSettlement(principal);
	CHECK(GetStockQuote(c->index).retained_earnings == 48'000);

	/* A tender offer's advisers' fee and a failed bid's cost likewise (the book's own flows are only those). */
	TenderSettlement tender;
	tender.flows.push_back({TenderParty::Company, c->index, -3'000});
	tender.flows.push_back({TenderParty::Fees, CompanyID::Invalid(), 3'000});
	ApplyTenderSettlement(tender);
	CHECK(GetStockQuote(c->index).retained_earnings == 45'000);
	CHECK(GetStockDividendCoverage(c->index).retained_earnings == 45'000);

	delete c;
}

TEST_CASE("Debt shell - a loan is worth what the borrower can pay, not what its grade assumes", "[corporate]")
{
	DebtShellBackup backup;
	REQUIRE(Company::CanAllocateItem(2));
	Company *lender = FoundDebtTestCompany(2'000'000, 100'000);
	/* A brand-new borrower: no accounts, no vehicles, rated BB by assumption. */
	Company *borrower = new Company();
	borrower->money = 0;
	borrower->max_loan = 500'000;
	CorporateOnCompanyCreated(borrower->index);
	const CompanyLoanTerms terms{300'000, BasisPoints{GetCreditContext().base_rate.base() + 200}, 24, {}, false};
	REQUIRE(RunLoanCommand(lender->index, CompanyLoanAction::Offer, borrower->index, 0, terms).Succeeded());
	const std::vector<LoanOfferInfo> offers = GetLoanOffers(borrower->index);
	REQUIRE(offers.size() == 1);
	REQUIRE(RunLoanCommand(borrower->index, CompanyLoanAction::Accept, CompanyID::Invalid(), offers[0].id, terms).Succeeded());
	const CreditGrade grade = GetCompanyCreditGrade(borrower->index);
	const Money by_grade = ApplyBasisPoints(300'000, COMPANY_LOAN_RECOVERY[to_underlying(grade)], Rounding::Down);

	/* While it holds the cash it borrowed it can pay: the grade decides. */
	CHECK(GetCompanyLoanReceivablesValue(lender->index) == by_grade);

	/* It spends the cash on nothing it could sell: at its next review it owes 300,000 and owns nothing. */
	borrower->money = 0;
	_bank_subsystem.economy_quarter();
	REQUIRE(GetCompanyCreditGrade(borrower->index) == grade); // the grade alone would still say 95 %
	const Money spent = GetCompanyLoanReceivablesValue(lender->index);
	CHECK(spent == ApplyBasisPoints(300'000, GetCompanyLoanRecovery(grade, CREDIT_LEVERAGE_UNBACKED), Rounding::Down));
	CHECK(spent < by_grade);
	/* The lender's evaluation of a further loan shows the same rate. */
	CHECK(EvaluateCompanyLoan(lender->index, lender->index, borrower->index, terms).recovery_rate == GetCompanyLoanRecovery(grade, CREDIT_LEVERAGE_UNBACKED));

	delete borrower;
	delete lender;
}
