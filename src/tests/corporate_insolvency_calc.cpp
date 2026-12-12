/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_insolvency_calc.cpp Tests of the pure formulas of the insolvency ladder: the
 * waterfall in order of seniority, the settlement of a restructuring for every kind of company
 * (solvent, insolvent, worthless, without an exchange), its conservation of every pound and share,
 * absolute priority (shareholders never gain from what creditors lose), the term loan's schedule, the
 * court's rules (distress, the decade, the probation's ceiling, the claw-back) and the directors' rule.
 */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../corporate/auction_calc.h"
#include "../corporate/credit_calc.h"
#include "../corporate/finance_director_calc.h"
#include "../corporate/insolvency_calc.h"
#include "../corporate/restructured_loan_calc.h"
#include "../corporate/stock_calc.h"
#include "../core/random_func.hpp"

#include "../safeguards.h"

/**
 * The calendar of the tests.
 * @param date The date.
 * @param months Months ahead.
 * @return The first day of that month.
 */
static TimerGameEconomy::Date CourtCalcMonthStart(TimerGameEconomy::Date date, uint months)
{
	const TimerGameEconomy::YearMonthDay ymd = TimerGameEconomy::ConvertDateToYMD(date);
	const uint month = ymd.month + months;
	return TimerGameEconomy::ConvertYMDToDate(ymd.year + static_cast<int32_t>(month / 12), static_cast<TimerGameEconomy::Month>(month % 12), 1);
}

/**
 * Check that a plan settles every claim exactly, and the share counts add up.
 * @param inputs The inputs.
 * @param plan The plan.
 */
static void CheckPlanConserves(const RestructuringInputs &inputs, const RestructuringPlan &plan)
{
	REQUIRE(plan.claims.size() == inputs.claims.size());
	Money owed = 0;
	ShareCount shares{0};
	for (size_t i = 0; i < plan.claims.size(); i++) {
		const RestructuringClaimOutcome &o = plan.claims[i];
		CHECK(o.owed == std::max<Money>(inputs.claims[i].owed, 0));
		CHECK(o.swept + o.termed + o.converted + o.written_off == o.owed);
		CHECK(o.swept >= 0);
		CHECK(o.termed >= 0);
		CHECK(o.converted >= 0);
		CHECK(o.written_off >= 0);
		CHECK(o.shares >= 0);
		owed += o.owed;
		shares += o.shares;
	}
	CHECK(owed == plan.owed);
	CHECK(shares == plan.new_shares);
	CHECK(plan.swept + plan.termed + plan.converted + plan.written_off == plan.owed);
	CHECK(plan.swept <= std::max<Money>(inputs.cash - inputs.cash_reserve, 0));
}

/**
 * Make the inputs of a listed company with 10,000 founder and 10,000 public shares.
 * @param equity Its equity before.
 * @param claims Its claims.
 * @return The inputs, without cash or capacity.
 */
static RestructuringInputs MakeCourtInputs(Money equity, std::vector<InsolvencyClaimInput> claims)
{
	RestructuringInputs inputs;
	inputs.claims = std::move(claims);
	inputs.equity = equity;
	inputs.total_shares = ShareCount{20'000};
	inputs.founder_shares = ShareCount{10'000};
	inputs.listed = true;
	inputs.term_rate = BasisPoints{600};
	return inputs;
}

TEST_CASE("Insolvency - the waterfall pays senior claims before junior ones, in proportion within a rank", "[corporate]")
{
	const std::vector<InsolvencyClaimInput> claims{{DebtSeniority::Senior, 300}, {DebtSeniority::Junior, 500}, {DebtSeniority::Senior, 100}};
	CHECK(PayInPriority(0, claims) == std::vector<Money>{0, 0, 0});
	CHECK(PayInPriority(200, claims) == std::vector<Money>{150, 0, 50});
	CHECK(PayInPriority(400, claims) == std::vector<Money>{300, 0, 100});
	CHECK(PayInPriority(650, claims) == std::vector<Money>{300, 250, 100});
	CHECK(PayInPriority(5'000, claims) == std::vector<Money>{300, 500, 100});
	CHECK(PayInPriority(-10, claims) == std::vector<Money>{0, 0, 0});

	/* Rounding: every penny is paid, none above what is owed. */
	const std::vector<InsolvencyClaimInput> odd{{DebtSeniority::Senior, 1}, {DebtSeniority::Senior, 1}, {DebtSeniority::Senior, 1}};
	const std::vector<Money> paid = PayInPriority(2, odd);
	CHECK(paid[0] + paid[1] + paid[2] == 2);
	for (const Money &part : paid) CHECK(part <= 1);
}

TEST_CASE("Insolvency - sharing pro rata never pays more than owed and pays the whole amount", "[corporate]")
{
	Randomizer random;
	random.SetSeed(5);
	for (int run = 0; run < 2'000; run++) {
		std::vector<Money> owed;
		const size_t count = 1 + random.Next(6);
		Money total = 0;
		for (size_t i = 0; i < count; i++) {
			owed.push_back(Money{static_cast<int64_t>(random.Next(1'000'000))});
			total += owed.back();
		}
		const Money amount{static_cast<int64_t>(random.Next(2'000'000))};
		const std::vector<Money> paid = DistributeProRata(amount, owed);
		Money sum = 0;
		for (size_t i = 0; i < count; i++) {
			CHECK(paid[i] >= 0);
			CHECK(paid[i] <= owed[i]);
			sum += paid[i];
		}
		CHECK(sum == std::min(amount, total));
	}
}

TEST_CASE("Insolvency - a solvent company's creditors are paid in shares worth what is cancelled", "[corporate]")
{
	/* Equity 800k, owed 600k to two banks and a lending company; no cash, no capacity: the term loan is empty. */
	RestructuringInputs inputs = MakeCourtInputs(800'000, {{DebtSeniority::Senior, 300'000}, {DebtSeniority::Senior, 100'000}, {DebtSeniority::Junior, 200'000}});
	const RestructuringPlan plan = PlanRestructuring(inputs);
	CheckPlanConserves(inputs, plan);
	CHECK(plan.termed == 0);
	CHECK(plan.written_off == 0); // no haircut: the shareholders bear the cost before any creditor
	CHECK(plan.converted == 600'000);
	CHECK(plan.equity_after == 1'400'000);
	/* The creditors own 600 / 1400 of the company: 15,000 new shares on 20,000. */
	CHECK(plan.new_shares == ShareCount{15'000});
	CHECK(plan.creditor_stake == BasisPoints{4'285});
	CHECK(plan.founder_stake_before == BasisPoints{5'000});
	CHECK(plan.founder_stake_after == BasisPoints{2'857});
	/* The old shareholders keep exactly their equity: 20,000 of 35,000 shares of 1.4M is 800k. */
	CHECK(MulDivSaturating(1'400'000, 20'000, 35'000, Rounding::Down) == 800'000);
}

TEST_CASE("Insolvency - an insolvent company's creditors take the company but the floor, seniors first", "[corporate]")
{
	/* Equity -200k; owed 300k senior and 200k junior: cancelling all 500k leaves equity of 300k. */
	RestructuringInputs inputs = MakeCourtInputs(-200'000, {{DebtSeniority::Senior, 300'000}, {DebtSeniority::Junior, 200'000}});
	const RestructuringPlan plan = PlanRestructuring(inputs);
	CheckPlanConserves(inputs, plan);
	CHECK(plan.equity_after == 300'000);
	/* The old shareholders keep the floor (10 %); the creditors get 270k of value, seniors first. */
	CHECK(plan.converted == 270'000);
	CHECK(plan.claims[0].converted == 270'000);
	CHECK(plan.claims[0].written_off == 30'000);
	CHECK(plan.claims[1].converted == 0); // the junior creditor is paid after the seniors are whole
	CHECK(plan.claims[1].written_off == 200'000);
	CHECK(plan.claims[1].shares == ShareCount{0});
	CHECK(plan.creditor_stake == BasisPoints{9'000});
	CHECK(plan.new_shares == ShareCount{180'000});
	CHECK(plan.founder_stake_after == BasisPoints{500});
}

TEST_CASE("Insolvency - the new shares are priced on the company as it will be after the settlement", "[corporate]")
{
	/* As above (equity -200k, owed 300k senior and 200k junior), but the trailing earnings of 50k carry 100k of the
	 * claims' interest and the default's grade (multiple 4x); afterwards the interest is gone (no term loan) and the
	 * probation's grade applies (7x). Priced on the company before, the creditors took 90 % and wrote off 230k, and
	 * the old shareholders' floor was worth several times its 10 % once the market saw the company as it is (M2 review). */
	RestructuringInputs inputs = MakeCourtInputs(-200'000, {{DebtSeniority::Senior, 300'000}, {DebtSeniority::Junior, 200'000}});
	inputs.annual_earnings = 50'000;
	inputs.annual_interest = 100'000;
	inputs.multiple_before = BasisPoints{40'000};
	inputs.multiple_after = BasisPoints{70'000};
	const Money revaluation = GetEarningsValue(150'000, BasisPoints{70'000}) - GetEarningsValue(50'000, BasisPoints{40'000});
	REQUIRE(revaluation > 0);
	CHECK(GetRestructuringRevaluation(inputs, 0) == revaluation);

	const RestructuringPlan plan = PlanRestructuring(inputs);
	CheckPlanConserves(inputs, plan);
	CHECK(plan.revaluation == revaluation);
	CHECK(plan.equity_after == -200'000 + 500'000 + revaluation);
	REQUIRE(plan.equity_after >= 500'000);
	/* The company as it will be is worth more than everything cancelled: nobody loses, the creditors take shares worth their claims. */
	CHECK(plan.written_off == 0);
	CHECK(plan.converted == 500'000);
	/* At the value afterwards the creditors' shares are worth what they were owed (to a share), and no more. */
	const int64_t after = 20'000 + plan.new_shares.base();
	const Money creditors_worth = MulDivSaturating(static_cast<int64_t>(plan.equity_after), plan.new_shares.base(), after, Rounding::Down);
	const Money one_share = MulDivSaturating(static_cast<int64_t>(plan.equity_after), 1, after, Rounding::Up);
	CHECK(creditors_worth >= 500'000);
	CHECK(creditors_worth <= 500'000 + one_share);

	/* The same company priced as before the settlement: the old pricing, kept for a company the exchange does not value. */
	RestructuringInputs stale = inputs;
	stale.annual_interest = 0;
	stale.multiple_after = stale.multiple_before;
	const RestructuringPlan old = PlanRestructuring(stale);
	CheckPlanConserves(stale, old);
	CHECK(old.revaluation == 0);
	CHECK(old.written_off == 230'000);
	CHECK(plan.founder_stake_after > old.founder_stake_after);

	/* The restructured loan's own interest counts against the company afterwards; a worse grade afterwards lowers the value. */
	CHECK(GetRestructuringRevaluation(inputs, 100'000) < GetRestructuringRevaluation(inputs, 0));
	RestructuringInputs downgraded = inputs;
	downgraded.annual_interest = 0;
	downgraded.multiple_after = BasisPoints{30'000};
	CHECK(GetRestructuringRevaluation(downgraded, 0) < 0);
	/* More of the old interest ended never costs the old shareholders. */
	BasisPoints previous{0};
	for (Money interest = 0; interest <= 200'000; interest += 25'000) {
		RestructuringInputs varied = inputs;
		varied.annual_interest = interest;
		const RestructuringPlan p = PlanRestructuring(varied);
		CheckPlanConserves(varied, p);
		CHECK(p.founder_stake_after >= previous);
		previous = p.founder_stake_after;
	}
}

TEST_CASE("Insolvency - a worthless company's shares go to its most senior creditors, the old shareholders keep the floor", "[corporate]")
{
	RestructuringInputs inputs = MakeCourtInputs(-900'000, {{DebtSeniority::Junior, 100'000}, {DebtSeniority::Senior, 300'000}});
	const RestructuringPlan plan = PlanRestructuring(inputs);
	CheckPlanConserves(inputs, plan);
	CHECK(plan.equity_after < 0);
	CHECK(plan.converted == 0);
	CHECK(plan.written_off == 400'000);
	CHECK(plan.claims[0].shares == ShareCount{0});
	CHECK(plan.claims[1].shares == plan.new_shares);
	CHECK(plan.creditor_stake == BasisPoints{9'000});
}

TEST_CASE("Insolvency - without a stock exchange only the shortfall is written off, juniors first, the rest termed out", "[corporate]")
{
	RestructuringInputs inputs = MakeCourtInputs(-150'000, {{DebtSeniority::Senior, 300'000}, {DebtSeniority::Junior, 100'000}});
	inputs.exchange_open = false;
	const RestructuringPlan plan = PlanRestructuring(inputs);
	CheckPlanConserves(inputs, plan);
	CHECK(plan.new_shares == ShareCount{0});
	CHECK(plan.written_off == 150'000);
	CHECK(plan.claims[1].written_off == 100'000);
	CHECK(plan.claims[0].written_off == 50'000);
	CHECK(plan.termed == 250'000);
	CHECK(plan.equity_after == 0); // the founder gains nothing: the equity is brought to zero, no further

	/* A solvent company without an exchange: nothing is written off, everything is termed out. */
	inputs.equity = 500'000;
	const RestructuringPlan solvent = PlanRestructuring(inputs);
	CheckPlanConserves(inputs, solvent);
	CHECK(solvent.written_off == 0);
	CHECK(solvent.termed == 400'000);
}

TEST_CASE("Insolvency - the sweep pays cash above the reserve to the senior creditors first", "[corporate]")
{
	RestructuringInputs inputs = MakeCourtInputs(1'000'000, {{DebtSeniority::Junior, 100'000}, {DebtSeniority::Senior, 100'000}});
	inputs.cash = 170'000;
	inputs.cash_reserve = 20'000;
	const RestructuringPlan plan = PlanRestructuring(inputs);
	CheckPlanConserves(inputs, plan);
	CHECK(plan.claims[1].swept == 100'000);
	CHECK(plan.claims[0].swept == 50'000);
	CHECK(plan.swept == 150'000);
}

TEST_CASE("Insolvency - the term loan is what the company can serve, at most half, seniors first", "[corporate]")
{
	RestructuringInputs inputs = MakeCourtInputs(500'000, {{DebtSeniority::Senior, 400'000}, {DebtSeniority::Junior, 400'000}});
	/* No capacity: no term loan. */
	CHECK(PlanRestructuring(inputs).termed == 0);

	/* Ample capacity: half of what is owed, all of it to the senior claim. */
	inputs.annual_capacity = 10'000'000;
	RestructuringPlan plan = PlanRestructuring(inputs);
	CheckPlanConserves(inputs, plan);
	CHECK(plan.termed == 400'000);
	CHECK(plan.claims[0].termed == 400'000);
	CHECK(plan.claims[1].termed == 0);
	CHECK(plan.installments == INSOLVENCY_MIN_INSTALLMENTS);

	/* Some capacity: the most the company can serve over the longest schedule. */
	inputs.annual_capacity = 20'000;
	plan = PlanRestructuring(inputs);
	CheckPlanConserves(inputs, plan);
	CHECK(plan.termed == GetTermLoanCapacity(20'000, inputs.term_rate));
	CHECK(plan.termed > 0);
	CHECK(plan.installments == INSOLVENCY_MAX_INSTALLMENTS);
	/* A year's principal and interest fit the capacity. */
	const Money year = Money{MulDivSaturating(static_cast<int64_t>(plan.termed), 12, plan.installments, Rounding::Up)} + ApplyBasisPoints(plan.termed, inputs.term_rate, Rounding::Up);
	CHECK(year <= 20'000 + 1);
}

TEST_CASE("Insolvency - installments: the fewest the capacity allows, within the court's bounds", "[corporate]")
{
	CHECK(GetTermLoanInstallments(0, 100'000, BasisPoints{500}) == 0);
	CHECK(GetTermLoanInstallments(1'000, 1'000'000, BasisPoints{500}) == INSOLVENCY_MIN_INSTALLMENTS);
	CHECK(GetTermLoanInstallments(1'000'000, 0, BasisPoints{500}) == INSOLVENCY_MAX_INSTALLMENTS);
	/* 400k at 5 %: 20k interest a year; with 120k a year of capacity, 100k a year of principal: 48 months. */
	CHECK(GetTermLoanInstallments(400'000, 120'000, BasisPoints{500}) == 48);
	/* More capacity never needs more installments. */
	uint16_t last = INSOLVENCY_MAX_INSTALLMENTS;
	for (int64_t capacity = 10'000; capacity < 2'000'000; capacity += 10'000) {
		const uint16_t n = GetTermLoanInstallments(400'000, capacity, BasisPoints{500});
		CHECK(n <= last);
		last = n;
	}
}

TEST_CASE("Insolvency - settlements conserve every pound and share and follow absolute priority", "[corporate]")
{
	Randomizer random;
	random.SetSeed(42);
	for (int run = 0; run < 3'000; run++) {
		std::vector<InsolvencyClaimInput> claims;
		const size_t count = 1 + random.Next(6);
		for (size_t i = 0; i < count; i++) claims.push_back({random.Next(3) == 0 ? DebtSeniority::Junior : DebtSeniority::Senior, Money{static_cast<int64_t>(random.Next(2'000'000))}});
		RestructuringInputs inputs = MakeCourtInputs(Money{static_cast<int64_t>(random.Next(4'000'000)) - 2'000'000}, claims);
		inputs.cash = random.Next(500'000);
		inputs.cash_reserve = random.Next(100'000);
		inputs.annual_capacity = random.Next(300'000);
		inputs.exchange_open = random.Next(5) != 0;
		const RestructuringPlan plan = PlanRestructuring(inputs);
		CheckPlanConserves(inputs, plan);

		/* The founder never ends with less than the floor of the shares it had. */
		if (plan.new_shares > 0) CHECK(plan.founder_stake_after >= ApplyBasisPoints(Money{plan.founder_stake_before.base()}, INSOLVENCY_OLD_EQUITY_FLOOR, Rounding::Down) - 1);
		/* Absolute priority: the old shareholders' value afterwards is at most their positive equity, or the floor of a company that had none. */
		if (inputs.exchange_open && plan.new_shares > 0 && plan.equity_after > 0) {
			const ShareCount total = inputs.total_shares + plan.new_shares;
			const Money old_value = MulDivSaturating(static_cast<int64_t>(plan.equity_after), inputs.total_shares.base(), total.base(), Rounding::Down);
			const Money floor_value = ApplyBasisPoints(plan.equity_after, INSOLVENCY_OLD_EQUITY_FLOOR, Rounding::Up);
			CHECK(old_value <= std::max(std::max<Money>(inputs.equity, 0), floor_value) + 1);
		}
		/* A creditor is written off only when the shares cannot pay it: never by a solvent company with an exchange. */
		if (inputs.exchange_open && inputs.equity >= 0 && plan.new_shares > 0 && plan.equity_after > 0) {
			const Money cancelled = plan.owed - plan.swept - plan.termed;
			if (cancelled <= ApplyBasisPoints(plan.equity_after, BasisPoints{BASIS_POINTS_PER_UNIT - INSOLVENCY_OLD_EQUITY_FLOOR.base()}, Rounding::Down)) CHECK(plan.written_off == 0);
		}
		/* Seniors are served before juniors: no junior claim is converted while a senior one is written off. */
		bool senior_lost = false;
		for (size_t i = 0; i < count; i++) senior_lost |= claims[i].seniority == DebtSeniority::Senior && plan.claims[i].written_off > 0;
		if (senior_lost && inputs.exchange_open) {
			for (size_t i = 0; i < count; i++) {
				if (claims[i].seniority == DebtSeniority::Junior) CHECK(plan.claims[i].converted == 0);
			}
		}
	}
}

TEST_CASE("Insolvency - more equity never costs the founder, more debt never helps it", "[corporate]")
{
	BasisPoints last{0};
	for (int64_t equity = -1'000'000; equity <= 3'000'000; equity += 50'000) {
		const RestructuringPlan plan = PlanRestructuring(MakeCourtInputs(equity, {{DebtSeniority::Senior, 600'000}, {DebtSeniority::Junior, 200'000}}));
		CHECK(plan.founder_stake_after >= last);
		last = plan.founder_stake_after;
	}
	BasisPoints previous{BASIS_POINTS_PER_UNIT};
	for (int64_t owed = 0; owed <= 2'000'000; owed += 50'000) {
		const RestructuringPlan plan = PlanRestructuring(MakeCourtInputs(500'000, {{DebtSeniority::Senior, owed}}));
		CHECK(plan.founder_stake_after <= previous);
		previous = plan.founder_stake_after;
	}
}

TEST_CASE("Insolvency - a private company with outside shareholders is listed by the court", "[corporate]")
{
	RestructuringInputs inputs = MakeCourtInputs(100'000, {{DebtSeniority::Senior, 300'000}});
	inputs.total_shares = ShareCount{10'000};
	inputs.listed = false;
	const RestructuringPlan plan = PlanRestructuring(inputs);
	CHECK(plan.lists_company);
	CHECK(plan.new_shares > 0);
	inputs.claims = {};
	CHECK_FALSE(PlanRestructuring(inputs).lists_company);
}

TEST_CASE("Insolvency - the court's rules: distress, the decade, the settlement day, the ceiling, the claw-back", "[corporate]")
{
	/* Distress: in arrears, or what falls due beyond the cash and the Crown's headroom. */
	CHECK(IsCompanyInDistress(true, 0, 1'000'000, 0));
	CHECK_FALSE(IsCompanyInDistress(false, 100, 60, 40));
	CHECK(IsCompanyInDistress(false, 101, 60, 40));
	CHECK(IsCompanyInDistress(false, 1, -500, 0));

	/* Once per decade: exactly ten years from the settlement's first of the month. */
	const TimerGameEconomy::Date settled = TimerGameEconomy::ConvertYMDToDate(TimerGameEconomy::Year{1960}, 3, 1);
	CHECK(MayRestructureAgain(TimerGameEconomy::Date{}, settled, CourtCalcMonthStart));
	CHECK_FALSE(MayRestructureAgain(settled, settled, CourtCalcMonthStart));
	CHECK_FALSE(MayRestructureAgain(settled, TimerGameEconomy::ConvertYMDToDate(TimerGameEconomy::Year{1970}, 2, 28), CourtCalcMonthStart));
	CHECK(MayRestructureAgain(settled, TimerGameEconomy::ConvertYMDToDate(TimerGameEconomy::Year{1970}, 3, 1), CourtCalcMonthStart));

	/* The settlement is the first of a month at least four weeks away. */
	CHECK(GetSettlementDate(TimerGameEconomy::ConvertYMDToDate(TimerGameEconomy::Year{1960}, 0, 1), CourtCalcMonthStart) == TimerGameEconomy::ConvertYMDToDate(TimerGameEconomy::Year{1960}, 1, 1));
	CHECK(GetSettlementDate(TimerGameEconomy::ConvertYMDToDate(TimerGameEconomy::Year{1960}, 0, 20), CourtCalcMonthStart) == TimerGameEconomy::ConvertYMDToDate(TimerGameEconomy::Year{1960}, 2, 1));
	for (int day = 0; day < 400; day++) {
		const TimerGameEconomy::Date today = TimerGameEconomy::ConvertYMDToDate(TimerGameEconomy::Year{1961}, 0, 1) + day;
		CHECK((GetSettlementDate(today, CourtCalcMonthStart) - today).base() >= static_cast<int32_t>(INSOLVENCY_COURT_MIN_DAYS));
	}

	/* The probation's ceiling rises with every clean year. */
	CHECK(GetProbationCeiling(0) == CreditGrade::CCC);
	CHECK(GetProbationCeiling(11) == CreditGrade::CCC);
	CHECK(GetProbationCeiling(12) == CreditGrade::B);
	CHECK(GetProbationCeiling(24) == CreditGrade::BB);
	CHECK(GetProbationCeiling(200) == CreditGrade::BB);

	/* The claw-back: recent dividends, up to the shortfall and the fortune; nothing from a solvent company. */
	CHECK(GetDividendClawback(1'000'000, 200'000, 500'000) == 0);
	CHECK(GetDividendClawback(1'000'000, 200'000, -50'000) == 50'000);
	CHECK(GetDividendClawback(1'000'000, 200'000, -500'000) == 200'000);
	CHECK(GetDividendClawback(30'000, 200'000, -500'000) == 30'000);

	/* The Crown's working line on probation: three months of costs, in loan steps. */
	CHECK(GetProbationCrownLine(95'000) == 100'000);
	CHECK(GetProbationCrownLine(3'000) == 10'000);
	CHECK(GetProbationCrownLine(0) == 0);
	CHECK(GetProbationCrownLine(-5) == 0);

	/* A sale's price is the business's value less a forced sale's discount, at least a pound. */
	CHECK(GetGoingConcernPrice(1'000'000) == GetAuctionReserve(1'000'000));
	CHECK(GetGoingConcernPrice(0) == 1);
}

TEST_CASE("Insolvency - a restructured loan's schedule clears it with its last installment", "[corporate]")
{
	const TimerGameEconomy::Date first = TimerGameEconomy::ConvertYMDToDate(TimerGameEconomy::Year{1961}, 4, 1);
	const TimerGameEconomy::Date last = CourtCalcMonthStart(first, 47);
	CHECK(GetRestructuredPaymentsLeft(first, last) == 48);
	CHECK(GetRestructuredPaymentsLeft(last, last) == 1);
	CHECK(GetRestructuredPaymentsLeft(CourtCalcMonthStart(last, 3), last) == 1);
	Money principal = 1'000'003;
	for (TimerGameEconomy::Date day = first; principal > 0; day = CourtCalcMonthStart(day, 1)) {
		principal -= GetRestructuredInstallment(principal, GetRestructuredPaymentsLeft(day, last));
		CHECK(principal >= 0);
		if (day == last) CHECK(principal == 0);
	}
}

TEST_CASE("Insolvency - the maturity ladder spreads a restructured loan over the years of its installments", "[corporate]")
{
	/* 48 installments from May 1961: 8 in 1961, 12 in each of 1962 to 1964, 4 in 1965; equal but for the rounding. */
	const Money principal = 1'000'003;
	const std::vector<RestructuredYearDue> years = GetRestructuredPrincipalByYear(principal, TimerGameEconomy::Year{1961}, 4, 48);
	REQUIRE(years.size() == 5);
	Money total = 0;
	for (size_t i = 0; i < years.size(); i++) {
		CHECK(years[i].year == TimerGameEconomy::Year{1961 + static_cast<int32_t>(i)});
		CHECK(years[i].principal > 0);
		total += years[i].principal;
	}
	CHECK(total == principal);
	CHECK(years[1].principal >= years[2].principal);

	/* The same schedule as the installments the debt market charges month by month. */
	const TimerGameEconomy::Date first = TimerGameEconomy::ConvertYMDToDate(TimerGameEconomy::Year{1961}, 4, 1);
	const TimerGameEconomy::Date last = CourtCalcMonthStart(first, 47);
	Money left = principal;
	Money in_1961 = 0;
	for (TimerGameEconomy::Date day = first; TimerGameEconomy::ConvertDateToYMD(day).year == TimerGameEconomy::Year{1961}; day = CourtCalcMonthStart(day, 1)) {
		const Money installment = GetRestructuredInstallment(left, GetRestructuredPaymentsLeft(day, last));
		left -= installment;
		in_1961 += installment;
	}
	CHECK(years[0].principal == in_1961);

	/* Boundaries: one installment takes everything; nothing owed, nothing due; a December start spills into the next year at once. */
	const std::vector<RestructuredYearDue> one = GetRestructuredPrincipalByYear(500, TimerGameEconomy::Year{1970}, 11, 1);
	REQUIRE(one.size() == 1);
	CHECK(one[0].principal == 500);
	CHECK(GetRestructuredPrincipalByYear(0, TimerGameEconomy::Year{1970}, 0, 24).empty());
	const std::vector<RestructuredYearDue> december = GetRestructuredPrincipalByYear(1'200, TimerGameEconomy::Year{1970}, 11, 12);
	REQUIRE(december.size() == 2);
	CHECK(december[0].year == TimerGameEconomy::Year{1970});
	CHECK(december[0].principal == 100);
	CHECK(december[1].principal == 1'100);
}

TEST_CASE("Insolvency - the probation's ceiling rises with every clean year, and says when", "[corporate]")
{
	/* The clean record is the shorter of the time since the settlement and since the last arrears. */
	CHECK(GetProbationCleanMonths(20, UINT8_MAX) == 20);
	CHECK(GetProbationCleanMonths(20, 5) == 5);
	CHECK(GetProbationCleanMonths(0, 0) == 0);

	CHECK(GetProbationCeilingMonthsToRise(0) == std::optional<uint>{INSOLVENCY_PROBATION_CEILING_STEP_MONTHS});
	CHECK(GetProbationCeilingMonthsToRise(5) == std::optional<uint>{INSOLVENCY_PROBATION_CEILING_STEP_MONTHS - 5});
	CHECK(GetProbationCeilingMonthsToRise(INSOLVENCY_PROBATION_CEILING_STEP_MONTHS) == std::optional<uint>{INSOLVENCY_PROBATION_CEILING_STEP_MONTHS});
	/* The best ceiling of a probation is final. */
	CHECK_FALSE(GetProbationCeilingMonthsToRise(INSOLVENCY_PROBATION_CEILING_STEP_MONTHS * 2).has_value());
	CHECK_FALSE(GetProbationCeilingMonthsToRise(200).has_value());
	/* Every rise lands on a better ceiling, and the ceiling never falls while the record stays clean. */
	for (uint clean = 0; clean < INSOLVENCY_PROBATION_MONTHS; clean++) {
		CHECK(IsCreditGradeAtLeast(GetProbationCeiling(clean + 1), GetProbationCeiling(clean)));
		const std::optional<uint> rise = GetProbationCeilingMonthsToRise(clean);
		if (!rise.has_value()) continue;
		CHECK(*rise >= 1);
		CHECK(GetProbationCeiling(clean + *rise) != GetProbationCeiling(clean));
		CHECK(GetProbationCeiling(clean + *rise - 1) == GetProbationCeiling(clean));
	}
}

TEST_CASE("Insolvency - a director files only when the default is a month away and the cash cannot pay", "[corporate]")
{
	DirectorInsolvencyView view;
	CHECK(DecideDirectorCourtAction(view) == DirectorCourtDecision::CarryOn);
	view.rung = InsolvencyRung::Restructuring;
	CHECK(DecideDirectorCourtAction(view) == DirectorCourtDecision::StandAside);
	view.rung = InsolvencyRung::Liquidation;
	CHECK(DecideDirectorCourtAction(view) == DirectorCourtDecision::StandAside);

	view.rung = InsolvencyRung::Arrears;
	view.may_file = true;
	view.arrears = 100'000;
	view.cash = -50'000;
	view.months_to_deadline = 2;
	CHECK(DecideDirectorCourtAction(view) == DirectorCourtDecision::CarryOn); // not yet: it may still pay
	view.months_to_deadline = 1;
	CHECK(DecideDirectorCourtAction(view) == DirectorCourtDecision::File);
	view.sellable = 100'000;
	CHECK(DecideDirectorCourtAction(view) == DirectorCourtDecision::CarryOn); // it sells its shareholdings instead
	view.sellable = 0;
	view.may_file = false;
	CHECK(DecideDirectorCourtAction(view) == DirectorCourtDecision::CarryOn); // a company that may not restructure cannot file
	view.may_file = true;
	view.rung = InsolvencyRung::Probation;
	CHECK(DecideDirectorCourtAction(view) == DirectorCourtDecision::CarryOn);
}
