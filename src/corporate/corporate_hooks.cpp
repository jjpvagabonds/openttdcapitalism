/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file corporate_hooks.cpp Dispatch of upstream lifecycle events and economy timers to the corporate subsystems. */

#include "../stdafx.h"
#include "bank_base.h"
#include "climate_base.h"
#include "climate_func.h"
#include "corporate_gui.h"
#include "corporate_hooks.h"
#include "corporate_save_version.h"
#include "corporate_subsystem.h"
#include "debt_base.h"
#include "finance_director_base.h"
#include "insolvency_base.h"
#include "ledger_base.h"
#include "stock_base.h"
#include "stock_func.h"
#include "tender_base.h"

#include "../company_base.h"
#include "../debug.h"
#include "../network/network.h"
#include "../openttd.h"
#include "../settings_type.h"
#include "../strings_func.h"
#include "../timer/timer.h"
#include "../timer/timer_game_economy.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Every corporate subsystem, in dependency order: a subsystem may rely on the subsystems listed
 * before it. Lifecycle and periodic callbacks run in this order, removal callbacks in reverse.
 * To add a subsystem, define its #CorporateSubsystem and insert it here.
 */
static const CorporateSubsystem *const _corporate_subsystems[] = {
	&_ledger_subsystem,
	&_climate_subsystem,
	&_stock_subsystem,
	&_bank_subsystem,
	&_debt_subsystem,
	&_insolvency_subsystem,
	&_tender_subsystem,
	&_finance_director_subsystem,
};

/**
 * Run a callback without parameters of every subsystem that has one, in dependency order.
 * @param callback The callback to run.
 */
static void DispatchToSubsystems(CorporateSubsystem::Callback CorporateSubsystem::*callback)
{
	for (const CorporateSubsystem *subsystem : _corporate_subsystems) {
		if (subsystem->*callback == nullptr) continue;
		Debug(corporate, 6, "Dispatching to {}", subsystem->name);
		(subsystem->*callback)();
	}
}

void CorporateOnInitializeGame()
{
	_corporate_sl_version = CSV_NONE;
	DispatchToSubsystems(&CorporateSubsystem::reset);
}

void CorporateOnNewGame()
{
	DispatchToSubsystems(&CorporateSubsystem::new_game);
}

bool CorporateOwnsEconomyFluctuations()
{
	return IsBusinessCycleSimulated();
}

void CorporateOnCompanyCreated(CompanyID company)
{
	Debug(corporate, 1, "Company {} founded", company);
	InvalidateStockVehicleValues();
	for (const CorporateSubsystem *subsystem : _corporate_subsystems) {
		if (subsystem->company_created != nullptr) subsystem->company_created(company);
	}
}

void CorporateOnCompanyMerged(CompanyID absorbed, CompanyID acquirer)
{
	Debug(corporate, 1, "Company {} merges into company {}", absorbed, acquirer);
	/* The absorbed company's vehicles change owner after this hook; the removed hook follows the transfer. */
	InvalidateStockVehicleValues();
	/* Every subsystem's state is intact while the price of a purchase outside the exchange is paid out. */
	if (IsStockCompanyRegistered(absorbed)) {
		for (const CorporateSubsystem *subsystem : _corporate_subsystems) {
			if (subsystem->company_acquiring != nullptr) subsystem->company_acquiring(absorbed, acquirer);
		}
	}
	for (const CorporateSubsystem *subsystem : _corporate_subsystems) {
		if (subsystem->company_merged != nullptr) subsystem->company_merged(absorbed, acquirer);
	}
}

void CorporateOnCompanyRemoved(CompanyID company)
{
	Debug(corporate, 1, "Company {} removed", company);
	/* Its vehicles were transferred or deleted just before. */
	InvalidateStockVehicleValues();
	for (auto it = std::rbegin(_corporate_subsystems); it != std::rend(_corporate_subsystems); ++it) {
		if ((*it)->company_removed != nullptr) (*it)->company_removed(company);
	}
}

void CorporateOnCompanyDissolving(CompanyID company)
{
	Debug(corporate, 1, "Company {} is wound up", company);
	InvalidateStockVehicleValues();
	for (const CorporateSubsystem *subsystem : _corporate_subsystems) {
		if (subsystem->company_dissolving != nullptr) subsystem->company_dissolving(company);
	}
}

bool CorporateOwnsBankruptcy()
{
	return IsBankingEnabled();
}

StringID CorporateGetCompanyPurchaseRefusal(CompanyID buyer)
{
	return GetCompanyPurchaseRefusal(buyer);
}

StringID CorporateGetGiveMoneyRefusal(CompanyID company, Money amount)
{
	return GetGiveMoneyRefusal(company, amount);
}

Money CorporateGetReservedMoney(CompanyID company)
{
	if (!_settings_game.corporate.enabled) return 0;
	return GetTenderEscrow(company);
}

void CorporateOnAfterLoad()
{
	Debug(corporate, 1, "After load: corporate save version {} (this build writes {})", to_underlying(_corporate_sl_version), to_underlying(CSV_CURRENT));
	DispatchToSubsystems(&CorporateSubsystem::after_load);
}

Money CorporateGetFinancialAssetsValue(CompanyID company)
{
	return GetStockHoldingsMarketValue(company) + GetCompanyLoanReceivablesValue(company);
}

Money CorporateGetDebtBesidesLoan(CompanyID company)
{
	return GetCompanyDebtBesidesLoan(company);
}

bool CorporateOwnsLoanInterest()
{
	return IsBankingEnabled();
}

std::string CorporateGetLoanInterestRateText(CompanyID company)
{
	return GetString(STR_BANK_FINANCES_INTEREST_RATE, GetBankRateCharged(company, Lender::CrownSavings).base(), 2);
}

bool CorporateHasBalanceSheet()
{
	return _settings_game.corporate.enabled;
}

void CorporateShowBalanceSheet(CompanyID company)
{
	if (CorporateHasBalanceSheet()) ShowBalanceSheetWindow(company);
}

void CorporateOnLoanChanged(CompanyID company, Money change)
{
	if (!Company::IsValidID(company)) return;
	if (change > 0) ReviewCrownBorrowing(company);
	InvalidateCompanyCreditWindows(company);
}

bool CorporateBlocksHostileTakeover()
{
	return IsStockExchangeEnabled();
}

void CorporateRegisterConsoleCommands()
{
	RegisterStockConsoleCommands();
	RegisterBankConsoleCommands();
	RegisterDebtConsoleCommands();
	RegisterInsolvencyConsoleCommands();
	RegisterTenderConsoleCommands();
	RegisterCorporateGuiConsoleCommands();
}

/** Offset basis of the 64 bit FNV-1a hash. */
static constexpr uint64_t FNV_OFFSET_BASIS = 0xCBF2'9CE4'8422'2325;
/** Prime of the 64 bit FNV-1a hash. */
static constexpr uint64_t FNV_PRIME = 0x0000'0100'0000'01B3;
/** What ends a line of the state description in its hash (a line feed). */
static constexpr uint64_t LINE_END = 0x0A;

/**
 * Describe the whole game state of the corporate layer as text, one line per entity: what every
 * subsystem saves (CorporateSubsystem::dump), and every company's money, loan and maximum loan, which
 * the layer moves (the insolvency court sets the maximum loan). Two games are in the same corporate state when their descriptions are equal.
 * @param lines The lines to append to.
 */
static void DescribeCorporateState(std::vector<std::string> &lines)
{
	for (const CorporateSubsystem *subsystem : _corporate_subsystems) {
		if (subsystem->dump != nullptr) subsystem->dump(lines);
	}
	/* The court also drives upstream's sale of a company in liquidation (its price, whom it asked, the timeout). */
	for (const Company *c : Company::Iterate()) {
		lines.push_back(fmt::format("Company {}: money {}, loan {}, max loan {}, bankruptcy {} value {} asked {} timeout {}", c->index, c->money, c->current_loan, c->max_loan,
				c->months_of_bankruptcy, c->bankrupt_value, c->bankrupt_asked.base(), c->bankrupt_timeout));
	}
}

/**
 * Hash a description of the corporate state (64 bit FNV-1a), for a short line to compare.
 * @param lines The description.
 * @return The hash.
 */
static uint64_t HashCorporateState(const std::vector<std::string> &lines)
{
	uint64_t hash = FNV_OFFSET_BASIS;
	for (const std::string &line : lines) {
		for (const char c : line) hash = (hash ^ static_cast<uint8_t>(c)) * FNV_PRIME;
		/* The end of a line counts, so lines cannot trade characters. */
		hash = (hash ^ LINE_END) * FNV_PRIME;
	}
	return hash;
}

/**
 * Write a digest of the corporate state into the desync log (commands-out.log, debug level desync
 * 1 or more, see docs/debugging_desyncs.md) on the first tick of every economy day, after the whole
 * tick's game logic. The server and every client write it; a client in step with the server writes
 * the same digest for every day both played. Upstream's own check compares only the random
 * generator, which the corporate layer's commands and directors may leave untouched while their
 * results differ. At desync level 2 the full description follows on the first day of each month,
 * to find what differs. The lines start with "msg:", which the replay of a desync log skips.
 */
static void LogCorporateStateDigest()
{
	if (_debug_desync_level < 1 || _game_mode != GM_NORMAL || TimerGameEconomy::date_fract != 0) return;
	/* Once per day of this process, in case the same day is entered again (a load). */
	static TimerGameEconomy::Date last_logged{};
	if (last_logged == TimerGameEconomy::date) return;
	last_logged = TimerGameEconomy::date;

	std::vector<std::string> lines;
	DescribeCorporateState(lines);
	Debug(desync, 1, "msg: {:08x}; {:02x}; corporate state {:016x}", TimerGameEconomy::date, TimerGameEconomy::date_fract, HashCorporateState(lines));
	if (_debug_desync_level < 2 || TimerGameEconomy::ConvertDateToYMD(TimerGameEconomy::date).day != 1) return;
	for (const std::string &line : lines) Debug(desync, 2, "msg: {:08x}; {:02x}; corporate {}", TimerGameEconomy::date, TimerGameEconomy::date_fract, line);
}

void CorporateOnStateGameLoopEnd()
{
	SyncCurrentCompanyAfterTakeover();
	LogCorporateStateDigest();
}

bool CorporateKeepsLocalPlayerSpectator()
{
	return !_networking && IsLocalFounderRetired();
}

/**
 * Run a periodic callback of every subsystem, unless the corporate layer is disabled.
 * @param callback The periodic callback to run.
 * @param period Name of the period, for debug output.
 */
static void DispatchPeriodic(CorporateSubsystem::Callback CorporateSubsystem::*callback, std::string_view period)
{
	if (!_settings_game.corporate.enabled) return;
	Debug(corporate, 5, "Economy {}", period);
	/* Level 3 times the work (wall-clock time in the log only, never in the game state). */
	const bool timed = _debug_corporate_level >= 3;
	const auto started = timed ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
	{
		/* One walk over the vehicles serves the whole period's work. */
		const StockVehicleValueScope vehicle_values;
		DispatchToSubsystems(callback);
	}
	if (timed) Debug(corporate, 3, "Economy {} took {} us", period, std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - started).count());
}

/*
 * The periodic entry points. TimerGame::Priority::CORPORATE is the last priority, so within one
 * trigger these run after every upstream economy timer; across triggers the timer manager runs all
 * DAY timers, then all MONTH timers, then QUARTER, then YEAR. Hence the economy_quarter callbacks
 * run after CompaniesGenStatistics() (an upstream MONTH timer) has moved cur_economy into
 * old_economy[0], and economy_year runs after yearly_expenses has been shifted.
 */

/** Daily corporate work. */
static const IntervalTimer<TimerGameEconomy> _corporate_economy_daily({TimerGameEconomy::DAY, TimerGameEconomy::Priority::CORPORATE}, [](auto) {
	DispatchPeriodic(&CorporateSubsystem::economy_day, "day");
});

/** Monthly corporate work. */
static const IntervalTimer<TimerGameEconomy> _corporate_economy_monthly({TimerGameEconomy::MONTH, TimerGameEconomy::Priority::CORPORATE}, [](auto) {
	DispatchPeriodic(&CorporateSubsystem::economy_month, "month");
});

/** Quarterly corporate work. */
static const IntervalTimer<TimerGameEconomy> _corporate_economy_quarterly({TimerGameEconomy::QUARTER, TimerGameEconomy::Priority::CORPORATE}, [](auto) {
	DispatchPeriodic(&CorporateSubsystem::economy_quarter, "quarter");
});

/** Yearly corporate work. */
static const IntervalTimer<TimerGameEconomy> _corporate_economy_yearly({TimerGameEconomy::YEAR, TimerGameEconomy::Priority::CORPORATE}, [](auto) {
	DispatchPeriodic(&CorporateSubsystem::economy_year, "year");
});
