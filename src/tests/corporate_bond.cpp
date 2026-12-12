/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_bond.cpp Tests of bonds: the coupon's build-up, the schedule over leap years and
 * month ends, rounding against the issuer, the redemption premium, the leverage cap, every refusal,
 * and the bond book through issue, coupons and maturity, a missed maturity and an early redemption,
 * with exact conservation of money.
 */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../corporate/bond_book.h"

#include "../safeguards.h"

/**
 * The calendar of the tests: the first of the month a number of months after a date's month.
 * @param date The date.
 * @param months Months ahead.
 * @return The date.
 */
static TimerGameEconomy::Date BondTestMonthStart(TimerGameEconomy::Date date, uint months)
{
	const TimerGameEconomy::YearMonthDay ymd = TimerGameEconomy::ConvertDateToYMD(date);
	const uint month = ymd.month + months;
	return TimerGameEconomy::ConvertYMDToDate(ymd.year + static_cast<int32_t>(month / 12), static_cast<TimerGameEconomy::Month>(month % 12), 1);
}

/**
 * Make a date.
 * @param year The year.
 * @param month The month, 1 for January.
 * @param day The day of the month.
 * @return The date.
 */
static TimerGameEconomy::Date BondDate(int32_t year, uint month, uint day)
{
	return TimerGameEconomy::ConvertYMDToDate(TimerGameEconomy::Year{year}, static_cast<TimerGameEconomy::Month>(month - 1), static_cast<TimerGameEconomy::Day>(day));
}

/**
 * Make an issue a healthy listed company would request.
 * @param face The face value.
 * @param term The term in years.
 * @param today The day of the issue.
 * @return The request.
 */
static BondIssueRequest MakeIssue(Money face, uint8_t term, TimerGameEconomy::Date today)
{
	BondIssueRequest request;
	request.company = CompanyID{1};
	request.term_years = term;
	request.face = face;
	request.listed = true;
	request.grade = CreditGrade::A;
	request.in_arrears = false;
	request.total_debt = 0;
	request.asset_value = 10'000'000;
	request.cash = 100'000;
	request.context.base_rate = BasisPoints{500};
	request.context.today = today;
	request.context.month_start = BondTestMonthStart;
	return request;
}

/**
 * Add up the cash flows of a settlement.
 * @param settlement The settlement.
 * @return The sum over every party: zero when money is conserved.
 */
static Money SumBondFlows(const DebtSettlement &settlement)
{
	Money sum = 0;
	for (const DebtCashFlow &flow : settlement.flows) sum += flow.amount;
	return sum;
}

/**
 * Add up the cash flows of one party of a settlement.
 * @param settlement The settlement.
 * @param party The party.
 * @return The party's net flow.
 */
static Money SumBondFlowsOf(const DebtSettlement &settlement, DebtParty party)
{
	Money sum = 0;
	for (const DebtCashFlow &flow : settlement.flows) {
		if (flow.party == party) sum += flow.amount;
	}
	return sum;
}

TEST_CASE("Bonds - the coupon is the base rate, the rating spread and the term premium", "[corporate]")
{
	const BondCouponBuildUp five = GetBondCoupon(BasisPoints{500}, CreditGrade::BB, 5);
	CHECK(five.base == BasisPoints{500});
	CHECK(five.spread == GetCreditSpread(CreditGrade::BB));
	CHECK(five.term_premium == BasisPoints{50});
	CHECK(five.total == BasisPoints{750});

	/* The longer the term the dearer; the better the grade the cheaper. */
	CHECK(GetBondCoupon(BasisPoints{500}, CreditGrade::BB, 10).total > five.total);
	CHECK(GetBondCoupon(BasisPoints{500}, CreditGrade::BB, 20).total > GetBondCoupon(BasisPoints{500}, CreditGrade::BB, 10).total);
	CHECK(GetBondCoupon(BasisPoints{500}, CreditGrade::AAA, 5).total < five.total);
	/* Cheaper than the Union Commercial Bank at every term: base + 2 % + spread. */
	for (uint8_t term : BOND_TERMS_YEARS) CHECK(GetBondCoupon(BasisPoints{500}, CreditGrade::BB, term).total < BasisPoints{500 + 200} + GetCreditSpread(CreditGrade::BB));

	CHECK(GetBondTermIndex(5) == 0U);
	CHECK(GetBondTermIndex(20) == 2U);
	CHECK_FALSE(GetBondTermIndex(7).has_value());
	CHECK_FALSE(GetBondTermIndex(0).has_value());
}

TEST_CASE("Bonds - accrued coupons over leap years and month ends, rounded against the issuer", "[corporate]")
{
	const Money face = 1'000'000;
	const BasisPoints coupon{600};
	/* A full period pays half a year's interest whatever its length: 182 days in a leap year, 181 otherwise. */
	const int64_t leap_period = (BondDate(2000, 7, 1) - BondDate(2000, 1, 1)).base();
	const int64_t plain_period = (BondDate(2001, 7, 1) - BondDate(2001, 1, 1)).base();
	CHECK(leap_period == 182);
	CHECK(plain_period == 181);
	CHECK(GetBondAccruedCoupon(face, coupon, leap_period, leap_period) == 30'000);
	CHECK(GetBondAccruedCoupon(face, coupon, plain_period, plain_period) == 30'000);
	CHECK(GetBondAccruedCoupon(face, coupon, 91, leap_period) == 15'000);

	/* A short first period (issued on 15 January) pays its share by days, rounded up. */
	const int64_t first = (BondDate(2000, 7, 1) - BondDate(2000, 1, 15)).base();
	CHECK(first == 168);
	CHECK(GetBondAccruedCoupon(face, coupon, first, leap_period) == 27'693); // 27,692.3 rounded up
	/* Issued on the last day of a month: the period still starts on the first. */
	const int64_t month_end = (BondDate(2000, 7, 1) - BondDate(2000, 1, 31)).base();
	CHECK(GetBondAccruedCoupon(face, coupon, month_end, leap_period) == 25'055); // 152 days: 25,054.9 rounded up
	/* Never more than a full coupon, nothing for no days. */
	CHECK(GetBondAccruedCoupon(face, coupon, 400, leap_period) == 30'000);
	CHECK(GetBondAccruedCoupon(face, coupon, 0, leap_period) == 0);
	CHECK(GetBondAccruedCoupon(0, coupon, 91, leap_period) == 0);
	/* Rounded up: one pound at one basis point for a day is still a penny's worth of interest. */
	CHECK(GetBondAccruedCoupon(1, BasisPoints{1}, 1, 182) == 1);
}

TEST_CASE("Bonds - redemption premium, fee, leverage cap and overdue interest", "[corporate]")
{
	const Money face = 1'000'000;
	CHECK(GetBondRedemptionPremium(face, 0) == 0);
	CHECK(GetBondRedemptionPremium(face, -10) == 0);
	CHECK(GetBondRedemptionPremium(face, 1) == 10'000); // one year (or part of one): at least 1 %
	CHECK(GetBondRedemptionPremium(face, 12) == 10'000);
	CHECK(GetBondRedemptionPremium(face, 13) == 10'000); // two years at 0.5 %: still the minimum
	CHECK(GetBondRedemptionPremium(face, 5 * 12) == 25'000);
	CHECK(GetBondRedemptionPremium(face, 20 * 12) == 100'000);
	/* The more years left, the dearer. */
	for (int64_t months = 1; months < 20 * 12; months += 5) CHECK(GetBondRedemptionPremium(face, months) <= GetBondRedemptionPremium(face, months + 5));

	/* Months to maturity: a month begun counts; a leap day never adds a year (M2 review: 1826 days were six years). */
	CHECK(GetBondMonthsToMaturity(BondDate(2000, 3, 1), BondDate(2005, 3, 1)) == 60);
	CHECK(GetBondMonthsToMaturity(BondDate(2000, 3, 2), BondDate(2005, 3, 1)) == 60);
	CHECK(GetBondMonthsToMaturity(BondDate(2000, 2, 29), BondDate(2005, 3, 1)) == 61);
	CHECK(GetBondMonthsToMaturity(BondDate(2005, 2, 28), BondDate(2005, 3, 1)) == 1);
	CHECK(GetBondMonthsToMaturity(BondDate(2005, 3, 1), BondDate(2005, 3, 1)) == 0);
	CHECK(GetBondMonthsToMaturity(BondDate(2006, 1, 1), BondDate(2005, 3, 1)) == 0);
	CHECK(GetBondRedemptionPremium(face, GetBondMonthsToMaturity(BondDate(2000, 3, 1), BondDate(2005, 3, 1))) == 25'000);

	CHECK(GetBondUnderwritingFee(1'000'000) == 20'000);
	CHECK(GetBondUnderwritingFee(1) == 1); // rounded up

	CHECK(GetBondMaxFace(200'000, 1'000'000) == 300'000);
	CHECK(GetBondMaxFace(500'000, 1'000'000) == 0);
	CHECK(GetBondMaxFace(900'000, 1'000'000) == 0);
	CHECK(GetBondMaxFace(0, 0) == 0);

	CHECK(GetBondOverdueInterest(100'000, BasisPoints{600}) == 667); // 8 % a year, a month, rounded up
	CHECK(GetBondOverdueInterest(0, BasisPoints{600}) == 0);
}

TEST_CASE("Bonds - every refusal of an issue and a redemption", "[corporate]")
{
	BondBook book;
	const TimerGameEconomy::Date today = BondDate(2000, 3, 10);
	CHECK(book.QuoteIssue(MakeIssue(500'000, 5, today)).IsAllowed());

	BondIssueRequest request = MakeIssue(500'000, 5, today);
	request.listed = false;
	CHECK(book.QuoteIssue(request).refusal == DebtRefusal::NotListed);
	request = MakeIssue(500'000, 5, today);
	request.in_arrears = true;
	CHECK(book.QuoteIssue(request).refusal == DebtRefusal::InArrears);
	request = MakeIssue(500'000, 5, today);
	request.grade = CreditGrade::B;
	CHECK(book.QuoteIssue(request).refusal == DebtRefusal::GradeTooLow);
	request.grade = BOND_MIN_GRADE;
	CHECK(book.QuoteIssue(request).IsAllowed());
	CHECK(book.QuoteIssue(MakeIssue(500'000, 7, today)).refusal == DebtRefusal::InvalidTerm);
	CHECK(book.QuoteIssue(MakeIssue(0, 5, today)).refusal == DebtRefusal::InvalidAmount);
	CHECK(book.QuoteIssue(MakeIssue(-5, 5, today)).refusal == DebtRefusal::InvalidAmount);
	CHECK(book.QuoteIssue(MakeIssue(BOND_MIN_FACE - 1, 5, today)).refusal == DebtRefusal::BelowMinimum);
	request = MakeIssue(500'000, 5, today);
	request.total_debt = 4'800'000; // 50 % of 10 M leaves 200 k
	CHECK(book.QuoteIssue(request).refusal == DebtRefusal::AboveLeverageCap);
	CHECK(book.QuoteIssue(request).max_face == 200'000);
	request.face = 200'000;
	CHECK(book.QuoteIssue(request).IsAllowed());
	request = MakeIssue(500'000, 5, today);
	request.cash = Money::max() - 100;
	CHECK(book.QuoteIssue(request).refusal == DebtRefusal::TooMuchCash);

	DebtSettlement settlement;
	for (size_t i = 0; i < BOND_MAX_OUTSTANDING; i++) book.ExecuteIssue(MakeIssue(100'000, 5, today), settlement);
	CHECK(book.QuoteIssue(MakeIssue(100'000, 5, today)).refusal == DebtRefusal::TooManyBonds);

	/* Redemption: only the issuer's own bond, only with the cash. */
	const BondRedeemRequest redeem{CompanyID{1}, book.bonds.front().id, 1'000'000, request.context};
	CHECK(book.QuoteRedemption(redeem).IsAllowed());
	CHECK(book.QuoteRedemption({CompanyID{2}, redeem.bond, 1'000'000, request.context}).refusal == DebtRefusal::UnknownBond);
	CHECK(book.QuoteRedemption({CompanyID{1}, 999, 1'000'000, request.context}).refusal == DebtRefusal::UnknownBond);
	const BondQuote poor = book.QuoteRedemption({CompanyID{1}, redeem.bond, 50'000, request.context});
	CHECK(poor.refusal == DebtRefusal::NotEnoughCash);
	CHECK(poor.cash < -50'000);
	CHECK_FALSE(book.FindInconsistency().has_value());
}

TEST_CASE("Bonds - issue, coupons twice a year, repaid at maturity; money is conserved", "[corporate]")
{
	BondBook book;
	const TimerGameEconomy::Date issued = BondDate(2000, 1, 15);
	const BondIssueRequest request = MakeIssue(1'000'000, 5, issued);
	const BondQuote quote = book.QuoteIssue(request);
	REQUIRE(quote.IsAllowed());
	CHECK(quote.coupon.total == BasisPoints{500 + 50 + 50}); // base, A spread, five years
	CHECK(quote.first_coupon == BondDate(2000, 7, 1));
	CHECK(quote.maturity == BondDate(2005, 1, 1));
	CHECK(quote.first_coupon_amount == 27'693);
	CHECK(quote.cash == 1'000'000 - 20'000);

	DebtSettlement issue;
	const uint32_t id = book.ExecuteIssue(request, issue);
	CHECK(id == DEBT_FIRST_ID);
	CHECK(SumBondFlows(issue) == 0);
	CHECK(SumBondFlowsOf(issue, DebtParty::Company) == quote.cash);
	CHECK(SumBondFlowsOf(issue, DebtParty::Fees) == quote.fee);
	CHECK(book.GetDebt(CompanyID{1}) == 1'000'000);

	/* Serve every first of a month until maturity with plenty of cash: coupons on 1 July and 1 January. */
	CompanyAccounts accounts;
	accounts.cash = 10'000'000;
	accounts.available_cash = accounts.cash;
	Money coupons = 0;
	Money principal = 0;
	CreditContext context = request.context;
	for (TimerGameEconomy::Date day = BondTestMonthStart(issued, 1); day <= BondDate(2005, 1, 1); day = BondTestMonthStart(day, 1)) {
		context.today = day;
		DebtSettlement month;
		coupons += book.ServiceMonth(CompanyID{1}, accounts, context, month);
		CHECK(SumBondFlows(month) == 0);
		for (const DebtCashFlow &flow : month.flows) {
			if (flow.party == DebtParty::Company && flow.category == LedgerCategory::BondPrincipal) principal -= flow.amount;
		}
		const TimerGameEconomy::YearMonthDay ymd = TimerGameEconomy::ConvertDateToYMD(day);
		const bool coupon_day = ymd.month == 0 || ymd.month == 6;
		CHECK(std::ranges::any_of(month.events, [](const DebtEvent &e) { return e.kind == DebtEventKind::CouponPaid; }) == coupon_day);
	}
	/* Nine full coupons of 30,000 and the short first one. */
	CHECK(coupons == 27'693 + 9 * 30'000);
	CHECK(principal == 1'000'000);
	CHECK(accounts.cash == 10'000'000 - coupons - principal);
	CHECK(book.bonds.empty());
	CHECK(book.GetDebt(CompanyID{1}) == 0);
}

TEST_CASE("Bonds - a maturity the cash does not cover is overdue, costs interest, and is collected later", "[corporate]")
{
	BondBook book;
	const BondIssueRequest request = MakeIssue(500'000, 5, BondDate(2000, 1, 1));
	DebtSettlement issue;
	book.ExecuteIssue(request, issue);
	const Bond bond = book.bonds.front();
	CHECK(bond.accrual_start == bond.period_start); // issued on the first: the first coupon is a full one

	CompanyAccounts accounts;
	accounts.cash = 10'000;
	accounts.available_cash = accounts.cash;
	CreditContext context = request.context;
	context.today = bond.maturity;
	/* Jump to maturity: the schedule says the last coupon and the principal are due today. */
	Bond &mutable_bond = book.bonds.front();
	mutable_bond.accrual_start = BondDate(2004, 7, 1);
	mutable_bond.period_start = BondDate(2004, 7, 1);
	mutable_bond.next_coupon = bond.maturity;
	DebtSettlement month;
	const Money paid = book.ServiceMonth(CompanyID{1}, accounts, context, month);
	CHECK(paid == 10'000);
	CHECK(accounts.available_cash == 0);
	const Money full_coupon = GetBondAccruedCoupon(500'000, bond.coupon, 1, 1);
	REQUIRE(book.bonds.size() == 1);
	CHECK(book.bonds.front().coupons_overdue == full_coupon - 10'000);
	CHECK(book.bonds.front().principal_overdue == 500'000);
	CHECK(book.bonds.front().HasMatured());
	CHECK(book.GetArrears(CompanyID{1}) == full_coupon - 10'000 + 500'000);
	CHECK(std::ranges::count_if(month.events, [](const DebtEvent &e) { return e.kind == DebtEventKind::PaymentMissed; }) == 2);
	CHECK_FALSE(book.FindInconsistency().has_value());

	/* A month later the overdue amounts cost interest; then the cash arrives and everything is collected. */
	const Money overdue = book.GetArrears(CompanyID{1});
	accounts.cash = 2'000'000;
	accounts.available_cash = accounts.cash;
	context.today = BondTestMonthStart(context.today, 1);
	DebtSettlement later;
	const Money interest = book.ServiceMonth(CompanyID{1}, accounts, context, later);
	CHECK(interest == full_coupon - 10'000 + GetBondOverdueInterest(overdue, bond.coupon));
	CHECK(accounts.cash == 2'000'000 - overdue - GetBondOverdueInterest(overdue, bond.coupon));
	CHECK(book.bonds.empty());
	CHECK(std::ranges::any_of(later.events, [](const DebtEvent &e) { return e.kind == DebtEventKind::BondRepaid; }));
	CHECK(SumBondFlows(later) == 0);
}

TEST_CASE("Bonds - early redemption at a premium with the accrued coupon", "[corporate]")
{
	BondBook book;
	const BondIssueRequest request = MakeIssue(1'000'000, 10, BondDate(2000, 1, 1));
	DebtSettlement issue;
	const uint32_t id = book.ExecuteIssue(request, issue);
	CreditContext context = request.context;
	context.today = BondDate(2000, 4, 1); // 91 of 182 days into the first period
	const BondRedeemRequest redeem{CompanyID{1}, id, 5'000'000, context};
	const BondQuote quote = book.QuoteRedemption(redeem);
	REQUIRE(quote.IsAllowed());
	const Money full = GetBondAccruedCoupon(1'000'000, book.bonds.front().coupon, 1, 1);
	CHECK(quote.accrued == GetBondAccruedCoupon(1'000'000, book.bonds.front().coupon, 91, 182));
	CHECK(quote.accrued * 2 >= full);
	CHECK(quote.premium == GetBondRedemptionPremium(1'000'000, GetBondMonthsToMaturity(context.today, BondDate(2010, 1, 1))));
	CHECK(quote.premium == 50'000); // ten years left (rounded up) at 0.5 %
	CHECK(quote.cash == -(1'000'000 + quote.premium + quote.accrued));

	DebtSettlement settlement;
	CHECK(book.ExecuteRedemption(redeem, settlement) == quote.accrued);
	CHECK(SumBondFlows(settlement) == 0);
	CHECK(SumBondFlowsOf(settlement, DebtParty::Company) == quote.cash);
	CHECK(book.bonds.empty());
	CHECK(book.QuoteRedemption(redeem).refusal == DebtRefusal::UnknownBond);
	/* Numbers are never reused. */
	DebtSettlement again;
	CHECK(book.ExecuteIssue(request, again) == id + 1);
}

TEST_CASE("Bonds - overflow and extreme amounts saturate instead of wrapping", "[corporate]")
{
	const Money huge = Money::max();
	CHECK(GetBondAccruedCoupon(huge, BasisPoints{3'000}, 182, 182) > 0);
	CHECK(GetBondRedemptionPremium(huge, 20 * 12) > 0);
	CHECK(GetBondUnderwritingFee(huge) > 0);
	CHECK(GetBondMaxFace(0, huge) > 0);
	CHECK(GetBondOverdueInterest(huge, BasisPoints{3'000}) > 0);
}
