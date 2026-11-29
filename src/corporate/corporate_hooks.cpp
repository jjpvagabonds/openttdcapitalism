/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file corporate_hooks.cpp Dispatch of upstream lifecycle events and economy timers to the corporate subsystems. */

#include "../stdafx.h"
#include "climate_base.h"
#include "climate_func.h"
#include "corporate_gui.h"
#include "corporate_hooks.h"
#include "corporate_save_version.h"
#include "corporate_subsystem.h"
#include "finance_director_base.h"
#include "ledger_base.h"
#include "stock_base.h"
#include "stock_func.h"

#include "../debug.h"
#include "../network/network.h"
#include "../settings_type.h"
#include "../timer/timer.h"
#include "../timer/timer_game_economy.h"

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
	for (const CorporateSubsystem *subsystem : _corporate_subsystems) {
		if (subsystem->company_created != nullptr) subsystem->company_created(company);
	}
}

void CorporateOnCompanyMerged(CompanyID absorbed, CompanyID acquirer)
{
	Debug(corporate, 1, "Company {} merges into company {}", absorbed, acquirer);
	for (const CorporateSubsystem *subsystem : _corporate_subsystems) {
		if (subsystem->company_merged != nullptr) subsystem->company_merged(absorbed, acquirer);
	}
}

void CorporateOnCompanyRemoved(CompanyID company)
{
	Debug(corporate, 1, "Company {} removed", company);
	for (auto it = std::rbegin(_corporate_subsystems); it != std::rend(_corporate_subsystems); ++it) {
		if ((*it)->company_removed != nullptr) (*it)->company_removed(company);
	}
}

void CorporateOnAfterLoad()
{
	Debug(corporate, 1, "After load: corporate save version {} (this build writes {})", to_underlying(_corporate_sl_version), to_underlying(CSV_CURRENT));
	DispatchToSubsystems(&CorporateSubsystem::after_load);
}

Money CorporateGetShareholdingsValue(CompanyID company)
{
	return GetStockHoldingsMarketValue(company);
}

bool CorporateBlocksHostileTakeover()
{
	return IsStockExchangeEnabled();
}

void CorporateRegisterConsoleCommands()
{
	RegisterStockConsoleCommands();
	RegisterCorporateGuiConsoleCommands();
}

void CorporateOnStateGameLoopEnd()
{
	SyncCurrentCompanyAfterTakeover();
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
	DispatchToSubsystems(callback);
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
