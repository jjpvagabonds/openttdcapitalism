/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_insolvency_shell.cpp Tests of the insolvency court's shell with real companies: the
 * command (test run against execution, a company acts only for itself), the Crown overdraft as arrears,
 * the hooks that replace upstream's bankruptcy and guard its purchase of a company, the queries, and
 * a company's dissolution when it is removed (its estate and its loans to others).
 */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../company_base.h"
#include "../company_func.h"
#include "../core/backup_type.hpp"
#include "../corporate/bank_base.h"
#include "../corporate/corporate_hooks.h"
#include "../corporate/debt_base.h"
#include "../corporate/insolvency_base.h"
#include "../corporate/insolvency_cmd.h"
#include "../corporate/stock_base.h"
#include "../settings_type.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Found a company with three years of steady profits.
 * @param cash Its cash.
 * @param quarterly_profit Its profit per quarter.
 * @return The company.
 */
static Company *FoundCourtTestCompany(Money cash, Money quarterly_profit)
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
 * Run the court's command as the command framework does: the test run, then the execution.
 * @param company The acting company.
 * @param action The action.
 * @param subject The restructured loan.
 * @param amount The amount.
 * @return The result of the execution, or the test run's error.
 */
static CommandCost RunInsolvencyCommand(CompanyID company, InsolvencyAction action, uint32_t subject = 0, Money amount = 0)
{
	AutoRestoreBackup cur_company(_current_company, company);
	const CommandCost test = CmdInsolvency(DoCommandFlags{}, action, subject, amount);
	if (test.Failed()) return test;
	const CommandCost exec = CmdInsolvency(DoCommandFlags{DoCommandFlag::Execute}, action, subject, amount);
	CHECK(exec.Succeeded());
	CHECK(exec.GetCost() == 0);
	return exec;
}

/** Saves and restores what the shell tests change. */
struct CourtShellBackup {
	CorporateSettings settings = _settings_game.corporate; ///< The corporate settings.

	/** Prepare a game with the corporate layer, the stock exchange and banking on. */
	CourtShellBackup()
	{
		CorporateOnInitializeGame();
		_settings_game.corporate = {};
		_settings_game.corporate.enabled = true;
		_settings_game.corporate.stock_exchange = true;
		_settings_game.corporate.banking = true;
		_settings_game.corporate.company_loans = true;
	}

	/** Restore everything. */
	~CourtShellBackup()
	{
		_settings_game.corporate = this->settings;
		CorporateOnInitializeGame();
	}
};

TEST_CASE("Insolvency shell - an overdraft beyond the Crown's headroom is arrears; the company files, nobody else can", "[corporate]")
{
	CourtShellBackup backup;
	REQUIRE(Company::CanAllocateItem(2));
	Company *debtor = FoundCourtTestCompany(100'000, 20'000);
	Company *rival = FoundCourtTestCompany(2'000'000, 100'000);

	/* Upstream's bankruptcy is the ladder's while banking is on. */
	CHECK(CorporateOwnsBankruptcy());
	/* A company without debts has nothing to restructure; a healthy one with debts may not file either. */
	CHECK(RunInsolvencyCommand(debtor->index, InsolvencyAction::File).GetErrorMessage() == STR_ERROR_INSOLVENCY_NOTHING_OWED);
	rival->current_loan = 100'000;
	CHECK(RunInsolvencyCommand(rival->index, InsolvencyAction::File).GetErrorMessage() == STR_ERROR_INSOLVENCY_NOT_IN_DISTRESS);
	CHECK(GetInsolvencyStatus(debtor->index).rung == InsolvencyRung::Solvent);

	/* An overdraft the Crown could still cover is no arrears; beyond its headroom it is. */
	debtor->money = -400'000;
	CHECK(GetCompanyOverdraftArrears(debtor->index) == 0);
	CHECK_FALSE(IsCompanyInArrears(debtor->index));
	debtor->money = -650'000;
	CHECK(GetCompanyOverdraftArrears(debtor->index) == 150'000);
	CHECK(IsCompanyInArrears(debtor->index));
	const InsolvencyStatus status = GetInsolvencyStatus(debtor->index);
	CHECK(status.rung == InsolvencyRung::Arrears);
	CHECK(status.next == InsolvencyRung::Restructuring);
	CHECK(status.file_refusal == InsolvencyRefusal::None);
	CHECK(status.dividends_barred);
	/* A company in arrears buys no company. */
	CHECK(CorporateGetCompanyPurchaseRefusal(debtor->index) == STR_ERROR_INSOLVENCY_BUYER_IN_ARREARS);
	CHECK(CorporateGetCompanyPurchaseRefusal(rival->index) == INVALID_STRING_ID);

	/* The rival can only act for itself: its own filing is refused, the debtor's is its own. */
	CHECK(RunInsolvencyCommand(rival->index, InsolvencyAction::File).GetErrorMessage() == STR_ERROR_INSOLVENCY_NOT_IN_DISTRESS);
	const RestructuringPreview preview = PreviewRestructuring(debtor->index);
	CHECK(preview.refusal == InsolvencyRefusal::None);
	CHECK(preview.plan.owed == 650'000); // the Crown's claim is the overdraft
	/* A filing is settled at once on the previewed terms: the company is on probation. */
	CHECK(RunInsolvencyCommand(debtor->index, InsolvencyAction::File).Succeeded());
	CHECK(GetInsolvencyStatus(debtor->index).rung == InsolvencyRung::Probation);
	CHECK(GetCompanyCourtRestriction(debtor->index) == CourtRestriction::Probation);
	CHECK(debtor->current_loan == 0); // the Crown's claim was settled
	CHECK(debtor->max_loan > 0); // a working line of a quarter's costs only
	CHECK(debtor->max_loan <= 50'000);
	CHECK(CorporateGetCompanyPurchaseRefusal(debtor->index) == STR_ERROR_INSOLVENCY_COURT_ORDER);
	/* Filing twice is refused. */
	CHECK(RunInsolvencyCommand(debtor->index, InsolvencyAction::File).GetErrorMessage() == STR_ERROR_INSOLVENCY_ON_PROBATION);
	/* Its shares trade again. */
	CHECK(QuoteStockTrade(rival->index, StockTradeAction::Buy, debtor->index, ShareCount{1}).refusal == StockRefusal::None);

	delete debtor;
	delete rival;
}

TEST_CASE("Insolvency shell - a removed company's estate pays its creditors and its loans pass to the public", "[corporate]")
{
	CourtShellBackup backup;
	REQUIRE(Company::CanAllocateItem(3));
	Company *lender = FoundCourtTestCompany(1'000'000, 50'000);
	Company *borrower = FoundCourtTestCompany(1'000'000, 100'000);
	Company *creditor = FoundCourtTestCompany(2'000'000, 100'000);
	const CreditContext context = GetCreditContext();
	const CompanyLoanTerms terms{200'000, BasisPoints{context.base_rate.base() + 300}, 24, {}, false};
	const uint32_t loan = _debt_market.loans.Make(lender->index, borrower->index, terms, context);
	const uint32_t owed = _debt_market.loans.Make(creditor->index, lender->index, terms, context);
	REQUIRE(loan != 0);
	REQUIRE(owed != 0);
	const Money creditor_cash = creditor->money;

	/* Upstream deletes the lender (inactivity, a server): its estate is wound up first. */
	CorporateOnCompanyDissolving(lender->index);
	/* Its creditor was paid in full from its cash and the loan it sold. */
	CHECK(creditor->money == creditor_cash + 200'000);
	CHECK(_debt_market.loans.Find(owed) == nullptr);
	/* Its loan to the borrower is the public's now; the borrower keeps owing. */
	REQUIRE(_debt_market.loans.Find(loan) != nullptr);
	CHECK(_debt_market.loans.Find(loan)->IsHeldByPublic());
	CHECK(GetCompanyInstrumentDebt(borrower->index) == 200'000);
	/* The founder retires with what was left. */
	const Money fortune = GetFounderFortune(lender->index);
	CHECK(fortune > 0);
	delete lender;
	CHECK(_debt_market.loans.Find(loan) != nullptr);
	CHECK(_debt_market.FindInconsistency() == std::nullopt);
	delete borrower;
	delete creditor;
}

TEST_CASE("Insolvency shell - with banking off there is no ladder", "[corporate]")
{
	CourtShellBackup backup;
	_settings_game.corporate.banking = false;
	REQUIRE(Company::CanAllocateItem(1));
	Company *c = FoundCourtTestCompany(-2'000'000, 10'000);
	CHECK_FALSE(CorporateOwnsBankruptcy());
	CHECK_FALSE(GetInsolvencyStatus(c->index).active);
	CHECK(RunInsolvencyCommand(c->index, InsolvencyAction::File).GetErrorMessage() == STR_ERROR_INSOLVENCY_DISABLED);
	CHECK(CorporateGetCompanyPurchaseRefusal(c->index) == INVALID_STRING_ID);
	delete c;
}
