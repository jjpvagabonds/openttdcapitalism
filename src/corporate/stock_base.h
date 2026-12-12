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
 * ledger, stakes in the newspaper (stock_news.cpp), and invalidates the stock exchange's windows.
 */

#ifndef STOCK_BASE_H
#define STOCK_BASE_H

#include "corporate_subsystem.h"
#include "stock_func.h"
#include "stock_market.h"

/** The stock exchange of the game. */
extern StockMarket _stock_market;

/** Lifecycle and periodic callbacks of the stock exchange. */
extern const CorporateSubsystem _stock_subsystem;

StockRefusal CheckStockActor(CompanyID company);

StockCapitalRequest MakeStockCapitalRequest(CompanyID company, StockCapitalAction action, int64_t amount, StockQueryBasis basis);
StockTradeRequest MakeStockTradeRequest(CompanyID trader, StockTradeAction action, CompanyID issuer, ShareCount shares);
StockMergerRequest MakeStockMergerRequest(CompanyID acquirer, CompanyID target, StockQueryBasis basis);

void ExecuteStockCapitalAction(CompanyID company, StockCapitalAction action, int64_t amount);
void ExecuteStockTrade(CompanyID trader, StockTradeAction action, CompanyID issuer, ShareCount shares);
void ExecuteStockMerger(CompanyID acquirer, CompanyID target);
StockQuote QuoteForcedStockSale(CompanyID seller, CompanyID issuer, ShareCount shares);
void ExecuteForcedStockSale(CompanyID seller, CompanyID issuer, ShareCount shares);
void ApplyCourtStockSettlement(const StockSettlement &settlement);
void RevalueStockCompanyNow(CompanyID company);
void MoveLocalPlayerToSpectators();
void SyncCurrentCompanyAfterTakeover();

bool IsLocalFounderRetired();
void SetLocalFounderRetired(bool retired);
bool IsLocalPlayerRetiredSpectator();

void RegisterStockConsoleCommands();

/* The newspaper (stock_news.cpp): local display, nothing of it is saved. */
void ResetStockNews();
void SeedStockNews();
void ForgetStockNewsOfCompany(CompanyID company);
void AnnounceStockStakes();
void AnnounceStockListing(CompanyID company, ShareCount shares, Money value);
void AdviseStockListing();
void AdviseMissedDividend(CompanyID company, Money total, SharePrice dividend, bool covered_by_profits, bool in_arrears);
void AnnounceLocalCompanyTakenOver(CompanyID acquirer, Money payout, Money net_worth);

/** Number of sample news items PostStockNewsSample() knows, for checking their layout. */
static constexpr uint STOCK_NEWS_SAMPLES = 6;
void PostStockNewsSample(uint sample, CompanyID rival);

#endif /* STOCK_BASE_H */
