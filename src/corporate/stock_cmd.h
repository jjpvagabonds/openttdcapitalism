/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file stock_cmd.h Commands of the stock exchange.
 *
 * Three commands cover every player action, multiplexed by an action enum: capital actions of a
 * company on its own shares, trades in other companies' shares, and control actions (merger;
 * tender offers later). The matching Quote...() queries in stock_func.h predict each result.
 */

#ifndef STOCK_CMD_H
#define STOCK_CMD_H

#include "../command_type.h"
#include "stock_type.h"

CommandCost CmdStockCapital(DoCommandFlags flags, StockCapitalAction action, int64_t amount);
CommandCost CmdStockTrade(DoCommandFlags flags, StockTradeAction action, CompanyID issuer, ShareCount shares);
CommandCost CmdStockControl(DoCommandFlags flags, StockControlAction action, CompanyID target);

DEF_CMD_TRAIT(CMD_STOCK_CAPITAL, CmdStockCapital, CommandFlags{}, CommandType::MoneyManagement)
DEF_CMD_TRAIT(CMD_STOCK_TRADE,   CmdStockTrade,   CommandFlags{}, CommandType::MoneyManagement)
DEF_CMD_TRAIT(CMD_STOCK_CONTROL, CmdStockControl, CommandFlags{}, CommandType::MoneyManagement)

#endif /* STOCK_CMD_H */
