/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file credit_calc.cpp Pure formulas of credit: balance sheet totals, the credit score, the grade and its levers. */

#include "../stdafx.h"
#include "credit_calc.h"

#include "../safeguards.h"

/** Quarters in the trailing year. */
static constexpr size_t TRAILING_QUARTERS = CREDIT_PROFIT_QUARTERS / 2;
/** Quarters in a year, for annualising. */
static constexpr int64_t QUARTERS_PER_YEAR = 4;
/** Months in a quarter. */
static constexpr int64_t MONTHS_PER_QUARTER = 3;
/** Largest measure a component reports (basis points), so that ratios of tiny denominators stay readable. */
static constexpr int64_t CREDIT_MEASURE_CAP = 100'000'000;

/* The balance sheet. */

/**
 * Get a company's total debt: every debt it owes, whatever the kind and the lender.
 * @param sheet The balance sheet.
 * @return The sum of the principals; an overdraft is negative cash, not debt.
 */
Money GetTotalDebt(const CompanyBalanceSheet &sheet)
{
	Money total = 0;
	for (const DebtPosition &debt : sheet.debts) total += debt.principal;
	return total;
}

/**
 * Get the part of a company's debt that is overdue.
 * @param sheet The balance sheet.
 * @return The sum of the arrears.
 */
Money GetTotalArrears(const CompanyBalanceSheet &sheet)
{
	Money total = 0;
	for (const DebtPosition &debt : sheet.debts) total += debt.arrears;
	return total;
}

/**
 * Get a company's net debt: total debt less cash (an overdraft adds to it).
 * @param sheet The balance sheet.
 * @return The net debt; zero when the cash covers every debt.
 */
Money GetNetDebt(const CompanyBalanceSheet &sheet)
{
	return std::max<Money>(GetTotalDebt(sheet) - sheet.cash, 0);
}

/**
 * Get a company's net assets: vehicles, cash, shareholdings and loans to other companies (at what
 * they are worth) less every debt. This is the stock exchange's book value (StockMarket::Value()
 * counts exactly these items).
 * @param sheet The balance sheet.
 * @return The net assets; negative when the company owes more than it owns.
 */
Money GetNetAssets(const CompanyBalanceSheet &sheet)
{
	return sheet.vehicles + sheet.cash + sheet.shareholdings + sheet.receivables - GetTotalDebt(sheet);
}

/**
 * Get a company's total assets: vehicles, shareholdings, loans to other companies and positive cash.
 * @param sheet The balance sheet.
 * @return The assets.
 */
Money GetTotalAssets(const CompanyBalanceSheet &sheet)
{
	return sheet.vehicles + sheet.shareholdings + sheet.receivables + std::max<Money>(sheet.cash, 0);
}

/**
 * Get the earnings the rating works with: the trailing year's profit, with the interest of the
 * same quarters added back for the earnings before interest, and the year before for the trend.
 * Fewer than four complete quarters are annualised, as the stock exchange annualises its earnings.
 * @param sheet The balance sheet.
 * @return The earnings.
 */
CreditEarnings GetCreditEarnings(const CompanyBalanceSheet &sheet)
{
	const size_t known = std::min<size_t>(sheet.quarters, CREDIT_PROFIT_QUARTERS);
	const size_t recent = std::min(known, TRAILING_QUARTERS);

	CreditEarnings earnings;
	if (recent > 0) {
		Money profit = 0;
		Money interest = 0;
		for (size_t quarter = 0; quarter < recent; quarter++) {
			profit += sheet.quarterly_profit[quarter];
			interest += sheet.quarterly_interest[quarter];
		}
		earnings.profit = MulDivSaturating(static_cast<int64_t>(profit), QUARTERS_PER_YEAR, static_cast<int64_t>(recent), Rounding::TowardZero);
		earnings.interest_paid = MulDivSaturating(static_cast<int64_t>(interest), QUARTERS_PER_YEAR, static_cast<int64_t>(recent), Rounding::TowardZero);
		earnings.ebit = earnings.profit + earnings.interest_paid;
	}
	if (known == CREDIT_PROFIT_QUARTERS) {
		Money previous = 0;
		for (size_t quarter = TRAILING_QUARTERS; quarter < CREDIT_PROFIT_QUARTERS; quarter++) previous += sheet.quarterly_profit[quarter] + sheet.quarterly_interest[quarter];
		earnings.previous_ebit = previous;
	}
	return earnings;
}

/**
 * Get the asset value lenders see: vehicles, shareholdings and loans to other companies (at what
 * they are worth, never more than their face value), plus #CREDIT_ASSET_VALUE_EARNINGS_YEARS years
 * of positive earnings before interest for the business they belong to. Cash is left out: it is set
 * against the debt instead (net debt), and borrowed cash must not raise what can be borrowed. A loan
 * to another company adds at most what left the cash, so lending in a circle raises the debt by more
 * than the asset value.
 * @param sheet The balance sheet.
 * @return The asset value; zero or more.
 */
Money GetAssetValue(const CompanyBalanceSheet &sheet)
{
	const CreditEarnings earnings = GetCreditEarnings(sheet);
	const Money business = MulDivSaturating(static_cast<int64_t>(std::max<Money>(earnings.ebit, 0)), CREDIT_ASSET_VALUE_EARNINGS_YEARS, 1, Rounding::Down);
	return std::max<Money>(sheet.vehicles + sheet.shareholdings + sheet.receivables + business, 0);
}

/**
 * Get what the company's debt costs a year at this month's rates: every debt's principal times its
 * rate, and an overdraft at the overdraft rate. Rounded up, against the borrower.
 * @param sheet The balance sheet.
 * @return The interest per year.
 */
Money GetAnnualInterestCost(const CompanyBalanceSheet &sheet)
{
	Money interest = ApplyBasisPoints(std::max<Money>(-sheet.cash, 0), sheet.overdraft_rate, Rounding::Up);
	for (const DebtPosition &debt : sheet.debts) interest += ApplyBasisPoints(debt.principal, debt.rate, Rounding::Up);
	return interest;
}

/**
 * Get the recurring costs of a month.
 * @param sheet The balance sheet.
 * @return A third of the quarterly costs, rounded up.
 */
Money GetMonthlyCosts(const CompanyBalanceSheet &sheet)
{
	return MulDivSaturating(static_cast<int64_t>(std::max<Money>(sheet.quarterly_costs, 0)), 1, MONTHS_PER_QUARTER, Rounding::Up);
}

/**
 * Get a company's leverage: its net debt against its asset value.
 * @param sheet The balance sheet.
 * @return Basis points (10'000 = net debt as large as the asset value), rounded up; #CREDIT_LEVERAGE_UNBACKED for debt without asset value, 0 without net debt.
 */
int64_t GetLeverage(const CompanyBalanceSheet &sheet)
{
	return GetLeverageOf(GetNetDebt(sheet), GetAssetValue(sheet));
}

/**
 * Get a leverage from its parts.
 * @param net_debt The net debt.
 * @param asset_value The asset value.
 * @return Basis points, rounded up; #CREDIT_LEVERAGE_UNBACKED for debt without asset value, 0 without net debt.
 */
int64_t GetLeverageOf(Money net_debt, Money asset_value)
{
	if (net_debt <= 0) return 0;
	if (asset_value <= 0) return CREDIT_LEVERAGE_UNBACKED;
	return std::min<int64_t>(MulDivSaturating(static_cast<int64_t>(net_debt), BASIS_POINTS_PER_UNIT, static_cast<int64_t>(asset_value), Rounding::Up), CREDIT_LEVERAGE_UNBACKED);
}

/* The rating. */

/**
 * Get the name of a grade.
 * @param grade The grade.
 * @return "AAA" to "D"; the same in every language.
 */
std::string_view GetCreditGradeName(CreditGrade grade)
{
	static constexpr std::array<std::string_view, CREDIT_GRADE_COUNT> NAMES{"AAA", "AA", "A", "BBB", "BB", "B", "CCC", "CC", "C", "D"};
	return IsValidCreditGrade(grade) ? NAMES[to_underlying(grade)] : "-";
}

/**
 * Get the name of a component, for the log and the console.
 * @param component The component.
 * @return Its name.
 */
std::string_view GetCreditComponentName(CreditComponent component)
{
	static constexpr std::array<std::string_view, CREDIT_COMPONENT_COUNT> NAMES{"leverage", "interest cover", "profit trend", "liquidity", "track record"};
	return to_underlying(component) < CREDIT_COMPONENT_COUNT ? NAMES[to_underlying(component)] : "invalid";
}

/**
 * Get where a measure lies on a component's scale.
 * @param value The measure.
 * @param rules The component's rules.
 * @return The fraction of its points the measure earns: none at or beyond "worst", all at or beyond "best", linear between (rounded down).
 */
BasisPoints GetCreditComponentFraction(int64_t value, const CreditComponentRules &rules)
{
	const bool higher_is_better = rules.best > rules.worst;
	const int64_t distance = higher_is_better ? value - rules.worst : rules.worst - value;
	const int64_t range = higher_is_better ? rules.best - rules.worst : rules.worst - rules.best;
	if (distance <= 0) return BASIS_POINTS_NONE;
	if (distance >= range) return BASIS_POINTS_FULL;
	return BasisPoints{static_cast<int32_t>(MulDivSaturating(distance, BASIS_POINTS_PER_UNIT, range, Rounding::Down))};
}

/**
 * Blend a measured fraction with the newcomer's assumption, by how seasoned the accounts are.
 * @param measured The fraction the measure earns.
 * @param newcomer The fraction a company without accounts earns.
 * @param seasoning Weight of the measure.
 * @return The blended fraction, rounded down.
 */
static BasisPoints BlendFraction(BasisPoints measured, BasisPoints newcomer, BasisPoints seasoning)
{
	const int64_t blended = static_cast<int64_t>(measured.base()) * seasoning.base() + static_cast<int64_t>(newcomer.base()) * (BASIS_POINTS_PER_UNIT - seasoning.base());
	return BasisPoints{static_cast<int32_t>(blended / BASIS_POINTS_PER_UNIT)};
}

/**
 * Score one component: the fraction its measure earns (all of it when there is nothing to measure,
 * the newcomer's when it cannot be measured yet), blended with the newcomer's assumption by how
 * seasoned the accounts are, and its points. The blend is monotone in the measured fraction, so it
 * keeps every monotonicity of the measure.
 * @param component The component.
 * @param measure Whether it was measured.
 * @param value The measure.
 * @param seasoning Weight of the measure: the share of #CREDIT_SEASONED_QUARTERS the accounts cover; #BASIS_POINTS_FULL for the track record, which is the age itself.
 * @return The score of the component.
 */
static CreditComponentScore ScoreComponent(CreditComponent component, CreditMeasure measure, int64_t value, BasisPoints seasoning)
{
	const CreditComponentRules &rules = GetCreditComponentRules(component);
	CreditComponentScore score;
	score.component = component;
	score.measure = measure;
	score.value = std::clamp<int64_t>(value, -CREDIT_MEASURE_CAP, CREDIT_MEASURE_CAP);
	score.max_points = rules.max_points;
	BasisPoints measured = rules.newcomer;
	switch (measure) {
		case CreditMeasure::NotNeeded: measured = BASIS_POINTS_FULL; break;
		case CreditMeasure::Unknown: measured = rules.newcomer; break;
		case CreditMeasure::Measured: measured = GetCreditComponentFraction(score.value, rules); break;
		default: NOT_REACHED();
	}
	score.seasoning = measure == CreditMeasure::Unknown ? BASIS_POINTS_NONE : seasoning;
	score.fraction = BlendFraction(measured, rules.newcomer, seasoning);
	score.points = static_cast<int>(MulDivSaturating(rules.max_points, score.fraction.base(), BASIS_POINTS_PER_UNIT, Rounding::Down));
	return score;
}

/**
 * Get the ratio of two amounts in basis points, capped for display.
 * @param part The numerator; may be negative.
 * @param whole The denominator; positive.
 * @param rounding How to round.
 * @return part / whole in basis points.
 */
static int64_t GetRatio(Money part, Money whole, Rounding rounding)
{
	return std::clamp<int64_t>(MulDivSaturating(static_cast<int64_t>(part), BASIS_POINTS_PER_UNIT, static_cast<int64_t>(whole), rounding), -CREDIT_MEASURE_CAP, CREDIT_MEASURE_CAP);
}

/**
 * Assess a company's credit: the five components and the score they add up to.
 *
 * Borrowing never raises the score: leverage counts net debt (borrowed cash offsets the debt it came
 * with), liquidity counts cash together with what the banks would still lend (a draw moves money from
 * one to the other), and the interest cover can only fall. Repaying from cash leaves leverage and
 * liquidity alike and improves the cover.
 * @param inputs The balance sheet, the borrowing capacity and the arrears record.
 * @return The assessment.
 */
CreditAssessment AssessCredit(const CreditAssessmentInputs &inputs)
{
	const CompanyBalanceSheet &sheet = inputs.sheet;
	const CreditEarnings earnings = GetCreditEarnings(sheet);
	const BasisPoints seasoning = ToBasisPoints(std::min<int64_t>(sheet.quarters, CREDIT_SEASONED_QUARTERS), CREDIT_SEASONED_QUARTERS, Rounding::Down);
	CreditAssessment assessment;

	/* Leverage: nothing to measure without net debt. */
	const Money net_debt = GetNetDebt(sheet);
	assessment.components[to_underlying(CreditComponent::Leverage)] = net_debt <= 0 ?
			ScoreComponent(CreditComponent::Leverage, CreditMeasure::NotNeeded, 0, seasoning) :
			ScoreComponent(CreditComponent::Leverage, CreditMeasure::Measured, GetLeverage(sheet), seasoning);

	/* Interest cover: nothing to cover without interest; unknown without a quarter of accounts. */
	const Money interest = GetAnnualInterestCost(sheet);
	if (interest <= 0) {
		assessment.components[to_underlying(CreditComponent::InterestCover)] = ScoreComponent(CreditComponent::InterestCover, CreditMeasure::NotNeeded, 0, seasoning);
	} else if (sheet.quarters == 0) {
		assessment.components[to_underlying(CreditComponent::InterestCover)] = ScoreComponent(CreditComponent::InterestCover, CreditMeasure::Unknown, 0, seasoning);
	} else {
		assessment.components[to_underlying(CreditComponent::InterestCover)] = ScoreComponent(CreditComponent::InterestCover, CreditMeasure::Measured, GetRatio(earnings.ebit, interest, Rounding::Down), seasoning);
	}

	/* Profit trend: growth relative to the size of the previous year's result, whatever its sign; losses earn nothing. */
	if (!earnings.previous_ebit.has_value()) {
		assessment.components[to_underlying(CreditComponent::ProfitTrend)] = ScoreComponent(CreditComponent::ProfitTrend, CreditMeasure::Unknown, 0, seasoning);
	} else {
		const Money previous = *earnings.previous_ebit;
		const Money base = std::max<Money>(previous < 0 ? -previous : previous, 1);
		const int64_t growth = earnings.ebit <= 0 ? GetCreditComponentRules(CreditComponent::ProfitTrend).worst : GetRatio(earnings.ebit - previous, base, Rounding::Down);
		assessment.components[to_underlying(CreditComponent::ProfitTrend)] = ScoreComponent(CreditComponent::ProfitTrend, CreditMeasure::Measured, growth, seasoning);
	}

	/* Liquidity: months of running costs that cash and the remaining lending cover. */
	const Money monthly_costs = GetMonthlyCosts(sheet);
	if (monthly_costs <= 0) {
		assessment.components[to_underlying(CreditComponent::Liquidity)] = ScoreComponent(CreditComponent::Liquidity, CreditMeasure::NotNeeded, 0, seasoning);
	} else {
		const Money resources = sheet.cash + std::max<Money>(inputs.borrowing_capacity, 0);
		assessment.components[to_underlying(CreditComponent::Liquidity)] = ScoreComponent(CreditComponent::Liquidity, CreditMeasure::Measured, GetRatio(resources, monthly_costs, Rounding::Down), seasoning);
	}

	/* Track record: years of accounts, scaled down after arrears until the record has recovered. */
	CreditComponentScore track = ScoreComponent(CreditComponent::TrackRecord, CreditMeasure::Measured, static_cast<int64_t>(sheet.quarters) * BASIS_POINTS_PER_UNIT, BASIS_POINTS_FULL);
	const int64_t recovered = inputs.in_arrears ? 0 : std::min<int64_t>(inputs.months_since_arrears, CREDIT_TRACK_RECORD_RECOVERY_MONTHS);
	track.fraction = BasisPoints{static_cast<int32_t>(MulDivSaturating(track.fraction.base(), recovered, CREDIT_TRACK_RECORD_RECOVERY_MONTHS, Rounding::Down))};
	track.points = static_cast<int>(MulDivSaturating(track.max_points, track.fraction.base(), BASIS_POINTS_PER_UNIT, Rounding::Down));
	assessment.components[to_underlying(CreditComponent::TrackRecord)] = track;

	for (const CreditComponentScore &component : assessment.components) assessment.score += component.points;
	assessment.grade = GetCreditGradeForScore(assessment.score);
	return assessment;
}

/**
 * Get the grade a score gives, without hysteresis.
 * @param score The score.
 * @return The best grade whose threshold the score reaches; C at worst. D is never given for a score.
 */
CreditGrade GetCreditGradeForScore(int score)
{
	for (size_t i = 0; i < to_underlying(CreditGrade::C); i++) {
		if (score >= CREDIT_GRADE_THRESHOLDS[i]) return static_cast<CreditGrade>(i);
	}
	return CreditGrade::C;
}

/**
 * Get the score at which a grade is upgraded at a review: the next better grade's threshold plus the hysteresis.
 * @param grade The grade.
 * @return The score; above #CREDIT_SCORE_MAX for AAA, which cannot be upgraded.
 */
int GetCreditUpgradeScore(CreditGrade grade)
{
	if (!IsValidCreditGrade(grade) || grade == CreditGrade::AAA) return CREDIT_SCORE_MAX + 1;
	const CreditGrade better = static_cast<CreditGrade>(to_underlying(grade) - 1);
	return CREDIT_GRADE_THRESHOLDS[to_underlying(better)] + CREDIT_GRADE_HYSTERESIS;
}

/**
 * Get the score below which a grade is downgraded at a review: its own threshold less the hysteresis.
 * @param grade The grade.
 * @return The score; below zero for C and D, which no score lowers further.
 */
int GetCreditDowngradeScore(CreditGrade grade)
{
	if (!IsValidCreditGrade(grade)) return 0;
	return CREDIT_GRADE_THRESHOLDS[to_underlying(grade)] - CREDIT_GRADE_HYSTERESIS;
}

/**
 * Review a grade against a new score.
 * - Initial: the grade the score gives.
 * - Borrowing: the worse of the current grade and the score's: borrowing never upgrades, and no
 *   hysteresis spares a company that borrowed itself below its band (so repaying just before a
 *   review and borrowing again just after it gains nothing).
 * - Quarterly and other events: the grade moves only when the score leaves the band of the grade by
 *   more than #CREDIT_GRADE_HYSTERESIS: up to the best grade it clears with that margin, down to the
 *   grade of the score.
 * @param current The current grade; an invalid grade is treated as an initial rating.
 * @param score The new score.
 * @param kind Why the company is reviewed.
 * @return The new grade, before any arrears cap (CapCreditGradeForArrears()).
 */
CreditGrade ReviewCreditGrade(CreditGrade current, int score, CreditReviewKind kind)
{
	const CreditGrade measured = GetCreditGradeForScore(score);
	if (kind == CreditReviewKind::Initial || !IsValidCreditGrade(current)) return measured;
	if (kind == CreditReviewKind::Borrowing) return GetWorseCreditGrade(current, measured);

	if (score < GetCreditDowngradeScore(current)) return measured;
	CreditGrade grade = current;
	while (grade != CreditGrade::AAA && score >= GetCreditUpgradeScore(grade)) grade = static_cast<CreditGrade>(to_underlying(grade) - 1);
	return grade;
}

/**
 * Apply the arrears rule to a grade: a company in arrears is rated #CREDIT_ARREARS_GRADE at best, and
 * D (in default) once the arrears have lasted #CREDIT_DEFAULT_GRACE_MONTHS.
 * @param grade The grade from the score.
 * @param in_arrears Whether the company is in arrears.
 * @param arrears_months Whole months the arrears have lasted.
 * @return The grade.
 */
CreditGrade CapCreditGradeForArrears(CreditGrade grade, bool in_arrears, uint8_t arrears_months)
{
	if (!in_arrears) return grade;
	if (arrears_months >= CREDIT_DEFAULT_GRACE_MONTHS) return CreditGrade::D;
	return GetWorseCreditGrade(grade, CREDIT_ARREARS_GRADE);
}

/**
 * Apply a court order's ceiling to a grade: a company on probation after a restructuring is rated
 * no better than the ceiling, which rises with its clean record (insolvency_calc.h).
 * @param grade The grade.
 * @param ceiling The best grade allowed; CreditGrade::End for no ceiling.
 * @return The grade.
 */
CreditGrade CapCreditGradeForCourt(CreditGrade grade, CreditGrade ceiling)
{
	if (!IsValidCreditGrade(ceiling)) return grade;
	return GetWorseCreditGrade(grade, ceiling);
}

/**
 * Get the part of a company's overdraft that the Crown Savings Bank does not cover: the negative cash
 * beyond what upstream's loan could still draw. It is overdue to the Crown, so a company whose cash
 * stays below what it could borrow is in arrears like one that misses a payment. This is exactly what
 * upstream's bankruptcy countdown counted (money - loan < -maximum loan).
 * @param accounts The company's figures (available cash, the Crown loan and its maximum).
 * @return The overdraft in arrears; zero while the cash, or the Crown's headroom, covers it.
 */
Money GetCrownOverdraftArrears(const CompanyAccounts &accounts)
{
	if (accounts.available_cash >= 0) return 0;
	const Money headroom = std::max<Money>(accounts.crown_limit - accounts.crown_loan, 0);
	return std::max<Money>(-accounts.available_cash - headroom, 0);
}

/**
 * Get the overdue amount at or below which a company's arrears are trivial: the floor, or a share of a
 * quarter's recurring costs if more. Trivial arrears are collected even into an overdraft and never run
 * the grace period towards a default (CREDIT_MATERIAL_ARREARS_FLOOR).
 * @param accounts The company's figures (its recurring costs).
 * @return The threshold; positive.
 */
Money GetMaterialArrearsThreshold(const CompanyAccounts &accounts)
{
	return std::max<Money>(CREDIT_MATERIAL_ARREARS_FLOOR, ApplyBasisPoints(std::max<Money>(accounts.quarterly_costs, 0), CREDIT_MATERIAL_ARREARS_COSTS, Rounding::Down));
}

/**
 * Combine an acquirer's and its target's figures as the merged company's will be after a merger: the
 * vehicles, the shareholdings (less those the merger cancels: each company's shares held by the other),
 * the profits and costs of both, the target's cash and Crown loan; the payout leaves the acquirer's cash.
 * The target's retained earnings do not pass (the acquirer bought them). The debt market's part (other
 * debts, receivables, collateral) is the debt market's to fill in for the merged company.
 * @param acquirer The acquirer's figures.
 * @param target The target's figures.
 * @param payout What the merger pays out to the target's other shareholders.
 * @param cancelled_holdings The fair value of the holdings the merger cancels.
 * @return The merged figures.
 */
CompanyAccounts CombineMergerAccounts(const CompanyAccounts &acquirer, const CompanyAccounts &target, Money payout, Money cancelled_holdings)
{
	CompanyAccounts merged = acquirer;
	merged.cash = acquirer.cash + target.cash - payout;
	merged.available_cash = acquirer.available_cash + target.cash - payout;
	merged.vehicles = acquirer.vehicles + target.vehicles;
	merged.shareholdings = std::max<Money>(acquirer.shareholdings + target.shareholdings - cancelled_holdings, 0);
	for (size_t quarter = 0; quarter < merged.quarterly_profit.size(); quarter++) merged.quarterly_profit[quarter] = acquirer.quarterly_profit[quarter] + target.quarterly_profit[quarter];
	merged.quarterly_costs = acquirer.quarterly_costs + target.quarterly_costs;
	merged.crown_loan = acquirer.crown_loan + target.crown_loan;
	merged.other_debts.clear();
	merged.receivables = 0;
	merged.collateral = {};
	return merged;
}

/**
 * Get the rating spread of a grade: what the lenders that price by rating add to their rate.
 * @param grade The grade.
 * @return The spread per year; the D spread for an invalid grade.
 */
BasisPoints GetCreditSpread(CreditGrade grade)
{
	return CREDIT_SPREADS[IsValidCreditGrade(grade) ? to_underlying(grade) : to_underlying(CreditGrade::D)];
}

/**
 * Get the adjustment of the stock exchange's earnings multiple for a grade.
 * @param grade The grade.
 * @return The adjustment (ValuationInputs::credit_adjustment); the D adjustment for an invalid grade.
 */
BasisPoints GetCreditValuationAdjustment(CreditGrade grade)
{
	return CREDIT_VALUATION_ADJUSTMENTS[IsValidCreditGrade(grade) ? to_underlying(grade) : to_underlying(CreditGrade::D)];
}

/**
 * Find the smallest amount for which a non-decreasing score reaches a target.
 * @param hi The largest amount to try; positive.
 * @param target The score to reach.
 * @param score_of The score for an amount.
 * @return The amount, or std::nullopt when even \a hi does not reach the target.
 */
template <typename TScoreOf>
static std::optional<Money> FindSmallestAmount(int64_t hi, int target, TScoreOf &&score_of)
{
	if (hi <= 0 || score_of(hi) < target) return std::nullopt;
	int64_t lo = 0; // Invariant: lo does not reach the target (checked by the caller), hi does.
	while (hi - lo > 1) {
		const int64_t mid = lo + (hi - lo) / 2;
		if (score_of(mid) >= target) {
			hi = mid;
		} else {
			lo = mid;
		}
	}
	return Money{hi};
}

/**
 * Get how much new cash (retained profit, a share issue, a founder's injection: anything that is not
 * borrowed) would earn the next better grade at a review. It lowers the net debt and adds to the
 * liquidity; the debt stays.
 * @param inputs The current inputs of the rating.
 * @param grade The current grade.
 * @return The amount; std::nullopt when the company is in arrears, is AAA already, or no amount of cash alone reaches the next grade.
 */
std::optional<Money> GetCashForCreditUpgrade(const CreditAssessmentInputs &inputs, CreditGrade grade)
{
	if (inputs.in_arrears || grade == CreditGrade::AAA) return std::nullopt;
	const int target = GetCreditUpgradeScore(grade);
	if (AssessCredit(inputs).score >= target) return Money{0};
	/* Beyond this much cash both leverage and liquidity earn all their points. */
	const Money full_liquidity = MulDivSaturating(static_cast<int64_t>(GetMonthlyCosts(inputs.sheet)), GetCreditComponentRules(CreditComponent::Liquidity).best, BASIS_POINTS_PER_UNIT, Rounding::Up);
	const Money ceiling = GetTotalDebt(inputs.sheet) + std::max<Money>(-inputs.sheet.cash, 0) + full_liquidity + Money{1};
	CreditAssessmentInputs probe = inputs;
	return FindSmallestAmount(static_cast<int64_t>(ceiling), target, [&](int64_t amount) {
		probe.sheet.cash = inputs.sheet.cash + Money{amount};
		return AssessCredit(probe).score;
	});
}

/**
 * Get how much debt the company would have to repay from its cash to earn the next better grade at a
 * review. The dearest debt is repaid first; repaid revolving credit can be drawn again, so the
 * repayment moves only the interest cover (net debt and liquidity stay).
 * @param inputs The current inputs of the rating.
 * @param grade The current grade.
 * @return The amount; std::nullopt when the company is in arrears, is AAA already, or repaying all it can does not reach the next grade.
 */
std::optional<Money> GetRepaymentForCreditUpgrade(const CreditAssessmentInputs &inputs, CreditGrade grade)
{
	if (inputs.in_arrears || grade == CreditGrade::AAA) return std::nullopt;
	const int target = GetCreditUpgradeScore(grade);
	if (AssessCredit(inputs).score >= target) return Money{0};

	std::vector<size_t> order(inputs.sheet.debts.size());
	for (size_t i = 0; i < order.size(); i++) order[i] = i;
	std::ranges::stable_sort(order, [&](size_t a, size_t b) { return inputs.sheet.debts[a].rate > inputs.sheet.debts[b].rate; });

	const Money most = std::min(std::max<Money>(inputs.sheet.cash, 0), GetTotalDebt(inputs.sheet));
	CreditAssessmentInputs probe = inputs;
	return FindSmallestAmount(static_cast<int64_t>(most), target, [&](int64_t amount) {
		probe.sheet = inputs.sheet;
		probe.sheet.cash -= amount;
		probe.borrowing_capacity = inputs.borrowing_capacity + Money{amount};
		Money left{amount};
		for (size_t index : order) {
			const Money repaid = std::min(left, probe.sheet.debts[index].principal);
			probe.sheet.debts[index].principal -= repaid;
			left -= repaid;
		}
		return AssessCredit(probe).score;
	});
}
