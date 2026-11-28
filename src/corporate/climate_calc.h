/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file climate_calc.h Pure functions of the economic climate: phase transitions and index movement.
 *
 * Nothing here reads game state or draws random numbers; random numbers are passed in, so the
 * same inputs always give the same climate.
 */

#ifndef CLIMATE_CALC_H
#define CLIMATE_CALC_H

#include "climate_balance.h"

/**
 * Check whether a value is a real phase of the business cycle.
 * @param phase The value to check.
 * @return True when \a phase is a phase other than ClimatePhase::End.
 */
constexpr bool IsValidClimatePhase(ClimatePhase phase)
{
	return to_underlying(phase) < CLIMATE_PHASE_COUNT;
}

/**
 * Get the balance of a phase of the business cycle.
 * @param phase The phase; must be valid.
 * @return Length range and index targets of the phase.
 */
constexpr const ClimatePhaseBalance &GetClimatePhaseBalance(ClimatePhase phase)
{
	assert(IsValidClimatePhase(phase));
	return _climate_phase_balance[to_underlying(phase)];
}

/**
 * Get the phase that follows a phase of the business cycle.
 * @param phase The phase; must be valid.
 * @return The next phase; Recovery follows Depression.
 */
constexpr ClimatePhase GetNextClimatePhase(ClimatePhase phase)
{
	assert(IsValidClimatePhase(phase));
	return static_cast<ClimatePhase>((to_underlying(phase) + 1) % CLIMATE_PHASE_COUNT);
}

/**
 * Check whether upstream's recession (production halved, no new industries) is active.
 * @param phase The phase of the business cycle.
 * @param recessions_enabled Whether the player enabled upstream's "Recessions" setting.
 * @return True during #CLIMATE_SLUMP_PHASE when recessions are enabled.
 */
constexpr bool HasClimateProductionSlump(ClimatePhase phase, bool recessions_enabled)
{
	return recessions_enabled && phase == CLIMATE_SLUMP_PHASE;
}

std::string_view GetClimatePhaseName(ClimatePhase phase);
uint16_t DrawClimatePhaseLength(ClimatePhase phase, uint32_t random);
BasisPoints StepClimateBaseRate(BasisPoints current, BasisPoints target, uint32_t random);
BasisPoints StepClimateIndex(BasisPoints current, BasisPoints target, const ClimateIndexRules &rules, uint32_t random);
ClimateState AdvanceClimateMonth(const ClimateState &state, const ClimateMonthRandom &random);
ClimateState MakeSettledClimateState(ClimatePhase phase, uint16_t months_in_phase, uint16_t phase_length);
ClimateState MakeNewGameClimateState(uint32_t random);
ClimateState MakeClimateStateFromUpstream(bool in_recession, int recession_months_left);
ClimateState SanitiseClimateState(const ClimateState &state);
bool IsValidClimateState(const ClimateState &state);

#endif /* CLIMATE_CALC_H */
