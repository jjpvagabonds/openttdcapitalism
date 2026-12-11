/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_company_loan.cpp Tests of loans between companies on their own: the rates and terms
 * allowed, what a loan is worth to its lender, and the loan book (interest on the daily balance
 * rounded against the borrower, maturity, arrears, early repayment, recovery), with exact
 * conservation of money between borrower and lender.
 */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../corporate/auction_calc.h"
#include "../corporate/bank_calc.h"
#include "../corporate/company_loan_calc.h"
#include "../corporate/company_loan_book.h"

#include "../safeguards.h"

/**
 * The calendar of the tests: months of thirty days.
 * @param date The date.
 * @param months Months ahead.
 * @return The first day of that month.
 */
static TimerGameEconomy::Date LoanTestMonthStart(TimerGameEconomy::Date date, uint months)
{
	return TimerGameEconomy::Date{(date.base() / 30 + static_cast<int32_t>(months)) * 30};
}

/**
 * Add up the cash flows of a settlement.
 * @param settlement The settlement.
 * @param company Only this company's flows; invalid for all.
 * @return The sum.
 */
static Money SumLoanFlows(const DebtSettlement &settlement, CompanyID company = CompanyID::Invalid())
{
	Money sum = 0;
	for (const DebtCashFlow &flow : settlement.flows) {
		if (company == CompanyID::Invalid() || flow.company == company) sum += flow.amount;
	}
	return sum;
}

TEST_CASE("Company loans - rates, terms and what a loan is worth to its lender", "[corporate]")
{
	const BasisPoints base{500};
	CHECK(IsCompanyLoanRateAllowed(base, base));
	CHECK(IsCompanyLoanRateAllowed(BasisPoints{500 + COMPANY_LOAN_MAX_MARGIN.base()}, base));
	CHECK_FALSE(IsCompanyLoanRateAllowed(BasisPoints{499}, base)); // below the base rate: a gift of interest
	CHECK_FALSE(IsCompanyLoanRateAllowed(BasisPoints{501 + COMPANY_LOAN_MAX_MARGIN.base()}, base)); // usury moves money as "interest"
	CHECK_FALSE(IsCompanyLoanTermAllowed(COMPANY_LOAN_MIN_TERM_MONTHS - 1));
	CHECK(IsCompanyLoanTermAllowed(COMPANY_LOAN_MIN_TERM_MONTHS));
	CHECK(IsCompanyLoanTermAllowed(COMPANY_LOAN_MAX_TERM_MONTHS));
	CHECK_FALSE(IsCompanyLoanTermAllowed(COMPANY_LOAN_MAX_TERM_MONTHS + 1));

	/* Never more than face value; the worse the borrower, the less it is worth; collateral backs it. */
	auto value = [](Money owed, CreditGrade grade, Money collateral, int64_t leverage = 0) {
		return GetCompanyLoanValue(owed, GetCompanyLoanRecovery(grade, leverage), collateral);
	};
	CHECK(value(100'000, CreditGrade::AAA, 0) == 100'000);
	CHECK(value(100'000, CreditGrade::BB, 0) == 95'000);
	CHECK(value(100'000, CreditGrade::D, 0) == 25'000);
	CHECK(value(100'000, CreditGrade::D, 60'000) == 60'000);
	CHECK(value(100'000, CreditGrade::D, 500'000) == 100'000);
	CHECK(value(0, CreditGrade::AAA, 500'000) == 0);
	for (size_t g = 1; g < CREDIT_GRADE_COUNT; g++) {
		CHECK(value(100'000, static_cast<CreditGrade>(g), 0) <= value(100'000, static_cast<CreditGrade>(g - 1), 0));
	}

	/* A loan is worth what the borrower can pay (M2 review): whatever its grade (a newcomer is BB by assumption),
	 * a borrower that owes more than it owns pays its lenders at most what its assets cover. */
	CHECK(GetCompanyLoanRecovery(CreditGrade::AAA, 0) == BASIS_POINTS_FULL); // no net debt
	CHECK(GetCompanyLoanRecovery(CreditGrade::AAA, 10'000) == BASIS_POINTS_FULL); // debt as large as the assets: covered
	CHECK(GetCompanyLoanRecovery(CreditGrade::BB, 12'500) == BasisPoints{8'000}); // owes 125 % of what it owns: 80 %
	CHECK(GetCompanyLoanRecovery(CreditGrade::BB, 10'400) == BasisPoints{9'500}); // the grade's 95 % is less than the 96 % covered
	CHECK(GetCompanyLoanRecovery(CreditGrade::BB, CREDIT_LEVERAGE_UNBACKED) == BasisPoints{1'000}); // debt without assets
	CHECK(value(100'000, CreditGrade::BB, 0, 20'000) == 50'000);
	CHECK(value(100'000, CreditGrade::BB, 60'000, 20'000) == 60'000); // collateral still backs it
	/* Monotone: more leverage never makes a loan worth more, at every grade. */
	for (size_t g = 0; g < CREDIT_GRADE_COUNT; g++) {
		BasisPoints previous = BASIS_POINTS_FULL;
		for (int64_t leverage = 0; leverage <= CREDIT_LEVERAGE_UNBACKED; leverage += 2'500) {
			const BasisPoints recovery = GetCompanyLoanRecovery(static_cast<CreditGrade>(g), leverage);
			CHECK(recovery <= previous);
			CHECK(recovery >= BASIS_POINTS_NONE);
			previous = recovery;
		}
	}
}

TEST_CASE("Company loans - interest on the daily balance, maturity and early repayment", "[corporate]")
{
	CompanyLoanBook book;
	const CompanyID lender{0};
	const CompanyID borrower{1};
	CreditContext context;
	context.today = TimerGameEconomy::Date{15};
	context.month_start = LoanTestMonthStart;
	CompanyLoanTerms terms;
	terms.principal = 120'000;
	terms.rate = BasisPoints{1'000};
	terms.term_months = 6;
	const uint32_t id = book.Make(lender, borrower, terms, context);
	REQUIRE(book.Find(id) != nullptr);
	CHECK(book.Find(id)->maturity == TimerGameEconomy::Date{180});
	CHECK(book.GetOwed(borrower) == 120'000);

	/* Fifteen days of the first month accrue; interest is charged on the average daily balance, rounded up. */
	for (int day = 15; day < 30; day++) book.AccrueDay();
	CompanyAccounts accounts;
	accounts.cash = 1'000'000;
	accounts.available_cash = accounts.cash;
	context.today = TimerGameEconomy::Date{30};
	DebtSettlement month;
	const Money interest = book.ServiceMonth(borrower, accounts, context, 30, month);
	CHECK(interest == GetMonthInterest(120'000 * 15, BasisPoints{1'000}, 30));
	CHECK(interest == 500); // 120,000 x 10 % / 12 x 15 / 30
	CHECK(SumLoanFlows(month) == 0);
	CHECK(SumLoanFlows(month, lender) == interest);
	CHECK(accounts.cash == 1'000'000 - interest);

	/* An early partial repayment lowers the balance the month's interest is charged on. */
	CHECK(book.QuoteRepay(borrower, id, 20'000, accounts.available_cash, context).interest == 0);
	CHECK(book.QuoteRepay(lender, id, 20'000, accounts.available_cash, context).refusal == DebtRefusal::NotBorrower);
	CHECK(book.QuoteRepay(borrower, 99, 20'000, accounts.available_cash, context).refusal == DebtRefusal::UnknownLoan);
	CHECK(book.QuoteRepay(borrower, id, 0, accounts.available_cash, context).refusal == DebtRefusal::InvalidAmount);
	CHECK(book.QuoteRepay(borrower, id, 120'001, accounts.available_cash, context).refusal == DebtRefusal::RepayTooMuch);
	CHECK(book.QuoteRepay(borrower, id, 20'000, 19'999, context).refusal == DebtRefusal::NotEnoughCash);
	DebtSettlement repay;
	book.ExecuteRepay(borrower, id, 20'000, accounts.available_cash, context, repay);
	CHECK(SumLoanFlows(repay) == 0);
	CHECK(SumLoanFlows(repay, borrower) == -20'000);
	CHECK(book.GetOwed(borrower) == 100'000);

	/* A repayment in full settles the interest accrued so far. */
	for (int day = 0; day < 10; day++) book.AccrueDay();
	context.days_in_month = 30;
	const CompanyLoanQuote full = book.QuoteRepay(borrower, id, 100'000, accounts.available_cash, context);
	CHECK(full.interest == GetMonthInterest(100'000 * 10, BasisPoints{1'000}, 30));
	CHECK(full.cash == -(100'000 + full.interest));
	DebtSettlement settle;
	CHECK(book.ExecuteRepay(borrower, id, 100'000, accounts.available_cash, context, settle) == full.interest);
	CHECK(SumLoanFlows(settle) == 0);
	CHECK(book.TakeRepaid() == std::vector<uint32_t>{id});
	CHECK(book.loans.empty());
}

TEST_CASE("Company loans - unpaid interest and principal fall into arrears, and recover", "[corporate]")
{
	CompanyLoanBook book;
	const CompanyID lender{0};
	const CompanyID borrower{1};
	CreditContext context;
	context.today = TimerGameEconomy::Date{0};
	context.month_start = LoanTestMonthStart;
	CompanyLoanTerms terms;
	terms.principal = 60'000;
	terms.rate = BasisPoints{1'200};
	terms.term_months = 6;
	const uint32_t id = book.Make(lender, borrower, terms, context);

	/* Six penniless months: interest capitalised and overdue; at maturity the principal is overdue too. */
	CompanyAccounts broke;
	for (int month = 1; month <= 6; month++) {
		for (int day = 0; day < 30; day++) book.AccrueDay();
		context.today = TimerGameEconomy::Date{month * 30};
		DebtSettlement settlement;
		CHECK(book.ServiceMonth(borrower, broke, context, 30, settlement) == 0);
		CHECK(book.Find(id)->arrears_months == month);
	}
	const CompanyLoan &loan = *book.Find(id);
	CHECK(loan.principal > 60'000);
	CHECK(loan.arrears == loan.principal); // all of it overdue after maturity
	CHECK(book.GetArrears(borrower) == loan.principal);
	CHECK_FALSE(book.FindInconsistency().has_value());

	/* Collateral sold for less than the debt: the lender gets it all, the rest stays owed. */
	const Money before = loan.principal;
	DebtSettlement recovery;
	CHECK(book.Recover(id, 40'000, recovery) == 40'000);
	CHECK(SumLoanFlows(recovery) == 0);
	CHECK(SumLoanFlows(recovery, lender) == 40'000);
	CHECK(book.Find(id)->principal == before - 40'000);
	CHECK(book.Find(id)->arrears == before - 40'000);
	const Money left = book.Find(id)->principal;
	CHECK(book.ReduceByCollateral(id, left + 1'000) == left);
	CHECK(book.Find(id)->principal == 0);
	CHECK(book.Find(id)->arrears_months == 0);
}

TEST_CASE("Company loans - merging or removing a party", "[corporate]")
{
	CompanyLoanBook book;
	CreditContext context;
	context.month_start = LoanTestMonthStart;
	CompanyLoanTerms terms;
	terms.principal = 50'000;
	terms.rate = BasisPoints{800};
	terms.term_months = 12;
	const uint32_t ab = book.Make(CompanyID{0}, CompanyID{1}, terms, context);
	const uint32_t cb = book.Make(CompanyID{2}, CompanyID{1}, terms, context);
	const uint32_t bd = book.Make(CompanyID{1}, CompanyID{3}, terms, context);

	/* The lender of loan ab absorbs its borrower: a company cannot owe itself. */
	DebtSettlement merge;
	CHECK(book.ReplaceCompany(CompanyID{1}, CompanyID{0}, false, merge) == std::vector<uint32_t>{ab});
	CHECK(book.Find(ab) == nullptr);
	CHECK(book.Find(cb)->borrower == CompanyID{0});
	CHECK(book.Find(bd)->lender == CompanyID{0});

	/* Removal: what it owes is written off, what it lent is forgiven. */
	DebtSettlement removal;
	CHECK(book.WriteOffBorrower(CompanyID{0}, removal) == std::vector<uint32_t>{cb});
	CHECK(book.ForgiveLender(CompanyID{0}, removal) == std::vector<uint32_t>{bd});
	CHECK(book.loans.empty());
	CHECK(removal.flows.empty()); // no money moves: the debts are lost
}

TEST_CASE("Company loans - what a default brings the lender, and the interest over a term", "[corporate]")
{
	/* Kept collateral: shares worth what is owed, all of them when they are worth less. */
	CHECK(GetCompanyLoanCollateralRecovery(Money{200'000}, Money{150'000}, true) == Money{150'000});
	CHECK(GetCompanyLoanCollateralRecovery(Money{100'000}, Money{150'000}, true) == Money{100'000});
	/* Auctioned: at least the reserve, never more than is owed. */
	CHECK(GetCompanyLoanCollateralRecovery(Money{100'000}, Money{150'000}, false) == GetAuctionReserve(Money{100'000}));
	CHECK(GetCompanyLoanCollateralRecovery(Money{1'000'000}, Money{150'000}, false) == Money{150'000});
	CHECK(GetCompanyLoanCollateralRecovery(Money{0}, Money{150'000}, false) == Money{0});
	CHECK(GetCompanyLoanCollateralRecovery(Money{100'000}, Money{0}, true) == Money{0});
	/* More collateral never recovers less. */
	Money previous{0};
	for (int64_t value = 0; value <= 400'000; value += 7'919) {
		const Money recovered = GetCompanyLoanCollateralRecovery(Money{value}, Money{250'000}, false);
		CHECK(recovered >= previous);
		CHECK(recovered <= Money{250'000});
		previous = recovered;
	}

	/* A bullet loan: the same interest every month. */
	CHECK(GetCompanyLoanInterestOverTerm(Money{120'000}, BasisPoints{1'000}, 24) == GetMonthlyInterest(Money{120'000}, BasisPoints{1'000}) * 24);
	CHECK(GetCompanyLoanInterestOverTerm(Money{0}, BasisPoints{1'000}, 24) == Money{0});
	CHECK(GetCompanyLoanInterestOverTerm(Money{120'000}, BasisPoints{1'000}, 6) < GetCompanyLoanInterestOverTerm(Money{120'000}, BasisPoints{1'000}, 12));
}
