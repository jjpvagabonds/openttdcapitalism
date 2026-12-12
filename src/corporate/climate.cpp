/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file climate.cpp The economic climate: lifecycle, monthly advance, announcements and queries.
 *
 * While the business cycle is simulated the climate also owns upstream's recession: upstream's
 * random trigger (HandleEconomyFluctuations()) is switched off through
 * CorporateOwnsEconomyFluctuations(), and the climate sets upstream's recession counter so that
 * EconomyIsInRecession() is true exactly during a production slump (see #CLIMATE_SLUMP_PHASE).
 */

#include "../stdafx.h"
#include "climate_base.h"
#include "climate_calc.h"
#include "climate_func.h"
#include "corporate_save_version.h"

#include "../core/random_func.hpp"
#include "../debug.h"
#include "../economy_func.h"
#include "../news_func.h"
#include "../settings_type.h"
#include "../strings_func.h"
#include "../timer/timer_game_economy.h"
#include "../window_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

ClimateState _climate = CLIMATE_NEUTRAL_STATE;

/** A value of upstream's recession counter (Economy::fluct) during a recession: EconomyIsInRecession() is true up to 0. */
static constexpr int16_t UPSTREAM_FLUCT_IN_RECESSION = 0;
/** A value of upstream's recession counter outside a recession: the shortest gap, in months, upstream's own trigger draws after a recession. */
static constexpr int16_t UPSTREAM_FLUCT_CALM = 312;
/** HandleEconomyFluctuations() ends a recession when the counter, which it lowers by one every month, reaches this value. */
static constexpr int16_t UPSTREAM_FLUCT_RECESSION_END = -12;

static_assert(CLIMATE_SLUMP_PHASE == ClimatePhase::Depression, "the depression news tells the player about the production slump");

/**
 * Check whether the business cycle is simulated: the corporate layer and its business cycle
 * setting are both on. Otherwise the climate stands still, every query returns the neutral
 * climate, and upstream's own recessions work exactly as in stock OpenTTD.
 * @return True when the business cycle is simulated.
 */
bool IsBusinessCycleSimulated()
{
	return _settings_game.corporate.enabled && _settings_game.corporate.business_cycle;
}

/**
 * Get the climate as other systems see it.
 * @return The simulated climate, or #CLIMATE_NEUTRAL_STATE while the business cycle is not simulated.
 */
static const ClimateState &GetVisibleClimate()
{
	return IsBusinessCycleSimulated() ? _climate : CLIMATE_NEUTRAL_STATE;
}

/**
 * Get the current phase of the business cycle.
 * @return The phase.
 */
ClimatePhase GetClimatePhase()
{
	return GetVisibleClimate().phase;
}

/**
 * Get how long the current phase of the business cycle has lasted.
 * @return Whole months since the phase began; 0 during its first month.
 */
uint GetMonthsInClimatePhase()
{
	return GetVisibleClimate().months_in_phase;
}

/**
 * Get the base interest rate set by the central bank, which lags the business cycle.
 * @return The rate per year in basis points (525 = 5.25 %), a multiple of 25, between 200 and 1000.
 */
BasisPoints GetBaseInterestRate()
{
	return GetVisibleClimate().base_rate;
}

/**
 * Get the market sentiment as the price/earnings multiple shares should trade at.
 * ApplyBasisPoints(annual_earnings, GetMarketPriceEarningsMultiple(), ...) is the matching price.
 * @return The multiple in basis points (110'000 = 11 times annual earnings), between 5x and 18x.
 */
BasisPoints GetMarketPriceEarningsMultiple()
{
	return GetVisibleClimate().price_earnings;
}

/**
 * Get the demand factor, for scaling cargo payments and commodity prices.
 * @return The factor in basis points (10'000 = 100 % = normal demand), between 80 % and 120 %.
 */
BasisPoints GetDemandFactor()
{
	return GetVisibleClimate().demand;
}

/**
 * Get how freely banks lend, for scaling the limits of the asset-based lenders. It lags the cycle:
 * high in a recovery and an expansion, falling through a boom, low in a recession and a depression.
 * A crisis of a later milestone may override it.
 * @return The appetite in basis points (10'000 = 100 % = normal), between 50 % and 125 %.
 */
BasisPoints GetCreditAppetite()
{
	return GetVisibleClimate().credit_appetite;
}

/**
 * Format a ratio as a percentage, for debug output.
 * @param value The ratio; not negative.
 * @return The ratio as e.g. "5.25%".
 */
static std::string FormatPercent(BasisPoints value)
{
	return fmt::format("{}.{:02}%", value.base() / BASIS_POINTS_PER_PERCENT, value.base() % BASIS_POINTS_PER_PERCENT);
}

/**
 * Format a ratio as a multiple, for debug output.
 * @param value The ratio; not negative.
 * @return The ratio as e.g. "12.40x".
 */
static std::string FormatMultiple(BasisPoints value)
{
	return fmt::format("{}.{:02}x", value.base() / BASIS_POINTS_PER_UNIT, value.base() % BASIS_POINTS_PER_UNIT / BASIS_POINTS_PER_PERCENT);
}

/**
 * Describe a climate in one line, for debug output.
 * @param state The climate.
 * @return Phase, months into the phase of its length, and the indices.
 */
static std::string FormatClimate(const ClimateState &state)
{
	return fmt::format("{} {}/{} months, base rate {}, P/E {}, demand {}, credit appetite {}", GetClimatePhaseName(state.phase), state.months_in_phase, state.phase_length,
			FormatPercent(state.base_rate), FormatMultiple(state.price_earnings), FormatPercent(state.demand), FormatPercent(state.credit_appetite));
}

/**
 * Describe the climate other systems see in one line, for debug output.
 * @return The visible climate, marked when the business cycle is off.
 */
static std::string DescribeVisibleClimate()
{
	return FormatClimate(GetVisibleClimate()) + (IsBusinessCycleSimulated() ? "" : " (business cycle off)");
}

/** Set upstream's recession counter so that EconomyIsInRecession() is true exactly during a production slump. */
static void SyncUpstreamRecession()
{
	const bool slump = HasClimateProductionSlump(_climate.phase, _settings_game.difficulty.economy);
	_economy.fluct = slump ? UPSTREAM_FLUCT_IN_RECESSION : UPSTREAM_FLUCT_CALM;
}

/**
 * Get the newspaper text announcing a phase: a headline and what the phase means for the player.
 * @param phase The phase that begins.
 * @param production_slump Whether production is halved during the phase.
 * @return The string.
 */
static StringID GetClimateNewsString(ClimatePhase phase, bool production_slump)
{
	switch (phase) {
		case ClimatePhase::Recovery: return STR_CLIMATE_NEWS_RECOVERY;
		case ClimatePhase::Expansion: return STR_CLIMATE_NEWS_EXPANSION;
		case ClimatePhase::Boom: return STR_CLIMATE_NEWS_BOOM;
		case ClimatePhase::Recession: return STR_CLIMATE_NEWS_RECESSION;
		case ClimatePhase::Depression: return production_slump ? STR_CLIMATE_NEWS_DEPRESSION_SLUMP : STR_CLIMATE_NEWS_DEPRESSION;
		default: NOT_REACHED();
	}
}

/** Put the beginning of the current phase in the newspaper. This replaces upstream's recession news. */
static void AnnounceClimatePhase()
{
	const bool slump = HasClimateProductionSlump(_climate.phase, _settings_game.difficulty.economy);
	AddNewsItem(GetEncodedString(GetClimateNewsString(_climate.phase, slump)), NewsType::Economy, NewsStyle::Normal, {});
}

/** Drop the climate before a new game or a savegame load. */
static void ResetClimate()
{
	_climate = CLIMATE_NEUTRAL_STATE;
}

/** Draw the climate of a newly generated world. Drawn whether or not the cycle is simulated, so the setting does not change the random sequence. */
static void NewGameClimate()
{
	_climate = MakeNewGameClimateState(Random());
	if (IsBusinessCycleSimulated()) SyncUpstreamRecession();
	Debug(corporate, 1, "Climate of the new game: {}", DescribeVisibleClimate());
}

/**
 * Derive the climate of a savegame without climate data from upstream's recession state, and make
 * loaded climate data valid. A savegame with climate data keeps upstream's recession counter as
 * saved: the climate sets it every month, and setting it here would differ from the game that was
 * saved whenever upstream's "Recessions" setting changed since the month began (a client joining a
 * network game then falls out of step with the server until the next month).
 */
static void AfterLoadClimate()
{
	if (IsCorporateSaveVersionBefore(CSV_CLIMATE)) {
		_climate = MakeClimateStateFromUpstream(EconomyIsInRecession(), _economy.fluct - UPSTREAM_FLUCT_RECESSION_END);
		Debug(corporate, 1, "Climate: no climate data in the savegame; upstream recession: {}", EconomyIsInRecession());
		if (IsBusinessCycleSimulated()) SyncUpstreamRecession();
	} else {
		/* A savegame without the credit appetite starts it at the target of its phase, as a new phase would settle. */
		if (IsCorporateSaveVersionBefore(CSV_BANKING)) _climate.credit_appetite = GetClimatePhaseBalance(_climate.phase).credit_appetite;
		_climate = SanitiseClimateState(_climate);
	}
	Debug(corporate, 1, "Climate after load: {}", DescribeVisibleClimate());
}

/** Advance the climate by one month and announce a new phase. */
static void AdvanceClimate()
{
	if (!IsBusinessCycleSimulated()) return;

	ClimateMonthRandom random;
	random.phase_length = Random();
	random.base_rate = Random();
	random.price_earnings = Random();
	random.demand = Random();
	random.credit_appetite = Random();

	const ClimatePhase previous = _climate.phase;
	_climate = AdvanceClimateMonth(_climate, random);
	SyncUpstreamRecession();
	/* The indices change only here; the windows showing them re-read them (the stock exchange's header strip is updated with its prices). */
	InvalidateWindowClassesData(WC_ECONOMIC_CLIMATE);
	if (_climate.phase == previous) return;

	Debug(corporate, 1, "Climate {}-{:02}: new phase {}{}", TimerGameEconomy::year, TimerGameEconomy::month + 1, FormatClimate(_climate), EconomyIsInRecession() ? ", production halved" : "");
	AnnounceClimatePhase();
}

/**
 * Describe the saved state of the climate in one line, and upstream's recession counter it sets,
 * for the comparisons of the determinism and multiplayer checks.
 * @param lines The lines to append to.
 */
static void DumpClimate(std::vector<std::string> &lines)
{
	lines.push_back(fmt::format("Climate: phase {} month {} of {}, base rate {}, multiple {}, demand {}, credit appetite {}, upstream fluctuation {}", to_underlying(_climate.phase),
			_climate.months_in_phase, _climate.phase_length, _climate.base_rate.base(), _climate.price_earnings.base(), _climate.demand.base(), _climate.credit_appetite.base(), _economy.fluct));
}

/** Log the climate once a year, to judge the simulation in headless runs. */
static void LogClimateYear()
{
	Debug(corporate, 1, "Climate {}: {}", TimerGameEconomy::year, DescribeVisibleClimate());
}

extern const CorporateSubsystem _climate_subsystem{
	.name = "climate",
	.reset = ResetClimate,
	.new_game = NewGameClimate,
	.after_load = AfterLoadClimate,
	.economy_month = AdvanceClimate,
	.economy_year = LogClimateYear,
	.dump = DumpClimate,
};
