/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file corporate_ledger.cpp Tests of the corporate ledger, the per-company state table and the money gateway. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../company_base.h"
#include "../corporate/corporate_company_state.h"
#include "../corporate/corporate_hooks.h"
#include "../corporate/ledger_base.h"
#include "../corporate/ledger_calc.h"
#include "../corporate/ledger_func.h"

#include "../safeguards.h"

/**
 * Amount of a category in one year of a ledger.
 * @param book The ledger.
 * @param year The year, 0 being the current one.
 * @param category The category.
 * @return The amount.
 */
static Money Amount(const LedgerBook &book, size_t year, LedgerCategory category)
{
	return book.years[year].amounts[to_underlying(category)];
}

TEST_CASE("Ledger categories - table is complete and saveable", "[corporate]")
{
	std::set<std::string_view> keys;
	for (const LedgerCategoryInfo &info : _ledger_categories) {
		const std::string_view key = info.save_key;
		CHECK(!key.empty());
		CHECK(key.find_first_not_of("abcdefghijklmnopqrstuvwxyz_") == std::string_view::npos);
		CHECK(keys.insert(key).second);
		CHECK(IsValidLedgerCategory(info.category));
	}
	CHECK(keys.size() == LEDGER_CATEGORY_COUNT);
	CHECK_FALSE(IsValidLedgerCategory(LedgerCategory::End));
}

TEST_CASE("Ledger categories - classification", "[corporate]")
{
	CHECK(GetLedgerCategoryInfo(LedgerCategory::DividendsReceived).flow_class == LedgerFlowClass::OperatingIncome);
	CHECK(GetLedgerCategoryInfo(LedgerCategory::BankInterest).flow_class == LedgerFlowClass::OperatingExpense);
	CHECK(GetLedgerCategoryInfo(LedgerCategory::BondCoupons).flow_class == LedgerFlowClass::OperatingExpense);
	CHECK(GetLedgerCategoryInfo(LedgerCategory::BrokerFees).flow_class == LedgerFlowClass::OperatingExpense);
	CHECK(GetLedgerCategoryInfo(LedgerCategory::UnderwritingFees).flow_class == LedgerFlowClass::OperatingExpense);

	/* Financing and distributions do not count as earnings. */
	for (LedgerCategory category : {LedgerCategory::ShareIssue, LedgerCategory::ShareTrading, LedgerCategory::DividendsPaid, LedgerCategory::BondPrincipal, LedgerCategory::Mergers}) {
		CHECK_FALSE(IsOperatingLedgerCategory(category));
	}
	/* Debt instruments: interest paid is an expense; principal, one-off fees, interest received and auctions are not earnings. */
	CHECK(GetLedgerCategoryInfo(LedgerCategory::LoanInterestPaid).flow_class == LedgerFlowClass::OperatingExpense);
	for (LedgerCategory category : {LedgerCategory::BondFees, LedgerCategory::CompanyLoans, LedgerCategory::LoanInterestReceived, LedgerCategory::Auctions}) {
		CHECK_FALSE(IsOperatingLedgerCategory(category));
	}
	CHECK(IsOperatingLedgerCategory(LedgerCategory::DividendsReceived));
	CHECK(IsOperatingLedgerCategory(LedgerCategory::BankInterest));
}

TEST_CASE("Ledger - earnings delta follows the category, not the sign", "[corporate]")
{
	const EarningsDelta received = GetEarningsDelta(LedgerCategory::DividendsReceived, 500);
	CHECK(received.income == 500);
	CHECK(received.expenses == 0);

	const EarningsDelta interest = GetEarningsDelta(LedgerCategory::BankInterest, -300);
	CHECK(interest.income == 0);
	CHECK(interest.expenses == -300);

	/* A refund of an expense reduces the expenses. */
	const EarningsDelta refund = GetEarningsDelta(LedgerCategory::BrokerFees, 40);
	CHECK(refund.income == 0);
	CHECK(refund.expenses == 40);

	for (Money amount : {Money{-1'000}, Money{1'000}}) {
		const EarningsDelta capital = GetEarningsDelta(LedgerCategory::BondPrincipal, amount);
		CHECK(capital.income == 0);
		CHECK(capital.expenses == 0);
	}
}

TEST_CASE("Ledger - recording accumulates in the current year only", "[corporate]")
{
	LedgerBook book;
	RecordLedgerFlow(book, LedgerCategory::BankInterest, -100);
	RecordLedgerFlow(book, LedgerCategory::BankInterest, -250);
	RecordLedgerFlow(book, LedgerCategory::DividendsReceived, 75);

	CHECK(Amount(book, 0, LedgerCategory::BankInterest) == -350);
	CHECK(Amount(book, 0, LedgerCategory::DividendsReceived) == 75);
	CHECK(Amount(book, 0, LedgerCategory::ShareIssue) == 0);
	CHECK(Amount(book, 1, LedgerCategory::BankInterest) == 0);

	/* Accumulation saturates instead of wrapping. */
	RecordLedgerFlow(book, LedgerCategory::ShareIssue, Money::max());
	RecordLedgerFlow(book, LedgerCategory::ShareIssue, 1);
	CHECK(Amount(book, 0, LedgerCategory::ShareIssue) == Money::max());
}

TEST_CASE("Ledger - yearly shift keeps three years", "[corporate]")
{
	LedgerBook book;
	RecordLedgerFlow(book, LedgerCategory::BondCoupons, -1);
	ShiftLedgerYear(book);
	RecordLedgerFlow(book, LedgerCategory::BondCoupons, -2);
	ShiftLedgerYear(book);
	RecordLedgerFlow(book, LedgerCategory::BondCoupons, -3);

	CHECK(Amount(book, 0, LedgerCategory::BondCoupons) == -3);
	CHECK(Amount(book, 1, LedgerCategory::BondCoupons) == -2);
	CHECK(Amount(book, 2, LedgerCategory::BondCoupons) == -1);

	/* The oldest year drops off and the new current year starts empty. */
	ShiftLedgerYear(book);
	CHECK(Amount(book, 0, LedgerCategory::BondCoupons) == 0);
	CHECK(Amount(book, 1, LedgerCategory::BondCoupons) == -3);
	CHECK(Amount(book, 2, LedgerCategory::BondCoupons) == -2);
}

TEST_CASE("Ledger - year summary by flow class", "[corporate]")
{
	LedgerBook book;
	RecordLedgerFlow(book, LedgerCategory::DividendsReceived, 1'000);
	RecordLedgerFlow(book, LedgerCategory::BankInterest, -300);
	RecordLedgerFlow(book, LedgerCategory::BrokerFees, -20);
	RecordLedgerFlow(book, LedgerCategory::ShareIssue, 50'000);
	RecordLedgerFlow(book, LedgerCategory::DividendsPaid, -4'000);

	const LedgerYearSummary summary = SummariseLedgerYear(book.years[0]);
	CHECK(summary.operating_income == 1'000);
	CHECK(summary.operating_expenses == -320);
	CHECK(summary.capital == 46'000);
}

TEST_CASE("CompanyStateTable - lifecycle", "[corporate]")
{
	const CompanyID first = CompanyID::Begin();
	const CompanyID last{static_cast<CompanyID::BaseType>(MAX_COMPANIES - 1)};

	CompanyStateTable<int> table;
	CHECK_FALSE(table.Has(first));
	CHECK_FALSE(table.Has(CompanyID::Invalid()));

	table.Create(first) = 7;
	table.Create(last);
	CHECK(table.Has(first));
	CHECK(table.Get(first) == 7);
	CHECK(table.Get(last) == 0);

	table.Remove(first);
	CHECK_FALSE(table.Has(first));
	table.Remove(first);
	CHECK(table.Has(last));

	table.ResetAll();
	CHECK_FALSE(table.Has(last));
}

TEST_CASE("CompanyStateTable - reconcile with the existing companies", "[corporate]")
{
	const CompanyID kept{2};
	const CompanyID orphan{5};
	const CompanyID missing{9};

	CompanyStateTable<int> table;
	table.Create(kept) = 42;
	table.Create(orphan) = 13;

	const auto result = table.Reconcile([&](CompanyID company) { return company == kept || company == missing; });
	CHECK(result.created == 1);
	CHECK(result.dropped == 1);
	CHECK(table.Get(kept) == 42);
	CHECK(table.Get(missing) == 0);
	CHECK_FALSE(table.Has(orphan));
}

TEST_CASE("Ledger gateway - money moves through upstream bookkeeping and is conserved", "[corporate]")
{
	CorporateOnInitializeGame();
	REQUIRE(Company::CanAllocateItem(2));

	Company *payer = new Company();
	Company *payee = new Company();
	CorporateOnCompanyCreated(payer->index);
	CorporateOnCompanyCreated(payee->index);
	payer->money = 1'000'000;
	payee->money = 50'000;
	const Money total = payer->money + payee->money;

	/* Dividends: capital for the payer, operating income for the payee. */
	TransferCorporateCash(payer->index, LedgerCategory::DividendsPaid, payee->index, LedgerCategory::DividendsReceived, 12'345);
	CHECK(payer->money + payee->money == total);
	CHECK(payer->money == 1'000'000 - 12'345);
	CHECK(payee->money == 50'000 + 12'345);
	CHECK(Amount(GetCompanyLedger(payer->index), 0, LedgerCategory::DividendsPaid) == -12'345);
	CHECK(Amount(GetCompanyLedger(payee->index), 0, LedgerCategory::DividendsReceived) == 12'345);
	CHECK(payer->cur_economy.income == 0);
	CHECK(payer->cur_economy.expenses == 0);
	CHECK(payee->cur_economy.income == 12'345);
	CHECK(payee->cur_economy.expenses == 0);

	/* Upstream sees the flows as "Other" (stored as costs: positive when paying). */
	CHECK(payer->yearly_expenses[0][EXPENSES_OTHER] == 12'345);
	CHECK(payee->yearly_expenses[0][EXPENSES_OTHER] == -12'345);

	/* An operating expense lowers the quarterly expenses; a zero amount changes nothing. */
	BookCorporateCashFlow(payer->index, LedgerCategory::BankInterest, -1'000);
	BookCorporateCashFlow(payer->index, LedgerCategory::BankInterest, 0);
	CHECK(payer->money == 1'000'000 - 12'345 - 1'000);
	CHECK(payer->cur_economy.expenses == -1'000);
	CHECK(payer->yearly_expenses[0][EXPENSES_OTHER] == 12'345 + 1'000);
	CHECK(Amount(GetCompanyLedger(payer->index), 0, LedgerCategory::BankInterest) == -1'000);

	/* A zero transfer moves nothing. */
	TransferCorporateCash(payee->index, LedgerCategory::ShareTrading, payer->index, LedgerCategory::ShareTrading, 0);
	CHECK(payer->money + payee->money == total - 1'000);

	/* The yearly callback starts a new year in every ledger. */
	_ledger_subsystem.economy_year();
	CHECK(Amount(GetCompanyLedger(payer->index), 0, LedgerCategory::BankInterest) == 0);
	CHECK(Amount(GetCompanyLedger(payer->index), 1, LedgerCategory::BankInterest) == -1'000);

	/* Deleting a company drops its ledger, whatever the removal path. */
	const CompanyID payer_id = payer->index;
	const CompanyID payee_id = payee->index;
	delete payer;
	CHECK_FALSE(_corporate_ledgers.Has(payer_id));
	CHECK(_corporate_ledgers.Has(payee_id));
	delete payee;
	CHECK_FALSE(_corporate_ledgers.Has(payee_id));
}
