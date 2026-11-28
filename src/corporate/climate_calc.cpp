/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file climate_calc.cpp Pure functions of the economic climate: phase transitions and index movement. */

#include "../stdafx.h"
#include "climate_calc.h"

#include "../safeguards.h"

/** Names of the phases for debug output, in #ClimatePhase order. */
static constexpr std::array<std::string_view, CLIMATE_PHASE_COUNT> CLIMATE_PHASE_NAMES{"Recovery", "Expansion", "Boom", "Recession", "Depression"};

/**
 * Get the name of a phase, for debug output.
 * @param phase The phase.
 * @return The English name of \a phase, or "invalid".
 */
std::string_view GetClimatePhaseName(ClimatePhase phase)
{
	return IsValidClimatePhase(phase) ? CLIMATE_PHASE_NAMES[to_underlying(phase)] : "invalid";
}

/**
 * Map a full-range random number uniformly onto [0, limit), the way RandomRange() does.
 * @param random A full-range 32 bit random number.
 * @param limit The number of possible results.
 * @return A number in [0, \a limit).
 */
static uint32_t ScaleRandom(uint32_t random, uint32_t limit)
{
	return static_cast<uint32_t>((static_cast<uint64_t>(random) * limit) >> std::numeric_limits<uint32_t>::digits);
}

/**
 * Decide whether an event with a given chance happens.
 * @param random A full-range 32 bit random number.
 * @param chance The chance of the event.
 * @return True when the event happens.
 */
static bool IsRandomChanceHit(uint32_t random, BasisPoints chance)
{
	return static_cast<int64_t>(ScaleRandom(random, BASIS_POINTS_PER_UNIT)) < chance.base();
}

/**
 * Draw the length of a phase that begins.
 * @param phase The phase; must be valid.
 * @param random A full-range 32 bit random number.
 * @return The length in months, uniformly distributed over the phase's length range.
 */
uint16_t DrawClimatePhaseLength(ClimatePhase phase, uint32_t random)
{
	const ClimatePhaseBalance &balance = GetClimatePhaseBalance(phase);
	return static_cast<uint16_t>(balance.min_months + ScaleRandom(random, balance.max_months - balance.min_months + 1));
}

/**
 * Move the base rate one month towards its target. The central bank moves by one
 * #CLIMATE_BASE_RATE_STEP towards the target (or onto it when closer), unless it holds this month.
 * @param current The base rate now.
 * @param target The base rate of the current phase.
 * @param random A full-range 32 bit random number; decides whether the bank holds.
 * @return The base rate next month, within [#CLIMATE_BASE_RATE_MIN, #CLIMATE_BASE_RATE_MAX].
 */
BasisPoints StepClimateBaseRate(BasisPoints current, BasisPoints target, uint32_t random)
{
	if (!IsRandomChanceHit(random, CLIMATE_BASE_RATE_HOLD_CHANCE)) {
		current = current + std::clamp(target.base() - current.base(), -CLIMATE_BASE_RATE_STEP.base(), CLIMATE_BASE_RATE_STEP.base());
	}
	return std::clamp(current, CLIMATE_BASE_RATE_MIN, CLIMATE_BASE_RATE_MAX);
}

/**
 * Move an index one month towards its target: it covers a share of the distance (at most
 * ClimateIndexRules::max_pull) and moves randomly by up to ClimateIndexRules::noise either way.
 * @param current The index now.
 * @param target The index target of the current phase.
 * @param rules How the index moves.
 * @param random A full-range 32 bit random number; draws the noise.
 * @return The index next month, within the bounds of \a rules.
 */
BasisPoints StepClimateIndex(BasisPoints current, BasisPoints target, const ClimateIndexRules &rules, uint32_t random)
{
	const int64_t gap = static_cast<int64_t>(target.base()) - current.base();
	const int64_t pull = std::clamp<int64_t>(MulDivSaturating(gap, rules.pull.base(), BASIS_POINTS_PER_UNIT, Rounding::Nearest), -rules.max_pull.base(), rules.max_pull.base());
	const int64_t noise = static_cast<int64_t>(ScaleRandom(random, static_cast<uint32_t>(2 * rules.noise.base() + 1))) - rules.noise.base();
	const int64_t next = std::clamp<int64_t>(current.base() + pull + noise, rules.min.base(), rules.max.base());
	return BasisPoints{static_cast<int32_t>(next)};
}

/**
 * Advance the climate by one month: end the current phase when its length is reached (and draw
 * the length of the next one), then move every index towards the targets of the phase.
 * @param state The climate now; must be valid.
 * @param random The random numbers of this month.
 * @return The climate next month.
 */
ClimateState AdvanceClimateMonth(const ClimateState &state, const ClimateMonthRandom &random)
{
	ClimateState next = state;
	next.months_in_phase++;
	if (next.months_in_phase >= next.phase_length) {
		next.phase = GetNextClimatePhase(next.phase);
		next.months_in_phase = 0;
		next.phase_length = DrawClimatePhaseLength(next.phase, random.phase_length);
	}

	const ClimatePhaseBalance &balance = GetClimatePhaseBalance(next.phase);
	next.base_rate = StepClimateBaseRate(next.base_rate, balance.base_rate, random.base_rate);
	next.price_earnings = StepClimateIndex(next.price_earnings, balance.price_earnings, CLIMATE_PRICE_EARNINGS_RULES, random.price_earnings);
	next.demand = StepClimateIndex(next.demand, balance.demand, CLIMATE_DEMAND_RULES, random.demand);
	return next;
}

/**
 * Make a climate that has settled into a phase: every index is at the phase's target.
 * @param phase The phase; must be valid.
 * @param months_in_phase Months the phase has lasted; below \a phase_length.
 * @param phase_length Length of the phase in months; at least 1.
 * @return The climate.
 */
ClimateState MakeSettledClimateState(ClimatePhase phase, uint16_t months_in_phase, uint16_t phase_length)
{
	const ClimatePhaseBalance &balance = GetClimatePhaseBalance(phase);
	return {phase, months_in_phase, phase_length, balance.base_rate, balance.price_earnings, balance.demand};
}

/**
 * Make the climate of a new game: the beginning of #CLIMATE_NEW_GAME_PHASE.
 * @param random A full-range 32 bit random number; draws the length of the first phase.
 * @return The climate.
 */
ClimateState MakeNewGameClimateState(uint32_t random)
{
	return MakeSettledClimateState(CLIMATE_NEW_GAME_PHASE, 0, DrawClimatePhaseLength(CLIMATE_NEW_GAME_PHASE, random));
}

/**
 * Make the climate of a savegame without climate data from upstream's economy state.
 * An upstream recession continues as #CLIMATE_SLUMP_PHASE for as long as upstream would have let
 * it run (capped at the shortest length of that phase); otherwise the game continues in the middle
 * of a #CLIMATE_CALM_PHASE of typical length. No random numbers are needed, so loading is
 * deterministic.
 * @param in_recession Whether upstream's economy is in a recession.
 * @param recession_months_left Months until upstream would have ended the recession; ignored when not \a in_recession.
 * @return The climate.
 */
ClimateState MakeClimateStateFromUpstream(bool in_recession, int recession_months_left)
{
	if (!in_recession) {
		const ClimatePhaseBalance &calm = GetClimatePhaseBalance(CLIMATE_CALM_PHASE);
		return MakeSettledClimateState(CLIMATE_CALM_PHASE, 0, (calm.min_months + calm.max_months) / 2);
	}

	const uint16_t length = GetClimatePhaseBalance(CLIMATE_SLUMP_PHASE).min_months;
	const uint16_t months_left = static_cast<uint16_t>(std::clamp<int>(recession_months_left, 1, length));
	return MakeSettledClimateState(CLIMATE_SLUMP_PHASE, length - months_left, length);
}

/**
 * Bring a loaded climate within the current rules, so that a savegame made with other balance
 * values continues sensibly: indices are clamped to their bounds, the base rate is put on the
 * step grid and the months of the phase are made consistent.
 * @param state The loaded climate.
 * @return A valid climate as close to \a state as possible; the neutral climate if the phase is invalid.
 */
ClimateState SanitiseClimateState(const ClimateState &state)
{
	if (!IsValidClimatePhase(state.phase)) return CLIMATE_NEUTRAL_STATE;

	ClimateState result = state;
	result.phase_length = std::max<uint16_t>(result.phase_length, 1);
	result.months_in_phase = std::min<uint16_t>(result.months_in_phase, result.phase_length - 1);

	const int32_t step = CLIMATE_BASE_RATE_STEP.base();
	result.base_rate = std::clamp(BasisPoints{result.base_rate.base() / step * step}, CLIMATE_BASE_RATE_MIN, CLIMATE_BASE_RATE_MAX);
	result.price_earnings = std::clamp(result.price_earnings, CLIMATE_PRICE_EARNINGS_RULES.min, CLIMATE_PRICE_EARNINGS_RULES.max);
	result.demand = std::clamp(result.demand, CLIMATE_DEMAND_RULES.min, CLIMATE_DEMAND_RULES.max);
	return result;
}

/**
 * Check every invariant of a climate.
 * @param state The climate.
 * @return True when the phase is valid, its months are consistent and every index is within its bounds.
 */
bool IsValidClimateState(const ClimateState &state)
{
	return IsValidClimatePhase(state.phase) &&
			state.phase_length >= 1 &&
			state.months_in_phase < state.phase_length &&
			IsValidClimateBaseRate(state.base_rate) &&
			IsWithinClimateIndexBounds(state.price_earnings, CLIMATE_PRICE_EARNINGS_RULES) &&
			IsWithinClimateIndexBounds(state.demand, CLIMATE_DEMAND_RULES);
}
