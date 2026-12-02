/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file climate_type.h Types of the economic climate: the phases of the business cycle and the climate state.
 *
 * All indices are #BasisPoints (1/10000):
 * - base interest rate: per year, 525 = 5.25 %;
 * - market sentiment: the price/earnings multiple, 110'000 = 11 times annual earnings;
 * - demand factor: 10'000 = 100 % = normal demand;
 * - credit appetite: 10'000 = 100 % = banks lend their normal share of a company's assets.
 */

#ifndef CLIMATE_TYPE_H
#define CLIMATE_TYPE_H

#include "../core/enum_type.hpp"
#include "corporate_type.h"

/**
 * Phases of the business cycle, in the order in which they follow each other. After
 * #ClimatePhase::Depression the cycle starts again with #ClimatePhase::Recovery.
 * The numeric values are saved: never reorder them.
 */
enum class ClimatePhase : uint8_t {
	Recovery, ///< The economy picks up after a depression; money is still cheap.
	Expansion, ///< Steady growth; demand and share prices rise, interest rates follow.
	Boom, ///< The peak: demand and share prices are highest, interest rates climb.
	Recession, ///< Contraction: demand and share prices fall, interest rates are cut.
	Depression, ///< The trough: demand and share prices are lowest.

	End, ///< End marker; number of phases.
};

/** Number of phases of the business cycle. */
static constexpr size_t CLIMATE_PHASE_COUNT = to_underlying(ClimatePhase::End);

/**
 * Complete state of the economic climate. All of it is saved, so a loaded game continues the
 * cycle exactly where it was saved.
 */
struct ClimateState {
	ClimatePhase phase; ///< Current phase of the business cycle.
	uint16_t months_in_phase; ///< Whole months the current phase has lasted; 0 during its first month. Always below #phase_length.
	uint16_t phase_length; ///< Length of the current phase in months, drawn when the phase began; at least 1.
	BasisPoints base_rate; ///< Base interest rate per year (525 = 5.25 %); a multiple of #CLIMATE_BASE_RATE_STEP.
	BasisPoints price_earnings; ///< Market sentiment: the price/earnings multiple shares should trade at (110'000 = 11 times annual earnings).
	BasisPoints demand; ///< Demand factor (10'000 = 100 % = normal demand).
	BasisPoints credit_appetite; ///< How freely banks lend (10'000 = 100 % = their normal share of a company's assets); scales the limits of the asset-based lenders.

	/**
	 * Compare two climate states field by field.
	 * @param other The state to compare with.
	 * @return True when both states are identical.
	 */
	constexpr bool operator==(const ClimateState &other) const = default;
};

/** The random numbers one month of the climate consumes. Each one is a full-range 32 bit random number. */
struct ClimateMonthRandom {
	uint32_t phase_length; ///< Draws the length of a phase that begins this month.
	uint32_t base_rate; ///< Decides whether the central bank holds the base rate this month.
	uint32_t price_earnings; ///< Noise of the market sentiment.
	uint32_t demand; ///< Noise of the demand factor.
	uint32_t credit_appetite; ///< Noise of the credit appetite.
};

#endif /* CLIMATE_TYPE_H */
