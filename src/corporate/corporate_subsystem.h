/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_subsystem.h Lifecycle interface implemented by every corporate subsystem.
 *
 * A subsystem (ledger, climate, stock exchange, banking, ...) defines one constant
 * #CorporateSubsystem with the callbacks it needs and is listed once in the ordered table in
 * corporate_hooks.cpp. The hooks called by upstream code dispatch to these callbacks; no
 * subsystem is ever called directly from upstream code.
 */

#ifndef CORPORATE_SUBSYSTEM_H
#define CORPORATE_SUBSYSTEM_H

#include "../company_type.h"

/**
 * Lifecycle callbacks of one corporate subsystem. Callbacks a subsystem does not need are nullptr;
 * define instances with designated initialisers so that every callback in use is named.
 *
 * Dispatch order is the order of the subsystem table in corporate_hooks.cpp, which lists
 * subsystems so that each one only depends on those before it. Removal callbacks run in reverse
 * order, so a subsystem can still use the subsystems it depends on while it tears down.
 *
 * The periodic callbacks run from the game loop (so they may use Random()) and are skipped
 * entirely while the corporate layer is disabled. The economy_* callbacks of one day run in this
 * order, each after all upstream economy timers of the same period:
 * day, then month, then quarter, then year.
 */
struct CorporateSubsystem {
	/** Callback without parameters. */
	using Callback = void (*)();
	/** Callback about a single company. */
	using CompanyCallback = void (*)(CompanyID company);
	/** Callback about a company merging into another one. */
	using MergeCallback = void (*)(CompanyID absorbed, CompanyID acquirer);
	/** Callback describing the subsystem's game state, one line per entity. */
	using DumpCallback = void (*)(std::vector<std::string> &lines);

	const char *name = nullptr; ///< Name of the subsystem, for debug output.

	/** Drop all state. Runs before every new game and before a savegame is loaded. */
	Callback reset = nullptr;
	/**
	 * A new world has been generated (new game, scenario editor, title screen); runs after #reset,
	 * before any company exists. Draw random initial state here: the game RNG has been seeded from
	 * the generation seed and the map is complete, so draws are reproducible and leave the map of a
	 * seed as in stock OpenTTD. Not called when a savegame is loaded; #after_load is.
	 */
	Callback new_game = nullptr;
	/** A company has just been founded; create its state. */
	CompanyCallback company_created = nullptr;
	/**
	 * A company is about to be bought outside the stock exchange (upstream's sale of a bankrupt company,
	 * upstream's takeover): runs for every subsystem before any #company_merged callback, while every
	 * subsystem's state of both companies is intact (the insolvency court pays the price out to the
	 * creditors here). Not called for the stock exchange's merger, which settled everything itself.
	 */
	MergeCallback company_acquiring = nullptr;
	/**
	 * A company is about to be merged into another one. Both companies still exist with all their
	 * upstream state; #company_removed follows for the absorbed company.
	 */
	MergeCallback company_merged = nullptr;
	/** A company is being deleted (bankruptcy, removal, merger); drop its state. Runs in reverse order. */
	CompanyCallback company_removed = nullptr;
	/**
	 * A company is about to be deleted without a buyer (upstream's CCA_DELETE: a liquidation's end, a
	 * server's removal for inactivity or by hand; the scenario editor's reset), before upstream removes
	 * its property and while its cash is still real: wind up its estate here. #company_removed follows.
	 */
	CompanyCallback company_dissolving = nullptr;
	/**
	 * All savegame chunks are loaded. Create default state for whatever the savegame did not contain
	 * (stock savegames contain nothing), run fork-level migrations and rebuild caches.
	 */
	Callback after_load = nullptr;

	/** Economy day, after all upstream economy-day timers. */
	Callback economy_day = nullptr;
	/** First day of an economy month, after all upstream monthly timers (including company statistics). */
	Callback economy_month = nullptr;
	/**
	 * First day of an economy quarter, after all monthly timers. Upstream has already moved
	 * CompanyProperties::cur_economy into old_economy[0], so old_economy[0] is the quarter that just ended.
	 */
	Callback economy_quarter = nullptr;
	/** First day of an economy year, after all upstream yearly timers (yearly_expenses has been shifted). */
	Callback economy_year = nullptr;

	/**
	 * Describe every saved field of the subsystem's state as text, one line per entity, in a fixed
	 * order. Two games are in the same state when their descriptions are equal: the after-load dumps
	 * (debug level 2), the determinism check and the network desync digest compare them.
	 */
	DumpCallback dump = nullptr;
};

#endif /* CORPORATE_SUBSYSTEM_H */
