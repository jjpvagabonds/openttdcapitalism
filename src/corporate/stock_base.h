/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file stock_base.h State of the stock exchange and the shell around it.
 *
 * Only the stock exchange's own files (shell, commands, queries, console, savegame) use this
 * header; other systems use stock_func.h. The shell gathers inputs from the game into requests for
 * the model (stock_market.h) and applies the model's settlements: company cash flows through the
 * ledger, threshold crossings in the newspaper.
 */

#ifndef STOCK_BASE_H
#define STOCK_BASE_H

#include "corporate_subsystem.h"
#include "stock_market.h"

/** The stock exchange of the game. */
extern StockMarket _stock_market;

/** Lifecycle and periodic callbacks of the stock exchange. */
extern const CorporateSubsystem _stock_subsystem;

CompanyFundamentals GatherCompanyFundamentals(CompanyID company);
StockRefusal CheckStockActor(CompanyID company);

StockCapitalRequest MakeStockCapitalRequest(CompanyID company, StockCapitalAction action, int64_t amount);
StockTradeRequest MakeStockTradeRequest(CompanyID trader, StockTradeAction action, CompanyID issuer, ShareCount shares);
StockMergerRequest MakeStockMergerRequest(CompanyID acquirer, CompanyID target);

void ExecuteStockCapitalAction(CompanyID company, StockCapitalAction action, int64_t amount);
void ExecuteStockTrade(CompanyID trader, StockTradeAction action, CompanyID issuer, ShareCount shares);
void ExecuteStockMerger(CompanyID acquirer, CompanyID target);

std::string FormatSharePrice(SharePrice price);
std::string_view GetStockRefusalName(StockRefusal refusal);

void RegisterStockConsoleCommands();

#endif /* STOCK_BASE_H */
