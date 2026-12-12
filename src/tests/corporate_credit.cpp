/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_credit.cpp Tests of the credit rating's pure formulas: the balance sheet's
 * totals, the components and their boundaries, monotonicity, explainability, stability, young
 * companies, the arrears rule, the levers and the rating's effect on the share valuation.
 */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../corporate/credit_calc.h"
#include "../corporate/stock_calc.h"

#include "../safeguards.h"

/** A small deterministic random generator for the property tests (Knuth's MMIX LCG). */
class CreditTestRandom {
public:
	/**
	 * Create a generator.
	 * @param seed The seed.
	 */
	explicit CreditTestRandom(uint64_t seed) : state(seed) {}

	/**
	 * Draw a number in a range.
	 * @param lo The smallest number.
	 * @param hi The largest number.
	 * @return A number in [lo, hi].
	 */
	int64_t Range(int64_t lo, int64_t hi)
	{
		this->state = this->state * 6364136223846793005ULL + 1442695040888963407ULL;
		return lo + static_cast<int64_t>((this->state >> 16) % static_cast<uint64_t>(hi - lo + 1));
	}

private:
	uint64_t state; ///< State of the generator.
};

/**
 * Make a balance sheet with one bank debt.
 * @param cash Cash.
 * @param vehicles Vehicles at sale value.
 * @param debt The debt.
 * @param rate Its rate per year.
 * @param quarterly_profit Profit after interest of every complete quarter.
 * @param quarters Complete quarters of accounts.
 * @param quarterly_costs Running costs per quarter.
 * @return The balance sheet.
 */
static CompanyBalanceSheet MakeSheet(Money cash, Money vehicles, Money debt, BasisPoints rate, Money quarterly_profit, uint8_t quarters, Money quarterly_costs)
{
	CompanyBalanceSheet sheet;
	sheet.cash = cash;
	sheet.vehicles = vehicles;
	sheet.debts.push_back({DebtKind::BankLoan, Lender::UnionCommercial, debt, 0, rate});
	sheet.overdraft_rate = rate;
	sheet.quarters = quarters;
	sheet.quarterly_costs = quarterly_costs;
	for (size_t quarter = 0; quarter < std::min<size_t>(quarters, CREDIT_PROFIT_QUARTERS); quarter++) {
		sheet.quarterly_interest[quarter] = ApplyBasisPoints(debt, rate, Rounding::Up) / 4;
		sheet.quarterly_profit[quarter] = quarterly_profit;
	}
	return sheet;
}

/**
 * Make rating inputs from a balance sheet.
 * @param sheet The balance sheet.
 * @param capacity What the banks would still lend.
 * @return The inputs, without arrears.
 */
static CreditAssessmentInputs MakeInputs(const CompanyBalanceSheet &sheet, Money capacity)
{
	CreditAssessmentInputs inputs;
	inputs.sheet = sheet;
	inputs.borrowing_capacity = capacity;
	return inputs;
}

/**
 * Draw random rating inputs, from healthy to hopeless.
 * @param random The generator.
 * @return The inputs.
 */
static CreditAssessmentInputs DrawInputs(CreditTestRandom &random)
{
	const Money cash = random.Range(-500'000, 5'000'000);
	const Money vehicles = random.Range(0, 10'000'000);
	const Money debt = random.Range(0, 15'000'000);
	const BasisPoints rate{static_cast<int32_t>(random.Range(0, 2'500))};
	const Money profit = random.Range(-500'000, 2'000'000);
	const uint8_t quarters = static_cast<uint8_t>(random.Range(0, 24));
	CompanyBalanceSheet sheet = MakeSheet(cash, vehicles, debt, rate, profit, quarters, random.Range(0, 1'000'000));
	/* Some history with a different previous year, for the trend. */
	for (size_t quarter = CREDIT_PROFIT_QUARTERS / 2; quarter < CREDIT_PROFIT_QUARTERS; quarter++) sheet.quarterly_profit[quarter] = random.Range(-500'000, 2'000'000);
	CreditAssessmentInputs inputs = MakeInputs(sheet, random.Range(0, 3'000'000));
	inputs.months_since_arrears = static_cast<uint8_t>(random.Range(0, 2) == 0 ? random.Range(0, 60) : UINT8_MAX);
	return inputs;
}

TEST_CASE("Credit - balance sheet totals", "[corporate]")
{
	CompanyBalanceSheet sheet = MakeSheet(300'000, 1'000'000, 800'000, BasisPoints{1'000}, 50'000, 12, 120'000);
	sheet.shareholdings = 200'000;
	sheet.debts.push_back({DebtKind::BankLoan, Lender::CrownSavings, 200'000, 0, BasisPoints{200}});

	CHECK(GetTotalDebt(sheet) == 1'000'000);
	CHECK(GetNetDebt(sheet) == 700'000);
	/* Net assets are the stock exchange's book value: vehicles + cash + shareholdings - debt. */
	CHECK(GetNetAssets(sheet) == 1'000'000 + 300'000 + 200'000 - 1'000'000);
	CHECK(GetTotalAssets(sheet) == 1'500'000);

	/* Earnings before interest: the profit plus the interest paid, per year. */
	const CreditEarnings earnings = GetCreditEarnings(sheet);
	CHECK(earnings.profit == 200'000);
	CHECK(earnings.interest_paid == 80'000);
	CHECK(earnings.ebit == 280'000);
	REQUIRE(earnings.previous_ebit.has_value());
	CHECK(*earnings.previous_ebit == 280'000);

	/* Asset value: vehicles, shareholdings and four years of earnings before interest; cash is not in it. */
	CHECK(GetAssetValue(sheet) == 1'000'000 + 200'000 + 4 * 280'000);
	CHECK(GetLeverage(sheet) == (int64_t{700'000} * 10'000 + 2'320'000 - 1) / 2'320'000);

	/* Interest a year at this month's rates: 10 % of 800k, 2 % of 200k; an overdraft at the overdraft rate. */
	CHECK(GetAnnualInterestCost(sheet) == 84'000);
	sheet.cash = -100'000;
	CHECK(GetAnnualInterestCost(sheet) == 84'000 + 10'000);
	CHECK(GetMonthlyCosts(sheet) == 40'000);

	/* Fewer than four quarters are annualised; without two years there is no previous year. */
	sheet.quarters = 2;
	CHECK(GetCreditEarnings(sheet).profit == 200'000);
	CHECK_FALSE(GetCreditEarnings(sheet).previous_ebit.has_value());
	sheet.quarters = 0;
	CHECK(GetCreditEarnings(sheet).ebit == 0);
	CHECK(GetAssetValue(sheet) == 1'200'000);
}

TEST_CASE("Credit - grades follow the score", "[corporate]")
{
	CHECK(GetCreditGradeForScore(CREDIT_SCORE_MAX) == CreditGrade::AAA);
	for (size_t i = 0; i < to_underlying(CreditGrade::C); i++) {
		const CreditGrade grade = static_cast<CreditGrade>(i);
		INFO("grade " << GetCreditGradeName(grade));
		CHECK(GetCreditGradeForScore(CREDIT_GRADE_THRESHOLDS[i]) == grade);
		if (i + 1 < to_underlying(CreditGrade::C)) CHECK(GetCreditGradeForScore(CREDIT_GRADE_THRESHOLDS[i] - 1) == static_cast<CreditGrade>(i + 1));
	}
	CHECK(GetCreditGradeForScore(0) == CreditGrade::C);
	CHECK(GetCreditGradeForScore(-50) == CreditGrade::C);

	std::set<std::string_view> names;
	for (size_t i = 0; i < CREDIT_GRADE_COUNT; i++) CHECK(names.insert(GetCreditGradeName(static_cast<CreditGrade>(i))).second);
	CHECK(GetCreditGradeName(CreditGrade::End) == "-");

	/* Spreads and valuation adjustments: BBB is neutral for the shares; a worse grade never costs less. */
	CHECK(GetCreditSpread(CreditGrade::AAA) == BASIS_POINTS_NONE);
	CHECK(GetCreditSpread(CreditGrade::CCC) == BasisPoints{800});
	CHECK(GetCreditValuationAdjustment(CreditGrade::BBB) == BASIS_POINTS_NONE);
	CHECK(GetCreditValuationAdjustment(CreditGrade::AAA) > BASIS_POINTS_NONE);
	CHECK(GetCreditValuationAdjustment(CreditGrade::B) < BASIS_POINTS_NONE);
}

TEST_CASE("Credit - every component's scale and boundaries", "[corporate]")
{
	for (const CreditComponentRules &rules : _credit_component_rules) {
		INFO("component " << GetCreditComponentName(rules.component));
		CHECK(GetCreditComponentFraction(rules.worst, rules) == BASIS_POINTS_NONE);
		CHECK(GetCreditComponentFraction(rules.best, rules) == BASIS_POINTS_FULL);
		const int64_t beyond_worst = rules.worst + (rules.worst - rules.best);
		const int64_t beyond_best = rules.best + (rules.best - rules.worst);
		CHECK(GetCreditComponentFraction(beyond_worst, rules) == BASIS_POINTS_NONE);
		CHECK(GetCreditComponentFraction(beyond_best, rules) == BASIS_POINTS_FULL);
		const int64_t middle = (rules.worst + rules.best) / 2;
		CHECK(GetCreditComponentFraction(middle, rules) == BasisPoints{5'000});
	}

	/* Each component of a seasoned company, at its boundaries. */
	auto points = [](const CreditAssessmentInputs &inputs, CreditComponent component) {
		return AssessCredit(inputs).components[to_underlying(component)].points;
	};
	const Money costs = 300'000; // 100k a month
	CompanyBalanceSheet sheet = MakeSheet(0, 1'000'000, 0, BasisPoints{1'000}, 0, 24, costs);
	/* No debt: leverage and cover have nothing to measure and score in full. */
	CHECK(points(MakeInputs(sheet, 0), CreditComponent::Leverage) == 350);
	CHECK(points(MakeInputs(sheet, 0), CreditComponent::InterestCover) == 250);
	/* Leverage 5 % of the asset value: full; 60 %: none. */
	sheet.debts[0].principal = 50'000;
	CHECK(points(MakeInputs(sheet, 0), CreditComponent::Leverage) == 350);
	sheet.debts[0].principal = 600'000;
	CHECK(points(MakeInputs(sheet, 0), CreditComponent::Leverage) == 0);
	/* Liquidity: six months of running costs from cash and lending capacity together. */
	CHECK(points(MakeInputs(sheet, 600'000), CreditComponent::Liquidity) == 100);
	CHECK(points(MakeInputs(sheet, 300'000), CreditComponent::Liquidity) == 50);
	CHECK(points(MakeInputs(sheet, 0), CreditComponent::Liquidity) == 0);
	/* Track record: full after five years; arrears wipe it out, and it recovers over three years. */
	CreditAssessmentInputs inputs = MakeInputs(sheet, 0);
	CHECK(points(inputs, CreditComponent::TrackRecord) == 150);
	inputs.months_since_arrears = 18;
	CHECK(points(inputs, CreditComponent::TrackRecord) == 75);
	inputs.in_arrears = true;
	CHECK(points(inputs, CreditComponent::TrackRecord) == 0);
	/* Interest cover: 1x scores nothing, 8x everything. */
	sheet = MakeSheet(0, 10'000'000, 1'000'000, BasisPoints{1'000}, 0, 24, costs);
	for (Money &profit : sheet.quarterly_profit) profit = 0; // earnings before interest = the interest: 1x
	CHECK(points(MakeInputs(sheet, 0), CreditComponent::InterestCover) == 0);
	for (Money &profit : sheet.quarterly_profit) profit = 7 * 25'000; // 8x
	CHECK(points(MakeInputs(sheet, 0), CreditComponent::InterestCover) == 250);
}

TEST_CASE("Credit - the components add up to the score", "[corporate]")
{
	CreditTestRandom random(11);
	for (int i = 0; i < 5'000; i++) {
		const CreditAssessment assessment = AssessCredit(DrawInputs(random));
		int sum = 0;
		for (const CreditComponentScore &component : assessment.components) {
			REQUIRE(component.points >= 0);
			REQUIRE(component.points <= component.max_points);
			REQUIRE(component.points == component.max_points * component.fraction.base() / BASIS_POINTS_PER_UNIT);
			sum += component.points;
		}
		REQUIRE(sum == assessment.score);
		REQUIRE(assessment.score >= 0);
		REQUIRE(assessment.score <= CREDIT_SCORE_MAX);
		REQUIRE(assessment.grade == GetCreditGradeForScore(assessment.score));
	}
}

TEST_CASE("Credit - monotone in the obvious directions", "[corporate]")
{
	CreditTestRandom random(29);
	for (int i = 0; i < 3'000; i++) {
		const CreditAssessmentInputs base = DrawInputs(random);
		const int score = AssessCredit(base).score;
		const Money step = random.Range(1, 3'000'000);

		/* More debt never helps: spent, ... */
		CreditAssessmentInputs more_debt = base;
		more_debt.sheet.debts[0].principal += step;
		REQUIRE(AssessCredit(more_debt).score <= score);
		/* ... or drawn and held as cash, which the banks would have lent anyway (the credit market keeps
		 * the capacity consistent with its limits; corporate_bank_market.cpp checks a draw end to end). */
		const Money drawn = std::min(step, base.borrowing_capacity);
		more_debt = base;
		more_debt.sheet.debts[0].principal += drawn;
		more_debt.sheet.cash += drawn;
		more_debt.borrowing_capacity -= drawn;
		REQUIRE(AssessCredit(more_debt).score <= score);

		/* Dearer debt never helps. */
		CreditAssessmentInputs dearer = base;
		dearer.sheet.debts[0].rate += BasisPoints{static_cast<int32_t>(random.Range(1, 1'000))};
		dearer.sheet.overdraft_rate = dearer.sheet.debts[0].rate;
		REQUIRE(AssessCredit(dearer).score <= score);

		/* More earnings (and so more cover) never hurt. */
		CreditAssessmentInputs earning = base;
		for (size_t quarter = 0; quarter < CREDIT_PROFIT_QUARTERS / 2; quarter++) earning.sheet.quarterly_profit[quarter] += step;
		REQUIRE(AssessCredit(earning).score >= score);

		/* More cash, more assets, more lending capacity never hurt. */
		CreditAssessmentInputs richer = base;
		richer.sheet.cash += step;
		REQUIRE(AssessCredit(richer).score >= score);
		richer = base;
		richer.sheet.vehicles += step;
		REQUIRE(AssessCredit(richer).score >= score);
		richer = base;
		richer.borrowing_capacity += step;
		REQUIRE(AssessCredit(richer).score >= score);

		/* Arrears never help. */
		CreditAssessmentInputs arrears = base;
		arrears.in_arrears = true;
		REQUIRE(AssessCredit(arrears).score <= score);
	}
}

TEST_CASE("Credit - young companies start speculative and grow into their measure", "[corporate]")
{
	/* Founded with the initial loan in cash, nothing spent yet, the Crown headroom left. */
	const CompanyBalanceSheet founded = MakeSheet(100'000, 0, 100'000, BasisPoints{200}, 0, 0, 0);
	const CreditAssessment start = AssessCredit(MakeInputs(founded, 200'000));
	CHECK(start.grade == CreditGrade::BB);
	CHECK(start.components[to_underlying(CreditComponent::InterestCover)].measure == CreditMeasure::Unknown);

	/* The cash spent on track: no vehicles yet, but still speculative rather than junk. */
	CompanyBalanceSheet building = MakeSheet(10'000, 30'000, 100'000, BasisPoints{200}, 0, 0, 15'000);
	CHECK(IsCreditGradeAtLeast(AssessCredit(MakeInputs(building, 200'000)).grade, CreditGrade::B));

	/* A profitable company earns its grade as its accounts season. */
	int previous = -1;
	for (uint8_t quarters = 0; quarters <= CREDIT_SEASONED_QUARTERS; quarters++) {
		const CompanyBalanceSheet sheet = MakeSheet(500'000, 2'000'000, 300'000, BasisPoints{300}, 150'000, quarters, 100'000);
		const CreditAssessment assessment = AssessCredit(MakeInputs(sheet, 0));
		INFO("quarters " << int{quarters} << ": score " << assessment.score);
		CHECK(assessment.score >= previous);
		previous = assessment.score;
	}
	CHECK(IsCreditGradeAtLeast(GetCreditGradeForScore(previous), CreditGrade::A));
}

TEST_CASE("Credit - reviews: hysteresis, borrowing, arrears", "[corporate]")
{
	/* Noise smaller than the hysteresis never moves the grade. */
	CreditTestRandom random(5);
	for (size_t g = 1; g < to_underlying(CreditGrade::C); g++) {
		const CreditGrade grade = static_cast<CreditGrade>(g);
		const int threshold = CREDIT_GRADE_THRESHOLDS[g];
		CreditGrade current = grade;
		for (int i = 0; i < 1'000; i++) {
			current = ReviewCreditGrade(current, threshold + static_cast<int>(random.Range(-CREDIT_GRADE_HYSTERESIS, CREDIT_GRADE_HYSTERESIS - 1)), CreditReviewKind::Quarterly);
			REQUIRE(current == grade);
		}
		/* A clear move does. */
		CHECK(ReviewCreditGrade(grade, threshold - CREDIT_GRADE_HYSTERESIS - 1, CreditReviewKind::Quarterly) == GetCreditGradeForScore(threshold - CREDIT_GRADE_HYSTERESIS - 1));
		CHECK(ReviewCreditGrade(grade, GetCreditUpgradeScore(grade), CreditReviewKind::Quarterly) == static_cast<CreditGrade>(g - 1));
		CHECK(ReviewCreditGrade(grade, GetCreditUpgradeScore(grade) - 1, CreditReviewKind::Quarterly) == grade);
	}
	CHECK(ReviewCreditGrade(CreditGrade::C, CREDIT_SCORE_MAX, CreditReviewKind::Quarterly) == CreditGrade::AAA);
	CHECK(ReviewCreditGrade(CreditGrade::End, 500, CreditReviewKind::Quarterly) == CreditGrade::BB);
	CHECK(ReviewCreditGrade(CreditGrade::AAA, 0, CreditReviewKind::Initial) == CreditGrade::C);

	/* Borrowing never upgrades, and no hysteresis spares a company that borrowed itself below its band. */
	CHECK(ReviewCreditGrade(CreditGrade::A, CREDIT_SCORE_MAX, CreditReviewKind::Borrowing) == CreditGrade::A);
	CHECK(ReviewCreditGrade(CreditGrade::A, CREDIT_GRADE_THRESHOLDS[to_underlying(CreditGrade::A)] - 1, CreditReviewKind::Borrowing) == CreditGrade::BBB);

	/* Arrears: C at best, D once they outlast the grace period. */
	CHECK(CapCreditGradeForArrears(CreditGrade::AAA, false, 0) == CreditGrade::AAA);
	CHECK(CapCreditGradeForArrears(CreditGrade::AAA, true, 0) == CreditGrade::C);
	CHECK(CapCreditGradeForArrears(CreditGrade::C, true, CREDIT_DEFAULT_GRACE_MONTHS - 1) == CreditGrade::C);
	CHECK(CapCreditGradeForArrears(CreditGrade::AA, true, CREDIT_DEFAULT_GRACE_MONTHS) == CreditGrade::D);
}

TEST_CASE("Credit - what would move the rating", "[corporate]")
{
	CreditTestRandom random(77);
	int found_cash = 0;
	int found_repayment = 0;
	for (int i = 0; i < 400; i++) {
		CreditAssessmentInputs inputs = DrawInputs(random);
		inputs.months_since_arrears = UINT8_MAX;
		const CreditAssessment assessment = AssessCredit(inputs);
		const CreditGrade grade = assessment.grade;
		const int target = GetCreditUpgradeScore(grade);

		const std::optional<Money> cash = GetCashForCreditUpgrade(inputs, grade);
		if (cash.has_value() && *cash > 0) {
			found_cash++;
			CreditAssessmentInputs after = inputs;
			after.sheet.cash += *cash;
			REQUIRE(AssessCredit(after).score >= target);
			after.sheet.cash -= 1;
			REQUIRE(AssessCredit(after).score < target);
		}
		const std::optional<Money> repayment = GetRepaymentForCreditUpgrade(inputs, grade);
		if (repayment.has_value() && *repayment > 0) {
			found_repayment++;
			CreditAssessmentInputs after = inputs;
			after.sheet.cash -= *repayment;
			after.sheet.debts[0].principal -= *repayment;
			after.borrowing_capacity += *repayment;
			REQUIRE(AssessCredit(after).score >= target);
		}
	}
	CHECK(found_cash > 20);
	CHECK(found_repayment > 5);

	/* Nothing moves a company in arrears but paying, and AAA has nowhere to go. */
	CreditAssessmentInputs arrears = MakeInputs(MakeSheet(0, 1'000'000, 500'000, BasisPoints{900}, 10'000, 12, 50'000), 0);
	arrears.in_arrears = true;
	CHECK_FALSE(GetCashForCreditUpgrade(arrears, CreditGrade::C).has_value());
	CHECK_FALSE(GetCashForCreditUpgrade(MakeInputs(MakeSheet(1'000'000, 0, 0, BASIS_POINTS_NONE, 100'000, 24, 0), 0), CreditGrade::AAA).has_value());
}

TEST_CASE("Credit - a weak rating depresses the share valuation", "[corporate]")
{
	ValuationInputs inputs;
	inputs.book_value = 1'000'000;
	inputs.earnings.annual = 400'000;
	inputs.market_multiple = BasisPoints{120'000};
	inputs.shares = ShareCount{10'000};

	SharePrice previous = STOCK_MAX_PRICE;
	for (size_t i = 0; i < CREDIT_GRADE_COUNT; i++) {
		const CreditGrade grade = static_cast<CreditGrade>(i);
		inputs.credit_adjustment = GetCreditValuationAdjustment(grade);
		const Valuation valuation = ValueCompany(inputs);
		INFO("grade " << GetCreditGradeName(grade) << ": fair value " << valuation.fair_value.base());
		CHECK(valuation.fair_value <= previous);
		previous = valuation.fair_value;
		if (grade == CreditGrade::BBB) {
			inputs.credit_adjustment = BASIS_POINTS_NONE;
			CHECK(ValueCompany(inputs) == valuation);
		}
	}
	/* A company in default is worth markedly less than an AAA one with the same accounts. */
	inputs.credit_adjustment = GetCreditValuationAdjustment(CreditGrade::AAA);
	const SharePrice best = ValueCompany(inputs).fair_value;
	inputs.credit_adjustment = GetCreditValuationAdjustment(CreditGrade::D);
	CHECK(ValueCompany(inputs).fair_value.base() * 10 < best.base() * 9);
}
