/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file stock_cmd.cpp Commands of the stock exchange.
 *
 * Every command validates through the same quote a GUI or AI sees (stock_func.h) and changes
 * state only when executing. Money moves through the ledger inside the execution, so the commands
 * return a zero cost: returning the cost would make the command framework take it a second time.
 * Affordability is part of the quote, which checks the cash the company may spend.
 */

#include "../stdafx.h"
#include "stock_base.h"
#include "stock_cmd.h"
#include "stock_func.h"

#include "../command_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Turn a refused quote into the command's error.
 * @param quote The refused quote.
 * @return The error, with the missing amount when cash is short.
 */
static CommandCost MakeStockError(const StockQuote &quote)
{
	if (quote.refusal == StockRefusal::NotEnoughCash) return CommandCostWithParam(STR_ERROR_NOT_ENOUGH_CASH_REQUIRES_CURRENCY, -quote.cash);
	return CommandCost(GetStockRefusalMessage(quote.refusal));
}

/**
 * A capital action of the current company on its own shares: IPO, follow-on issue, buyback,
 * founder capital injection, or setting the quarterly dividend.
 * @param flags Type of operation.
 * @param action The action.
 * @param amount Shares (IPO, issue, buyback), money (injection) or #SharePrice units per share (dividend).
 * @return The cost of this operation (always zero; money moves through the ledger) or an error.
 */
CommandCost CmdStockCapital(DoCommandFlags flags, StockCapitalAction action, int64_t amount)
{
	const StockQuote quote = QuoteStockCapitalAction(_current_company, action, amount, StockQueryBasis::Now);
	if (!quote.IsAllowed()) return MakeStockError(quote);

	if (flags.Test(DoCommandFlag::Execute)) ExecuteStockCapitalAction(_current_company, action, amount);
	return CommandCost(EXPENSES_OTHER);
}

/**
 * A trade of the current company in another company's shares, against the public float.
 * @param flags Type of operation.
 * @param action Buy or sell.
 * @param issuer The company whose shares are traded.
 * @param shares Number of shares.
 * @return The cost of this operation (always zero; money moves through the ledger) or an error.
 */
CommandCost CmdStockTrade(DoCommandFlags flags, StockTradeAction action, CompanyID issuer, ShareCount shares)
{
	const StockQuote quote = QuoteStockTrade(_current_company, action, issuer, shares);
	if (!quote.IsAllowed()) return MakeStockError(quote);

	if (flags.Test(DoCommandFlag::Execute)) ExecuteStockTrade(_current_company, action, issuer, shares);
	return CommandCost(EXPENSES_OTHER);
}

/**
 * An action of the current company aimed at control of another company. Only the merger exists yet:
 * with more than half of the target's shares, the current company buys out every other
 * shareholder and absorbs the target with its assets and debts.
 * @param flags Type of operation.
 * @param action The action.
 * @param target The other company.
 * @return The cost of this operation (always zero; money moves through the ledger) or an error.
 */
CommandCost CmdStockControl(DoCommandFlags flags, StockControlAction action, CompanyID target)
{
	if (action != StockControlAction::Merge) return CommandCost(GetStockRefusalMessage(StockRefusal::InvalidAction));

	const StockQuote quote = QuoteStockMerger(_current_company, target, StockQueryBasis::Now);
	if (!quote.IsAllowed()) return MakeStockError(quote);

	if (flags.Test(DoCommandFlag::Execute)) ExecuteStockMerger(_current_company, target);
	return CommandCost(EXPENSES_OTHER);
}
