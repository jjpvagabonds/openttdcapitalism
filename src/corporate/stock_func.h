/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file stock_func.h Queries of the stock exchange, for the GUI, the finance director and other systems.
 *
 * Everything a window or an AI needs to know is answered here; nobody has to re-derive a rule.
 * The Quote...() functions run exactly the checks and pricing of the commands (#CMD_STOCK_CAPITAL,
 * #CMD_STOCK_TRADE, #CMD_STOCK_CONTROL), so a quote that is allowed now is executed with the same
 * terms when the command is posted in the same tick. The Preview...() functions add what the action
 * would leave behind (stakes, fortunes, inherited debts), from an execution on a copy of the market.
 * The ranges say which amounts are accepted now and, when none is, why. Quotes, ranges and previews
 * of capital actions and mergers value the company from the current game state, which walks all
 * vehicles: call them on demand (a click, an invalidation), not every frame. Trade quotes and the
 * other queries are cheap.
 *
 * While the stock exchange is switched off every action is refused with
 * StockRefusal::ExchangeDisabled, no company is listed and the founder's net worth is the fortune
 * plus the private value of the company (GetPrivateEquityValue()).
 */

#ifndef STOCK_FUNC_H
#define STOCK_FUNC_H

#include "stock_type.h"

bool IsStockExchangeEnabled();

/** Market data of one company. */
struct StockQuoteInfo {
	bool listed = false; ///< Whether the company is listed.
	SharePrice price{0}; ///< Market price; while unlisted the private value per share: the fair value with a discount on the earnings part (#STOCK_PRIVATE_COMPANY_DISCOUNT).
	SharePrice previous_close{0}; ///< Market price at the end of the previous day; equal to #price while unlisted.
	BasisPoints day_change{0}; ///< Change of the price since the previous close.
	SharePrice fair_value{0}; ///< The exchange's fair value per share.
	SharePrice book_value_per_share{0}; ///< Book value per share; zero for a negative book value.
	ShareCount total_shares{0}; ///< Shares outstanding.
	Money market_cap = 0; ///< total_shares * price: the market value, or the private value of an unlisted company.
	Money book_value = 0; ///< Book value of the last valuation; may be negative.
	Money annual_earnings = 0; ///< Trailing earnings of the last valuation.
	SharePrice earnings_per_share{0}; ///< Trailing annual earnings per share; may be negative.
	BasisPoints earnings_multiple{0}; ///< The multiple the fair value applies to the earnings: the market's, adjusted for the profit trend and the dividend record.
	BasisPoints price_earnings{0}; ///< Market cap / annual earnings (110'000 = 11x); zero without positive earnings.
	SharePrice dividend_per_share{0}; ///< Declared dividend per share per quarter.
	BasisPoints dividend_yield{0}; ///< Annualised dividend / price.
	DividendRecord dividend_record{}; ///< Record of paying dividends.
};

/** Who holds a company's shares. */
struct StockShareholders {
	ShareCount total{0}; ///< Shares outstanding.
	ShareCount founder{0}; ///< Shares of the founder.
	ShareCount public_float{0}; ///< Shares held by the public.
	std::array<ShareCount, MAX_COMPANIES> companies{}; ///< Shares held by each other company, indexed by CompanyID::base().
};

/** One holding of a company in another company. */
struct StockPosition {
	CompanyID issuer = CompanyID::Invalid(); ///< The company whose shares are held.
	ShareCount shares{0}; ///< Shares held.
	BasisPoints stake{0}; ///< Share of the issuer's total shares.
	StakeLevel level = StakeLevel::None; ///< Threshold level of the stake.
	Money market_value = 0; ///< Value at the market price.
};

StockQuoteInfo GetStockQuote(CompanyID company);
StockShareholders GetStockShareholders(CompanyID issuer);
std::vector<StockPosition> GetStockPortfolio(CompanyID holder);
StakeLevel GetStockStakeLevel(CompanyID holder, CompanyID issuer);
std::span<const SharePrice> GetStockPriceHistory(CompanyID company, StockHistoryPeriod period);
size_t GetStockPriceHistoryCapacity(StockHistoryPeriod period);

BasisPoints GetStockStakeShare(ShareCount shares, ShareCount total_shares);
BasisPoints GetStockStakeThreshold(StakeLevel level);

StockQuote QuoteStockCapitalAction(CompanyID company, StockCapitalAction action, int64_t amount);
StockRange GetStockCapitalActionRange(CompanyID company, StockCapitalAction action);
StockOrderPreview PreviewStockCapitalAction(CompanyID company, StockCapitalAction action, int64_t amount);
StockQuote QuoteStockTrade(CompanyID trader, StockTradeAction action, CompanyID issuer, ShareCount shares);
StockRange GetStockTradeRange(CompanyID trader, StockTradeAction action, CompanyID issuer);
StockOrderPreview PreviewStockTrade(CompanyID trader, StockTradeAction action, CompanyID issuer, ShareCount shares);
StockQuote QuoteStockMerger(CompanyID acquirer, CompanyID target);
StockOrderPreview PreviewStockMerger(CompanyID acquirer, CompanyID target);
StringID GetStockRefusalMessage(StockRefusal refusal);
std::string GetStockRefusalReason(StockRefusal refusal);
std::string_view GetStockRefusalName(StockRefusal refusal);

Money GetFounderFortune(CompanyID company);
Money GetFounderNetWorth(CompanyID company);
Money GetFounderStakeValue(CompanyID company);
Money GetStockHoldingsMarketValue(CompanyID holder);
std::span<const RetiredFounder> GetRetiredFounders();
std::string GetRetiredFounderName(const RetiredFounder &founder);
std::string GetRetiredCompanyName(const RetiredFounder &founder);

int64_t GetSharePriceInLocalHundredths(SharePrice price);
SharePrice GetSharePriceFromLocalHundredths(int64_t hundredths);
std::string GetStockPriceString(SharePrice price);

#endif /* STOCK_FUNC_H */
