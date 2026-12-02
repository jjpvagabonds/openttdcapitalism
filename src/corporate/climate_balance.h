/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file climate_balance.h Tunables of the economic climate (GAME_PLAN.md §5.1 and §11).
 *
 * Each phase has a length range and a target for every index. Every month each index moves a
 * bounded step towards the target of the current phase, so the indices never jump at a phase
 * boundary. The base rate moves slowly (one #CLIMATE_BASE_RATE_STEP at a time), which makes it lag
 * the cycle: it is highest late in a boom and is cut through recession and depression.
 * The other indices close a share of the distance to their target each month, plus noise.
 */

#ifndef CLIMATE_BALANCE_H
#define CLIMATE_BALANCE_H

#include "climate_type.h"

/** Balance of one phase of the business cycle. */
struct ClimatePhaseBalance {
	ClimatePhase phase; ///< The phase described; must equal the row's position in #_climate_phase_balance.
	uint16_t min_months; ///< Shortest length of the phase in months; at least 1.
	uint16_t max_months; ///< Longest length of the phase in months; at least #min_months.
	BasisPoints base_rate; ///< Base interest rate the central bank steers towards during the phase, per year.
	BasisPoints price_earnings; ///< Price/earnings multiple the market sentiment drifts towards during the phase.
	BasisPoints demand; ///< Demand factor drifts towards during the phase.
	BasisPoints credit_appetite; ///< Credit appetite drifts towards during the phase.
};

/**
 * Balance of every phase, in #ClimatePhase order. A whole cycle lasts 6 to 14 years, about 10 on
 * average; boom and depression are the short phases. Banks lend freely in a recovery and an
 * expansion; in a boom their appetite turns down, so it is lowest late in the boom and grudging
 * through recession and depression (the index lags its target, see #CLIMATE_CREDIT_APPETITE_RULES).
 */
inline constexpr std::array<ClimatePhaseBalance, CLIMATE_PHASE_COUNT> _climate_phase_balance{{
	/* phase                    months  base rate          P/E (6x .. 16x)        demand              credit appetite */
	{ClimatePhase::Recovery,   12, 36, BasisPoints{300}, BasisPoints{110'000}, BasisPoints{9'750},  BasisPoints{11'500}},
	{ClimatePhase::Expansion,  24, 60, BasisPoints{550}, BasisPoints{130'000}, BasisPoints{10'250}, BasisPoints{11'000}},
	{ClimatePhase::Boom,       12, 24, BasisPoints{900}, BasisPoints{160'000}, BasisPoints{11'000}, BasisPoints{8'500}},
	{ClimatePhase::Recession,  12, 30, BasisPoints{500}, BasisPoints{80'000},  BasisPoints{9'500},  BasisPoints{7'500}},
	{ClimatePhase::Depression, 12, 18, BasisPoints{250}, BasisPoints{60'000},  BasisPoints{8'750},  BasisPoints{7'000}},
}};

/** Lowest base interest rate, per year (2 %). */
static constexpr BasisPoints CLIMATE_BASE_RATE_MIN{200};
/** Highest base interest rate, per year (10 %). */
static constexpr BasisPoints CLIMATE_BASE_RATE_MAX{1'000};
/** The central bank moves the base rate by exactly this much per month, or not at all (0.25 %). */
static constexpr BasisPoints CLIMATE_BASE_RATE_STEP{25};
/** Chance that the central bank holds the base rate in a month although it is away from its target (25 %). */
static constexpr BasisPoints CLIMATE_BASE_RATE_HOLD_CHANCE{2'500};

/** How an index other than the base rate moves towards the target of the current phase. */
struct ClimateIndexRules {
	BasisPoints min; ///< Lowest value of the index.
	BasisPoints max; ///< Highest value of the index.
	BasisPoints pull; ///< Share of the distance to the target the index covers in one month.
	BasisPoints max_pull; ///< Largest move towards the target in one month, before noise.
	BasisPoints noise; ///< Largest random move in one month, in either direction.
};

/** Market sentiment: between 5x and 18x earnings; closes a quarter of the gap per month, at most 1x, with up to 0.2x noise. */
inline constexpr ClimateIndexRules CLIMATE_PRICE_EARNINGS_RULES{BasisPoints{50'000}, BasisPoints{180'000}, BasisPoints{2'500}, BasisPoints{10'000}, BasisPoints{2'000}};
/** Demand factor: between 80 % and 120 %; closes a fifth of the gap per month, at most 2.5 %, with up to 0.5 % noise. */
inline constexpr ClimateIndexRules CLIMATE_DEMAND_RULES{BasisPoints{8'000}, BasisPoints{12'000}, BasisPoints{2'000}, BasisPoints{250}, BasisPoints{50}};
/**
 * Credit appetite: between 50 % and 125 %; closes a sixth of the gap per month, at most 5 %, with up
 * to 0.5 % noise. Slow on purpose: banks turn over months, so the appetite is still falling late in a
 * boom and still low early in a recovery. Averages per phase over long runs: recovery 105 %,
 * expansion 110 %, boom 92 %, recession 78 %, depression 72 %. A crisis (M4) may later override the target.
 */
inline constexpr ClimateIndexRules CLIMATE_CREDIT_APPETITE_RULES{BasisPoints{5'000}, BasisPoints{12'500}, BasisPoints{1'667}, BasisPoints{500}, BasisPoints{50}};

/** Every new game starts at the beginning of this phase, with the indices at its targets: money is cheap for new companies. */
static constexpr ClimatePhase CLIMATE_NEW_GAME_PHASE = ClimatePhase::Recovery;

/**
 * The phase of normal times. The neutral climate is in it, and a savegame without climate data
 * that is not in an upstream recession continues in it.
 */
static constexpr ClimatePhase CLIMATE_CALM_PHASE = ClimatePhase::Expansion;

/**
 * The only phase in which upstream's recession is active (all town, industry and headquarters
 * production halved, no new industries), provided the player has enabled upstream's "Recessions"
 * setting. Recession does not count: halving production through both phases would slump it for
 * three years of every ten-year cycle on average (up to four), whereas stock OpenTTD has one
 * recession of about a year every 26 to 47 years. A depression slumps it for 12 to 18 months of
 * the cycle, and the Recession before it, with demand and share prices falling, is the warning.
 */
static constexpr ClimatePhase CLIMATE_SLUMP_PHASE = ClimatePhase::Depression;

/**
 * The climate while the business cycle is not simulated: constant normal-times indices.
 * The demand factor is exactly 100 %, so systems that scale by it behave as in stock OpenTTD.
 */
inline constexpr ClimateState CLIMATE_NEUTRAL_STATE{
	CLIMATE_CALM_PHASE,
	0,
	_climate_phase_balance[to_underlying(CLIMATE_CALM_PHASE)].min_months,
	BasisPoints{500}, // 5 % per year
	BasisPoints{120'000}, // 12x earnings
	BASIS_POINTS_FULL, // 100 % demand
	BASIS_POINTS_FULL, // 100 % credit appetite
};

/**
 * Check that a value lies within the bounds of an index.
 * @param value The value.
 * @param rules The rules of the index.
 * @return True when \a value is within [min, max].
 */
constexpr bool IsWithinClimateIndexBounds(BasisPoints value, const ClimateIndexRules &rules)
{
	return rules.min <= value && value <= rules.max;
}

/**
 * Check that a base rate is valid: within its bounds and on the step grid.
 * @param rate The base rate.
 * @return True when \a rate is a valid base rate.
 */
constexpr bool IsValidClimateBaseRate(BasisPoints rate)
{
	return CLIMATE_BASE_RATE_MIN <= rate && rate <= CLIMATE_BASE_RATE_MAX && rate.base() % CLIMATE_BASE_RATE_STEP.base() == 0;
}

/**
 * Check the consistency of the balance tables, at compile time.
 * @return True when every phase row is in order, has a valid length range and targets within the bounds of each index.
 */
constexpr bool IsClimateBalanceValid()
{
	for (size_t i = 0; i < _climate_phase_balance.size(); i++) {
		const ClimatePhaseBalance &balance = _climate_phase_balance[i];
		if (to_underlying(balance.phase) != i) return false;
		if (balance.min_months < 1 || balance.min_months > balance.max_months) return false;
		if (!IsValidClimateBaseRate(balance.base_rate)) return false;
		if (!IsWithinClimateIndexBounds(balance.price_earnings, CLIMATE_PRICE_EARNINGS_RULES)) return false;
		if (!IsWithinClimateIndexBounds(balance.demand, CLIMATE_DEMAND_RULES)) return false;
		if (!IsWithinClimateIndexBounds(balance.credit_appetite, CLIMATE_CREDIT_APPETITE_RULES)) return false;
	}
	for (const ClimateIndexRules &rules : {CLIMATE_PRICE_EARNINGS_RULES, CLIMATE_DEMAND_RULES, CLIMATE_CREDIT_APPETITE_RULES}) {
		if (rules.min > rules.max || rules.pull < 0 || rules.pull > BASIS_POINTS_FULL || rules.max_pull < 0 || rules.noise < 0) return false;
	}
	if (CLIMATE_BASE_RATE_STEP <= 0 || !IsValidClimateBaseRate(CLIMATE_BASE_RATE_MIN) || !IsValidClimateBaseRate(CLIMATE_BASE_RATE_MAX)) return false;
	if (CLIMATE_BASE_RATE_HOLD_CHANCE < 0 || CLIMATE_BASE_RATE_HOLD_CHANCE > BASIS_POINTS_FULL) return false;
	return IsValidClimateBaseRate(CLIMATE_NEUTRAL_STATE.base_rate) &&
			IsWithinClimateIndexBounds(CLIMATE_NEUTRAL_STATE.price_earnings, CLIMATE_PRICE_EARNINGS_RULES) &&
			IsWithinClimateIndexBounds(CLIMATE_NEUTRAL_STATE.demand, CLIMATE_DEMAND_RULES) &&
			IsWithinClimateIndexBounds(CLIMATE_NEUTRAL_STATE.credit_appetite, CLIMATE_CREDIT_APPETITE_RULES);
}
static_assert(IsClimateBalanceValid(), "inconsistent climate balance");

#endif /* CLIMATE_BALANCE_H */
