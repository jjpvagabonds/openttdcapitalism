/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_settings_type.h Game settings of the corporate layer, reachable as _settings_game.corporate.
 *
 * The settings themselves (defaults, limits, strings, flags) are described in
 * src/table/settings/corporate_settings.ini; this struct only provides their storage.
 */

#ifndef CORPORATE_SETTINGS_TYPE_H
#define CORPORATE_SETTINGS_TYPE_H

/** Settings of the corporate layer. Stored in the savegame and in the [corporate] group of openttd.cfg. */
struct CorporateSettings {
	bool enabled; ///< Master switch of the corporate layer; when off, no fork periodic work runs. Only changeable before a game starts.
	bool business_cycle; ///< Whether the economic climate goes through the business cycle and decides when recessions happen; when off, the climate stays neutral and upstream's recessions are untouched. Only changeable before a game starts.
	bool stock_exchange; ///< Whether the stock exchange is open; when off, its commands fail, prices stand still and founders' net worth is their companies' private value. Only changeable before a game starts.
	bool banking; ///< Whether the banks run: variable rates, three banks, credit ratings, bonds, liens and auctions; when off, upstream's loan works as in stock OpenTTD and the other banks do not exist. Only changeable before a game starts.
	bool company_loans; ///< Whether companies may lend to each other (with banking on); when switched off during a game, no loan is offered, asked for or accepted, and loans already made run to maturity.
	bool finance_director; ///< Whether a built-in finance director runs the corporate finances of every AI company; when off, AI companies never act on the stock exchange.
	uint8_t ai_finance_aggression; ///< How readily finance directors raid other companies (a #DirectorAggression).
};

#endif /* CORPORATE_SETTINGS_TYPE_H */
