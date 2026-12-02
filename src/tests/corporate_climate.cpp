/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file corporate_climate.cpp Tests of the economic climate: business cycle, indices and the hand-over of upstream's recession. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../corporate/climate_base.h"
#include "../corporate/climate_calc.h"
#include "../corporate/climate_func.h"
#include "../corporate/corporate_hooks.h"
#include "../corporate/corporate_save_version.h"
#include "../economy_func.h"
#include "../settings_type.h"

#include "../safeguards.h"

/** Months in the long simulated runs: 200 years. */
static constexpr int LONG_RUN_MONTHS = 200 * 12;

/** A small deterministic random number generator for the tests: a 64 bit LCG returning its upper half. */
class TestRandom {
public:
	/**
	 * Create a generator.
	 * @param seed The seed.
	 */
	explicit TestRandom(uint64_t seed) : state(seed) {}

	/**
	 * Draw the next number.
	 * @return A full-range 32 bit number.
	 */
	uint32_t Next()
	{
		this->state = this->state * MULTIPLIER + INCREMENT;
		return static_cast<uint32_t>(this->state >> std::numeric_limits<uint32_t>::digits);
	}

	/**
	 * Draw the random numbers of one month.
	 * @return The numbers.
	 */
	ClimateMonthRandom NextMonth()
	{
		return {this->Next(), this->Next(), this->Next(), this->Next(), this->Next()};
	}

private:
	static constexpr uint64_t MULTIPLIER = 6364136223846793005ULL; ///< Multiplier of Knuth's MMIX generator.
	static constexpr uint64_t INCREMENT = 1442695040888963407ULL; ///< Increment of Knuth's MMIX generator.

	uint64_t state; ///< State of the generator.
};

/**
 * Simulate the climate month by month.
 * @param start The climate to start from.
 * @param months Number of months to simulate.
 * @param random Source of the random numbers of each month.
 * @return The climate of every month, \a start first.
 */
template <typename TRandom>
static std::vector<ClimateState> Simulate(const ClimateState &start, int months, TRandom &&random)
{
	std::vector<ClimateState> states{start};
	for (int i = 0; i < months; i++) states.push_back(AdvanceClimateMonth(states.back(), random()));
	return states;
}

/**
 * Simulate the climate with the test generator.
 * @param start The climate to start from.
 * @param months Number of months to simulate.
 * @param seed Seed of the generator.
 * @return The climate of every month, \a start first.
 */
static std::vector<ClimateState> SimulateWithSeed(const ClimateState &start, int months, uint64_t seed)
{
	TestRandom random(seed);
	return Simulate(start, months, [&random]() { return random.NextMonth(); });
}

/**
 * The same random number for every draw of a month.
 * @param value The number.
 * @return The random numbers of one month.
 */
static ClimateMonthRandom ConstantMonth(uint32_t value)
{
	return {value, value, value, value, value};
}

/** A random number that gives exactly zero noise in StepClimateIndex() and makes the central bank move. */
static constexpr uint32_t RANDOM_MIDDLE = 0x8000'0000;

TEST_CASE("Climate phases - the order is a cycle", "[corporate]")
{
	const std::array<ClimatePhase, CLIMATE_PHASE_COUNT> expected{ClimatePhase::Recovery, ClimatePhase::Expansion, ClimatePhase::Boom, ClimatePhase::Recession, ClimatePhase::Depression};

	ClimatePhase phase = ClimatePhase::Recovery;
	std::set<std::string_view> names;
	for (ClimatePhase expected_phase : expected) {
		CHECK(phase == expected_phase);
		CHECK(IsValidClimatePhase(phase));
		CHECK(names.insert(GetClimatePhaseName(phase)).second);
		phase = GetNextClimatePhase(phase);
	}
	CHECK(phase == ClimatePhase::Recovery);
	CHECK_FALSE(IsValidClimatePhase(ClimatePhase::End));
	CHECK(GetClimatePhaseName(ClimatePhase::End) == "invalid");
}

TEST_CASE("Climate phases - drawn lengths stay within bounds", "[corporate]")
{
	for (ClimatePhase phase = ClimatePhase::Recovery; phase != ClimatePhase::End; phase = static_cast<ClimatePhase>(to_underlying(phase) + 1)) {
		const ClimatePhaseBalance &balance = GetClimatePhaseBalance(phase);
		CHECK(balance.phase == phase);

		/* The extremes of the random number give the extremes of the length. */
		CHECK(DrawClimatePhaseLength(phase, 0) == balance.min_months);
		CHECK(DrawClimatePhaseLength(phase, UINT32_MAX) == balance.max_months);

		/* Every length in the range can be drawn. */
		const uint64_t lengths = balance.max_months - balance.min_months + 1;
		for (uint64_t k = 0; k < lengths; k++) {
			const uint32_t random = static_cast<uint32_t>(((k << 32) + (uint64_t{1} << 31)) / lengths);
			CHECK(DrawClimatePhaseLength(phase, random) == balance.min_months + k);
		}

		/* Any random number gives a length within the range. */
		TestRandom random(to_underlying(phase) + 1);
		for (int i = 0; i < 10'000; i++) {
			const uint16_t length = DrawClimatePhaseLength(phase, random.Next());
			REQUIRE(length >= balance.min_months);
			REQUIRE(length <= balance.max_months);
		}
	}
}

TEST_CASE("Climate indices - each index moves towards its target", "[corporate]")
{
	/* The base rate moves by exactly one step, lands on a target closer than that, and may hold. */
	CHECK(StepClimateBaseRate(BasisPoints{500}, BasisPoints{900}, UINT32_MAX) == BasisPoints{525});
	CHECK(StepClimateBaseRate(BasisPoints{900}, BasisPoints{500}, UINT32_MAX) == BasisPoints{875});
	CHECK(StepClimateBaseRate(BasisPoints{500}, BasisPoints{500}, UINT32_MAX) == BasisPoints{500});
	CHECK(StepClimateBaseRate(BasisPoints{500}, BasisPoints{900}, 0) == BasisPoints{500});
	CHECK(StepClimateBaseRate(CLIMATE_BASE_RATE_MAX, BasisPoints{2'000}, UINT32_MAX) == CLIMATE_BASE_RATE_MAX);

	/* Without noise, an index covers its pull share of the gap, at most max_pull, and converges. */
	const ClimateIndexRules &rules = CLIMATE_PRICE_EARNINGS_RULES;
	const BasisPoints far = StepClimateIndex(rules.min, rules.max, rules, RANDOM_MIDDLE);
	CHECK(far == rules.min + rules.max_pull.base());
	const BasisPoints near = StepClimateIndex(BasisPoints{100'000}, BasisPoints{104'000}, rules, RANDOM_MIDDLE);
	CHECK(near == BasisPoints{100'000 + 4'000 * rules.pull.base() / BASIS_POINTS_PER_UNIT});

	BasisPoints value = rules.max;
	const BasisPoints target{70'000};
	for (int month = 0; month < 120; month++) {
		const BasisPoints next = StepClimateIndex(value, target, rules, RANDOM_MIDDLE);
		CHECK(next <= value);
		CHECK(next >= target);
		value = next;
	}
	CHECK(value.base() - target.base() <= 1);

	/* Noise reaches both ends of its range. */
	CHECK(StepClimateIndex(target, target, rules, 0) == target - rules.noise.base());
	CHECK(StepClimateIndex(target, target, rules, UINT32_MAX) == target + rules.noise.base());
}

TEST_CASE("Climate indices - bounds hold forever", "[corporate]")
{
	const ClimateState lowest{ClimatePhase::Depression, 0, 1, CLIMATE_BASE_RATE_MIN, CLIMATE_PRICE_EARNINGS_RULES.min, CLIMATE_DEMAND_RULES.min, CLIMATE_CREDIT_APPETITE_RULES.min};
	const ClimateState highest{ClimatePhase::Boom, 0, 1, CLIMATE_BASE_RATE_MAX, CLIMATE_PRICE_EARNINGS_RULES.max, CLIMATE_DEMAND_RULES.max, CLIMATE_CREDIT_APPETITE_RULES.max};
	const std::array<ClimateState, 4> starts{MakeNewGameClimateState(0), CLIMATE_NEUTRAL_STATE, lowest, highest};

	for (const ClimateState &start : starts) {
		REQUIRE(IsValidClimateState(start));

		std::vector<std::vector<ClimateState>> runs;
		runs.push_back(SimulateWithSeed(start, LONG_RUN_MONTHS, 1));
		runs.push_back(Simulate(start, LONG_RUN_MONTHS, []() { return ConstantMonth(0); }));
		runs.push_back(Simulate(start, LONG_RUN_MONTHS, []() { return ConstantMonth(UINT32_MAX); }));
		bool flip = false;
		runs.push_back(Simulate(start, LONG_RUN_MONTHS, [&flip]() { flip = !flip; return ConstantMonth(flip ? UINT32_MAX : 0); }));

		for (const std::vector<ClimateState> &run : runs) {
			for (const ClimateState &state : run) {
				REQUIRE(IsValidClimateState(state));
				REQUIRE(state.phase_length <= GetClimatePhaseBalance(state.phase).max_months);
			}
		}
	}
}

TEST_CASE("Climate indices - movement per month is bounded", "[corporate]")
{
	const int32_t max_price_earnings_move = CLIMATE_PRICE_EARNINGS_RULES.max_pull.base() + CLIMATE_PRICE_EARNINGS_RULES.noise.base();
	const int32_t max_demand_move = CLIMATE_DEMAND_RULES.max_pull.base() + CLIMATE_DEMAND_RULES.noise.base();
	const int32_t max_appetite_move = CLIMATE_CREDIT_APPETITE_RULES.max_pull.base() + CLIMATE_CREDIT_APPETITE_RULES.noise.base();

	int phase_changes = 0;
	for (uint64_t seed = 1; seed <= 5; seed++) {
		const std::vector<ClimateState> run = SimulateWithSeed(MakeNewGameClimateState(static_cast<uint32_t>(seed)), LONG_RUN_MONTHS, seed);
		for (size_t i = 1; i < run.size(); i++) {
			const ClimateState &before = run[i - 1];
			const ClimateState &after = run[i];
			if (after.phase != before.phase) phase_changes++;

			const int32_t rate_move = after.base_rate.base() - before.base_rate.base();
			REQUIRE((rate_move == 0 || std::abs(rate_move) == CLIMATE_BASE_RATE_STEP.base()));
			REQUIRE(std::abs(after.price_earnings.base() - before.price_earnings.base()) <= max_price_earnings_move);
			REQUIRE(std::abs(after.demand.base() - before.demand.base()) <= max_demand_move);
			REQUIRE(std::abs(after.credit_appetite.base() - before.credit_appetite.base()) <= max_appetite_move);
		}
	}
	/* The bounds held across many phase boundaries, i.e. there are no jumps when a phase changes. */
	CHECK(phase_changes > 100);
}

TEST_CASE("Climate - identical inputs give identical outputs", "[corporate]")
{
	const ClimateState start = MakeNewGameClimateState(12345);
	CHECK(start == MakeNewGameClimateState(12345));
	CHECK(SimulateWithSeed(start, LONG_RUN_MONTHS, 7) == SimulateWithSeed(start, LONG_RUN_MONTHS, 7));
	CHECK(SimulateWithSeed(start, LONG_RUN_MONTHS, 7) != SimulateWithSeed(start, LONG_RUN_MONTHS, 8));

	const ClimateMonthRandom month{1, 2, 3, 4, 5};
	CHECK(AdvanceClimateMonth(start, month) == AdvanceClimateMonth(start, month));
}

/** Statistics of one phase over a long run. */
struct PhaseStatistics {
	int entries = 0; ///< Number of times the phase began.
	int months = 0; ///< Number of months spent in the phase.
	int64_t base_rate = 0; ///< Sum of the base rate over those months.
	int64_t price_earnings = 0; ///< Sum of the price/earnings multiple over those months.
	int64_t demand = 0; ///< Sum of the demand factor over those months.
	int64_t credit_appetite = 0; ///< Sum of the credit appetite over those months.
};

TEST_CASE("Climate - a long run is plausible", "[corporate]")
{
	const std::vector<ClimateState> run = SimulateWithSeed(MakeNewGameClimateState(42), LONG_RUN_MONTHS, 42);

	std::array<PhaseStatistics, CLIMATE_PHASE_COUNT> stats{};
	int64_t demand_sum = 0;
	for (size_t i = 1; i < run.size(); i++) {
		const ClimateState &state = run[i];
		PhaseStatistics &phase = stats[to_underlying(state.phase)];
		if (state.phase != run[i - 1].phase) phase.entries++;
		phase.months++;
		phase.base_rate += state.base_rate.base();
		phase.price_earnings += state.price_earnings.base();
		phase.demand += state.demand.base();
		phase.credit_appetite += state.credit_appetite.base();
		demand_sum += state.demand.base();
	}

	/* Every phase comes round many times, and on average lasts about the middle of its range. */
	int mid_sum = 0;
	for (const ClimatePhaseBalance &balance : _climate_phase_balance) mid_sum += balance.min_months + balance.max_months;
	for (const ClimatePhaseBalance &balance : _climate_phase_balance) {
		const PhaseStatistics &phase = stats[to_underlying(balance.phase)];
		INFO("phase " << GetClimatePhaseName(balance.phase) << ": " << phase.entries << " entries, " << phase.months << " months");
		CHECK(phase.entries >= 15);

		const int mid = balance.min_months + balance.max_months; // twice the middle of the range
		CHECK(phase.months * 2 * 5 >= phase.entries * mid * 4); // mean length at least 80 % of the middle
		CHECK(phase.months * 2 * 5 <= (phase.entries + 1) * mid * 6); // and at most 120 %, counting the unfinished last phase

		/* Share of time: within half and one and a half times the expected share. */
		CHECK(phase.months * mid_sum * 2 >= LONG_RUN_MONTHS * mid);
		CHECK(phase.months * mid_sum * 2 <= LONG_RUN_MONTHS * mid * 3);
	}

	/* Averages per phase follow the cycle: sentiment and demand peak in the boom and bottom out in the depression. */
	auto average = [&stats](ClimatePhase phase, int64_t PhaseStatistics::*member) {
		const PhaseStatistics &s = stats[to_underlying(phase)];
		return s.*member / s.months;
	};
	for (int64_t PhaseStatistics::*member : {&PhaseStatistics::price_earnings, &PhaseStatistics::demand}) {
		for (ClimatePhase phase : {ClimatePhase::Recovery, ClimatePhase::Expansion, ClimatePhase::Recession}) {
			CHECK(average(ClimatePhase::Boom, member) > average(phase, member));
			CHECK(average(ClimatePhase::Depression, member) < average(phase, member));
		}
	}
	CHECK(average(ClimatePhase::Boom, &PhaseStatistics::base_rate) > average(ClimatePhase::Expansion, &PhaseStatistics::base_rate));
	CHECK(average(ClimatePhase::Expansion, &PhaseStatistics::base_rate) > average(ClimatePhase::Recovery, &PhaseStatistics::base_rate));
	CHECK(average(ClimatePhase::Depression, &PhaseStatistics::base_rate) < average(ClimatePhase::Recession, &PhaseStatistics::base_rate));

	/* Banks lend freely in a recovery and an expansion, tighten in the boom and are grudging in a recession and a depression. */
	for (ClimatePhase freely : {ClimatePhase::Recovery, ClimatePhase::Expansion}) {
		CHECK(average(freely, &PhaseStatistics::credit_appetite) > average(ClimatePhase::Boom, &PhaseStatistics::credit_appetite));
		CHECK(average(freely, &PhaseStatistics::credit_appetite) > BASIS_POINTS_PER_UNIT);
	}
	for (ClimatePhase grudging : {ClimatePhase::Recession, ClimatePhase::Depression}) {
		CHECK(average(ClimatePhase::Boom, &PhaseStatistics::credit_appetite) > average(grudging, &PhaseStatistics::credit_appetite));
		CHECK(average(grudging, &PhaseStatistics::credit_appetite) < BASIS_POINTS_PER_UNIT);
	}

	/* Over the whole cycle demand averages close to normal. */
	const int64_t demand_average = demand_sum / LONG_RUN_MONTHS;
	CHECK(demand_average >= 9'700);
	CHECK(demand_average <= 10'300);

	/* The base rate lags the cycle: in every complete cycle it peaks late in the boom. */
	int cycles = 0;
	size_t cycle_start = 0;
	for (size_t i = 1; i < run.size(); i++) {
		if (run[i].phase != ClimatePhase::Recovery || run[i - 1].phase == ClimatePhase::Recovery) continue;
		size_t peak = cycle_start;
		for (size_t j = cycle_start; j < i; j++) {
			if (run[j].base_rate > run[peak].base_rate) peak = j;
		}
		INFO("cycle starting at month " << cycle_start << ", peak at month " << peak);
		CHECK(run[peak].phase == ClimatePhase::Boom);
		CHECK(run[peak].months_in_phase * 2 >= run[peak].phase_length);
		cycles++;
		cycle_start = i;
	}
	CHECK(cycles >= 15);
}

TEST_CASE("Climate - upstream recession only in a depression with recessions enabled", "[corporate]")
{
	for (ClimatePhase phase = ClimatePhase::Recovery; phase != ClimatePhase::End; phase = static_cast<ClimatePhase>(to_underlying(phase) + 1)) {
		CHECK_FALSE(HasClimateProductionSlump(phase, false));
		CHECK(HasClimateProductionSlump(phase, true) == (phase == ClimatePhase::Depression));
	}
}

TEST_CASE("Climate - derived from upstream and sanitised", "[corporate]")
{
	/* Not in a recession: normal times. */
	const ClimateState calm = MakeClimateStateFromUpstream(false, 0);
	CHECK(calm.phase == CLIMATE_CALM_PHASE);
	CHECK(IsValidClimateState(calm));

	/* In a recession: a depression ending when upstream's recession would have ended. */
	const uint16_t length = GetClimatePhaseBalance(ClimatePhase::Depression).min_months;
	for (int months_left : {-5, 0, 1, 5, 12, 100}) {
		const ClimateState slump = MakeClimateStateFromUpstream(true, months_left);
		CHECK(slump.phase == ClimatePhase::Depression);
		CHECK(IsValidClimateState(slump));
		CHECK(slump.phase_length - slump.months_in_phase == std::clamp<int>(months_left, 1, length));
	}

	/* A valid state is kept; an invalid one is brought within the rules. */
	const ClimateState start = MakeNewGameClimateState(99);
	CHECK(SanitiseClimateState(start) == start);
	const ClimateState broken{ClimatePhase::Boom, 70, 0, BasisPoints{13}, BasisPoints{0}, BasisPoints{99'999}, BasisPoints{-5}};
	const ClimateState fixed = SanitiseClimateState(broken);
	CHECK(IsValidClimateState(fixed));
	CHECK(fixed.phase == ClimatePhase::Boom);
	CHECK(fixed.base_rate == CLIMATE_BASE_RATE_MIN);
	CHECK(fixed.price_earnings == CLIMATE_PRICE_EARNINGS_RULES.min);
	CHECK(fixed.demand == CLIMATE_DEMAND_RULES.max);
	CHECK(fixed.credit_appetite == CLIMATE_CREDIT_APPETITE_RULES.min);
	CHECK(SanitiseClimateState(ClimateState{ClimatePhase::End, 0, 1, BasisPoints{500}, BasisPoints{100'000}, BasisPoints{10'000}, BasisPoints{10'000}}) == CLIMATE_NEUTRAL_STATE);
}

/** Saves and restores the game state the climate's lifecycle callbacks touch. */
struct ClimateGameStateBackup {
	ClimateState climate = _climate; ///< The climate.
	int16_t fluct = _economy.fluct; ///< Upstream's recession counter.
	CorporateSaveVersion version = _corporate_sl_version; ///< Corporate save version of the "loaded" game.
	bool enabled = _settings_game.corporate.enabled; ///< Master switch of the corporate layer.
	bool business_cycle = _settings_game.corporate.business_cycle; ///< Business cycle setting.
	bool recessions = _settings_game.difficulty.economy; ///< Upstream's "Recessions" setting.

	/** Restore everything. */
	~ClimateGameStateBackup()
	{
		_climate = this->climate;
		_economy.fluct = this->fluct;
		_corporate_sl_version = this->version;
		_settings_game.corporate.enabled = this->enabled;
		_settings_game.corporate.business_cycle = this->business_cycle;
		_settings_game.difficulty.economy = this->recessions;
	}
};

TEST_CASE("Climate - frozen and neutral while the business cycle is off", "[corporate]")
{
	ClimateGameStateBackup backup;
	_settings_game.difficulty.economy = true;
	const ClimateState moving = MakeSettledClimateState(ClimatePhase::Boom, 0, 1);

	for (auto [enabled, business_cycle] : {std::pair{true, false}, std::pair{false, true}, std::pair{false, false}}) {
		_settings_game.corporate.enabled = enabled;
		_settings_game.corporate.business_cycle = business_cycle;
		CHECK_FALSE(IsBusinessCycleSimulated());
		CHECK_FALSE(CorporateOwnsEconomyFluctuations());

		_climate = moving;
		_economy.fluct = 0;
		_climate_subsystem.economy_month();
		CHECK(_climate == moving);
		CHECK(_economy.fluct == 0);

		CHECK(GetClimatePhase() == CLIMATE_NEUTRAL_STATE.phase);
		CHECK(GetMonthsInClimatePhase() == CLIMATE_NEUTRAL_STATE.months_in_phase);
		CHECK(GetBaseInterestRate() == CLIMATE_NEUTRAL_STATE.base_rate);
		CHECK(GetMarketPriceEarningsMultiple() == CLIMATE_NEUTRAL_STATE.price_earnings);
		CHECK(GetDemandFactor() == BASIS_POINTS_FULL);
		CHECK(GetCreditAppetite() == BASIS_POINTS_FULL);
	}
}

TEST_CASE("Climate - owns upstream's recession while simulated", "[corporate]")
{
	ClimateGameStateBackup backup;
	_settings_game.corporate.enabled = true;
	_settings_game.corporate.business_cycle = true;
	CHECK(IsBusinessCycleSimulated());
	CHECK(CorporateOwnsEconomyFluctuations());

	for (bool recessions : {true, false}) {
		_settings_game.difficulty.economy = recessions;

		/* The last month of a recession: the depression begins next month. */
		_climate = MakeSettledClimateState(ClimatePhase::Recession, 0, 1);
		_economy.fluct = 100;
		_climate_subsystem.economy_month();
		CHECK(GetClimatePhase() == ClimatePhase::Depression);
		CHECK(GetMonthsInClimatePhase() == 0);
		CHECK(EconomyIsInRecession() == recessions);

		/* Within the depression upstream's recession holds; it ends with the depression. */
		_climate.phase_length = 3;
		_climate_subsystem.economy_month();
		CHECK(GetMonthsInClimatePhase() == 1);
		CHECK(EconomyIsInRecession() == recessions);
		_climate_subsystem.economy_month();
		_climate_subsystem.economy_month();
		CHECK(GetClimatePhase() == ClimatePhase::Recovery);
		CHECK_FALSE(EconomyIsInRecession());
	}

	/* The queries return the simulated climate. */
	CHECK(GetBaseInterestRate() == _climate.base_rate);
	CHECK(GetMarketPriceEarningsMultiple() == _climate.price_earnings);
	CHECK(GetDemandFactor() == _climate.demand);
	CHECK(GetCreditAppetite() == _climate.credit_appetite);
}

TEST_CASE("Climate - savegames without climate data", "[corporate]")
{
	ClimateGameStateBackup backup;
	_settings_game.corporate.enabled = true;
	_settings_game.corporate.business_cycle = true;
	_settings_game.difficulty.economy = true;

	/* A stock savegame and an M0 fork savegame have no climate chunk. */
	for (CorporateSaveVersion version : {CSV_NONE, CSV_FOUNDATION}) {
		_corporate_sl_version = version;

		/* In upstream's recession, 8 months before upstream would end it. */
		_climate = CLIMATE_NEUTRAL_STATE;
		_economy.fluct = -4;
		_climate_subsystem.after_load();
		CHECK(GetClimatePhase() == ClimatePhase::Depression);
		CHECK(_climate.phase_length - _climate.months_in_phase == 8);
		CHECK(EconomyIsInRecession());

		/* Not in a recession. */
		_economy.fluct = 100;
		_climate_subsystem.after_load();
		CHECK(GetClimatePhase() == CLIMATE_CALM_PHASE);
		CHECK_FALSE(EconomyIsInRecession());
	}

	/* A savegame with climate data keeps it, and upstream's recession counter as saved: here the
	 * "Recessions" setting was switched on during a depression, and the recession starts with the next
	 * month, as in the game that was saved (a joining network client must not differ from the server). */
	_corporate_sl_version = CSV_CLIMATE;
	const ClimateState loaded = MakeSettledClimateState(ClimatePhase::Depression, 2, 14);
	_climate = loaded;
	_economy.fluct = 100;
	_climate_subsystem.after_load();
	CHECK(_climate == loaded);
	CHECK(_economy.fluct == 100);
	CHECK_FALSE(EconomyIsInRecession());
	_climate_subsystem.economy_month();
	CHECK(EconomyIsInRecession());

	/* A savegame from before the credit appetite starts it at the target of its phase. */
	_corporate_sl_version = CSV_MARKET_SENTIMENT;
	_climate = MakeSettledClimateState(ClimatePhase::Boom, 3, 20);
	_climate.credit_appetite = BASIS_POINTS_NONE;
	_climate_subsystem.after_load();
	CHECK(_climate.credit_appetite == GetClimatePhaseBalance(ClimatePhase::Boom).credit_appetite);
	CHECK(IsValidClimateState(_climate));
}
