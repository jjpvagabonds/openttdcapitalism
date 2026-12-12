/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file credit_balance.h Tunables of the credit rating (GAME_PLAN.md §5.3 and §11).
 *
 * The score has five components (plan: leverage 35 %, interest cover 25 %, profit trend 15 %,
 * liquidity 10 %, track record 15 %). Each earns its weight in points in proportion to where its
 * measure lies between a "worst" value (no points) and a "best" value (all points), so the score is
 * 0 to 1000 and the components add up to it exactly. The grade follows the score through fixed
 * thresholds, with a band of hysteresis so that noise does not flip it.
 */

#ifndef CREDIT_BALANCE_H
#define CREDIT_BALANCE_H

#include "credit_type.h"

/** Highest credit score. */
static constexpr int CREDIT_SCORE_MAX = 1'000;

/** How one component scores: its weight and the scale of its measure. */
struct CreditComponentRules {
	CreditComponent component; ///< The component; must equal the row's position in #_credit_component_rules.
	int max_points; ///< Its weight: points it earns at its best.
	int64_t worst; ///< Measure at which it earns no points (basis points of its unit).
	int64_t best; ///< Measure at which it earns all its points; for leverage below #worst, otherwise above it.
	BasisPoints newcomer; ///< Fraction a company without enough accounts to measure it earns; blended out over #CREDIT_SEASONED_QUARTERS.
};

/**
 * The components, in #CreditComponent order.
 * - Leverage: net debt (debt less cash) / asset value; full at 5 % or less, none from 60 %.
 * - Interest cover: earnings before interest / interest per year; none at 1x or less, full from 8x.
 * - Profit trend: growth of the earnings before interest year on year; none at -30 %, full from +20 %.
 * - Liquidity: months of running costs that cash and the banks' remaining lending cover; full from 6.
 * - Track record: quarters of accounts; full after five years. Arrears reset it, see #CREDIT_TRACK_RECORD_RECOVERY_MONTHS.
 */
inline constexpr std::array<CreditComponentRules, CREDIT_COMPONENT_COUNT> _credit_component_rules{{
	/* component                        points   worst      best      newcomer */
	{CreditComponent::Leverage,         350,     6'000,     500,      BasisPoints{6'000}},
	{CreditComponent::InterestCover,    250,     10'000,    80'000,   BasisPoints{6'000}},
	{CreditComponent::ProfitTrend,      150,     -3'000,    2'000,    BasisPoints{5'000}},
	{CreditComponent::Liquidity,        100,     0,         60'000,   BasisPoints{5'000}},
	{CreditComponent::TrackRecord,      150,     0,         200'000,  BasisPoints{0}},
}};

/**
 * Complete quarters of accounts after which the measures are trusted fully. Before, the fractions of
 * every component but the track record are blended with the newcomer's assumption in proportion to
 * the quarters known (whatever the measure says, even "no debt"), so a newly founded company starts
 * at BB (485 points) and moves smoothly towards its real grade over two years.
 */
static constexpr uint8_t CREDIT_SEASONED_QUARTERS = 8;

/** Years of earnings before interest the asset value counts on top of the vehicles and shareholdings: a lender's conservative value of the business. */
static constexpr int64_t CREDIT_ASSET_VALUE_EARNINGS_YEARS = 4;

/** Complete quarters the running costs of a balance sheet are averaged over (the liquidity's month of costs). */
static constexpr size_t CREDIT_COST_AVERAGE_QUARTERS = 4;

/** Months after arrears in which the track record recovers from nothing to its full value. */
static constexpr uint8_t CREDIT_TRACK_RECORD_RECOVERY_MONTHS = 36;

/** Leverage counted for debt without any asset value behind it (1000 %): no points. */
static constexpr int64_t CREDIT_LEVERAGE_UNBACKED = 100'000;

/** Lowest score of each grade, in #CreditGrade order; C takes every lower score, D is given only for a default. */
inline constexpr std::array<int, CREDIT_GRADE_COUNT> CREDIT_GRADE_THRESHOLDS{850, 750, 650, 550, 450, 350, 250, 150, 0, 0};

/**
 * Hysteresis of a review (points): an upgrade needs this much above the better grade's threshold, a
 * downgrade this much below the grade's own. Noise smaller than this never moves the grade.
 */
static constexpr int CREDIT_GRADE_HYSTERESIS = 20;

/** The best grade a company in arrears can have. */
static constexpr CreditGrade CREDIT_ARREARS_GRADE = CreditGrade::C;

/** Months in arrears after which a company is in default (grade D): the grace period of the insolvency ladder. */
static constexpr uint8_t CREDIT_DEFAULT_GRACE_MONTHS = 3;

/**
 * Overdue amounts at or below which arrears are trivial (M2-C1): money, before the share of the costs
 * below. A default must be material and genuine (a company was liquidated over 174 pounds while it held
 * 259,000 pounds of shares): in the month the grace period would end, trivial arrears to banks,
 * bondholders and companies are collected even into an overdraft (the Crown Savings Bank advances them),
 * and arrears that are still trivial never turn into a default.
 */
static constexpr int64_t CREDIT_MATERIAL_ARREARS_FLOOR = 1'000;
/** Share of a quarter's recurring costs that is still a trivial overdue amount, if more than #CREDIT_MATERIAL_ARREARS_FLOOR (1 %, about a day of costs). */
static constexpr BasisPoints CREDIT_MATERIAL_ARREARS_COSTS{100};

/** Interest the lenders that price by rating add for each grade (plan: AAA +0 % ... CCC +8 %), per year. */
inline constexpr std::array<BasisPoints, CREDIT_GRADE_COUNT> CREDIT_SPREADS{
	BasisPoints{0}, BasisPoints{25}, BasisPoints{50}, BasisPoints{100}, BasisPoints{200},
	BasisPoints{400}, BasisPoints{800}, BasisPoints{1'000}, BasisPoints{1'200}, BasisPoints{1'500},
};

/**
 * Adjustment of a company's earnings multiple on the stock exchange for its grade
 * (ValuationInputs::credit_adjustment): a weak rating depresses the multiple, a strong one lifts it a little.
 */
inline constexpr std::array<BasisPoints, CREDIT_GRADE_COUNT> CREDIT_VALUATION_ADJUSTMENTS{
	BasisPoints{500}, BasisPoints{300}, BasisPoints{100}, BasisPoints{0}, BasisPoints{-300},
	BasisPoints{-700}, BasisPoints{-1'200}, BasisPoints{-1'800}, BasisPoints{-2'500}, BasisPoints{-3'500},
};

/**
 * Check the consistency of the rating tables, at compile time.
 * @return True when the components are in order, their weights add up to the maximum score, the
 * thresholds fall with the grade, and spreads and adjustments grow worse with it.
 */
constexpr bool IsCreditBalanceValid()
{
	int total = 0;
	for (size_t i = 0; i < _credit_component_rules.size(); i++) {
		const CreditComponentRules &rules = _credit_component_rules[i];
		if (to_underlying(rules.component) != i || rules.max_points <= 0 || rules.worst == rules.best) return false;
		if (rules.newcomer < BASIS_POINTS_NONE || rules.newcomer > BASIS_POINTS_FULL) return false;
		total += rules.max_points;
	}
	if (total != CREDIT_SCORE_MAX) return false;
	for (size_t i = 1; i < CREDIT_GRADE_COUNT; i++) {
		if (CREDIT_GRADE_THRESHOLDS[i] > CREDIT_GRADE_THRESHOLDS[i - 1]) return false;
		if (CREDIT_SPREADS[i] < CREDIT_SPREADS[i - 1]) return false;
		if (CREDIT_VALUATION_ADJUSTMENTS[i] > CREDIT_VALUATION_ADJUSTMENTS[i - 1]) return false;
	}
	if (CREDIT_MATERIAL_ARREARS_FLOOR <= 0 || CREDIT_MATERIAL_ARREARS_COSTS < BASIS_POINTS_NONE || CREDIT_MATERIAL_ARREARS_COSTS > BASIS_POINTS_FULL) return false;
	return CREDIT_GRADE_THRESHOLDS[to_underlying(CreditGrade::C)] == 0 && CREDIT_GRADE_HYSTERESIS > 0 && CREDIT_SEASONED_QUARTERS > 0 && CREDIT_TRACK_RECORD_RECOVERY_MONTHS > 0;
}
static_assert(IsCreditBalanceValid(), "inconsistent credit rating balance");

#endif /* CREDIT_BALANCE_H */
