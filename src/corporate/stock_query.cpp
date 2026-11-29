/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file stock_query.cpp Queries of the stock exchange for the GUI, the finance director and other systems (see stock_func.h). */

#include "../stdafx.h"
#include "stock_base.h"
#include "stock_func.h"

#include "../company_base.h"
#include "../company_func.h"
#include "../strings_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Make a refused quote.
 * @param refusal Why the action is refused.
 * @return The quote.
 */
static StockQuote MakeRefusedQuote(StockRefusal refusal)
{
	StockQuote quote;
	quote.refusal = refusal;
	return quote;
}

/**
 * Get the market data of a company.
 * @param company The company.
 * @return The data; all zero for a company the exchange does not know.
 */
StockQuoteInfo GetStockQuote(CompanyID company)
{
	StockQuoteInfo info;
	if (!_stock_market.HasCompany(company)) return info;

	const StockIssuer &issuer = _stock_market.Get(company);
	info.listed = issuer.listed;
	info.total_shares = issuer.total_shares;
	info.book_value = issuer.valuation.book_value;
	info.annual_earnings = issuer.valuation.annual_earnings;
	info.fair_value = issuer.valuation.fair_value;
	info.book_value_per_share = GetBookValuePerShare(issuer.valuation.book_value, issuer.total_shares);
	info.price = issuer.GetScorePrice();
	info.previous_close = issuer.listed ? issuer.previous_close : info.price;
	if (info.previous_close > 0) info.day_change = ToBasisPoints((info.price - info.previous_close).base(), info.previous_close.base(), Rounding::Nearest);
	info.market_cap = GetSharesValue(issuer.total_shares, info.price, Rounding::Down);
	if (info.annual_earnings > 0) info.price_earnings = ToBasisPoints(static_cast<int64_t>(info.market_cap), static_cast<int64_t>(info.annual_earnings), Rounding::Nearest);
	info.dividend_per_share = issuer.dividend_per_share;
	if (info.price > 0) info.dividend_yield = ToBasisPoints(issuer.dividend_per_share.base() * STOCK_QUARTERS_PER_YEAR, info.price.base(), Rounding::Nearest);
	info.dividend_record = issuer.dividend_record;
	return info;
}

/**
 * Get who holds a company's shares.
 * @param issuer The company.
 * @return The breakdown; all zero for a company the exchange does not know.
 */
StockShareholders GetStockShareholders(CompanyID issuer)
{
	StockShareholders holders;
	if (!_stock_market.HasCompany(issuer)) return holders;

	const StockIssuer &state = _stock_market.Get(issuer);
	holders.total = state.total_shares;
	holders.founder = state.founder_shares;
	holders.public_float = state.public_shares;
	for (CompanyID holder = CompanyID::Begin(); holder < MAX_COMPANIES; ++holder) holders.companies[holder.base()] = state.holdings[holder];
	return holders;
}

/**
 * Get a company's shareholdings in other companies.
 * @param holder The holding company.
 * @return One position per company it holds shares in, in company order.
 */
std::vector<StockPosition> GetStockPortfolio(CompanyID holder)
{
	std::vector<StockPosition> portfolio;
	for (CompanyID id = CompanyID::Begin(); id < MAX_COMPANIES; ++id) {
		if (id == holder || !_stock_market.HasCompany(id)) continue;
		const StockIssuer &issuer = _stock_market.Get(id);
		const ShareCount shares = issuer.holdings[holder];
		if (shares <= 0) continue;

		StockPosition position;
		position.issuer = id;
		position.shares = shares;
		position.stake = ToBasisPoints(shares.base(), issuer.total_shares.base(), Rounding::Down);
		position.level = GetStakeLevel(shares, issuer.total_shares);
		position.market_value = GetSharesValue(shares, issuer.GetMarketPrice(), Rounding::Down);
		portfolio.push_back(position);
	}
	return portfolio;
}

/**
 * Get the threshold level of a company's stake in another company.
 * @param holder The holding company.
 * @param issuer The company whose shares are held.
 * @return The level; StakeLevel::None when either company is unknown.
 */
StakeLevel GetStockStakeLevel(CompanyID holder, CompanyID issuer)
{
	if (holder >= MAX_COMPANIES || !_stock_market.HasCompany(issuer)) return StakeLevel::None;
	const StockIssuer &state = _stock_market.Get(issuer);
	return GetStakeLevel(state.holdings[holder], state.total_shares);
}

/**
 * Get the price history of a listed company, for charts. The daily series holds the closes of the
 * last #STOCK_HISTORY_DAYS days, the monthly series the closes of the last #STOCK_HISTORY_MONTHS
 * months (each the close of a month's last day). Both start at the IPO.
 * @param company The company.
 * @param period Which series.
 * @return The closes, oldest first; empty for an unlisted or unknown company. Valid until the next change of game state.
 */
std::span<const SharePrice> GetStockPriceHistory(CompanyID company, StockHistoryPeriod period)
{
	if (!_stock_market.HasCompany(company)) return {};
	const StockIssuer &issuer = _stock_market.Get(company);
	return period == StockHistoryPeriod::Daily ? std::span<const SharePrice>(issuer.daily_closes) : std::span<const SharePrice>(issuer.monthly_closes);
}

/**
 * Check and price a capital action exactly as #CMD_STOCK_CAPITAL would.
 * @param company The acting company.
 * @param action The action.
 * @param amount Its amount (see #StockCapitalAction).
 * @return The quote.
 */
StockQuote QuoteStockCapitalAction(CompanyID company, StockCapitalAction action, int64_t amount)
{
	const StockRefusal refusal = CheckStockActor(company);
	if (refusal != StockRefusal::None) return MakeRefusedQuote(refusal);
	return _stock_market.QuoteCapitalAction(MakeStockCapitalRequest(company, action, amount));
}

/**
 * Get the amounts a capital action accepts now: the share counts of an IPO or issue, the shares a
 * buyback can still take this month and pay for, the fortune an injection can use, and the largest dividend
 * per share the current cash pays for one quarter (higher dividends are accepted, but may be missed).
 * @param company The acting company.
 * @param action The action.
 * @return The range; empty when the action is not possible now (QuoteStockCapitalAction() tells why).
 */
StockRange GetStockCapitalActionRange(CompanyID company, StockCapitalAction action)
{
	if (CheckStockActor(company) != StockRefusal::None) return {};
	return _stock_market.GetCapitalActionRange(MakeStockCapitalRequest(company, action, 0));
}

/**
 * Check and price a trade exactly as #CMD_STOCK_TRADE would.
 * @param trader The trading company.
 * @param action Buy or sell.
 * @param issuer The company whose shares are traded.
 * @param shares Number of shares.
 * @return The quote.
 */
StockQuote QuoteStockTrade(CompanyID trader, StockTradeAction action, CompanyID issuer, ShareCount shares)
{
	const StockRefusal refusal = CheckStockActor(trader);
	if (refusal != StockRefusal::None) return MakeRefusedQuote(refusal);
	if (!Company::IsValidID(issuer)) return MakeRefusedQuote(StockRefusal::InvalidCompany);
	return _stock_market.QuoteTrade(MakeStockTradeRequest(trader, action, issuer, shares));
}

/**
 * Get the share counts a trade accepts now: limited by the float (or the holding), the volume left this month and the cash.
 * @param trader The trading company.
 * @param action Buy or sell.
 * @param issuer The company whose shares are traded.
 * @return The range; empty when the trade is not possible now.
 */
StockRange GetStockTradeRange(CompanyID trader, StockTradeAction action, CompanyID issuer)
{
	if (CheckStockActor(trader) != StockRefusal::None || !Company::IsValidID(issuer)) return {};
	return _stock_market.GetTradeRange(MakeStockTradeRequest(trader, action, issuer, ShareCount{0}));
}

/**
 * Check and price a merger exactly as #CMD_STOCK_CONTROL would.
 * @param acquirer The controlling shareholder.
 * @param target The company to absorb.
 * @return The quote; StockQuote::value is what the acquirer pays.
 */
StockQuote QuoteStockMerger(CompanyID acquirer, CompanyID target)
{
	const StockRefusal refusal = CheckStockActor(acquirer);
	if (refusal != StockRefusal::None) return MakeRefusedQuote(refusal);
	if (!Company::IsValidID(target)) return MakeRefusedQuote(StockRefusal::InvalidCompany);

	StockQuote quote = _stock_market.QuoteMerger(MakeStockMergerRequest(acquirer, target));
	if (quote.IsAllowed() && !CheckTakeoverVehicleLimit(acquirer, target)) quote.refusal = StockRefusal::VehicleLimit;
	return quote;
}

/**
 * Get the error message of a refusal.
 * @param refusal The refusal; not StockRefusal::None.
 * @return The message, without parameters.
 */
StringID GetStockRefusalMessage(StockRefusal refusal)
{
	switch (refusal) {
		case StockRefusal::ExchangeDisabled: return STR_ERROR_STOCK_EXCHANGE_DISABLED;
		case StockRefusal::InvalidCompany: return STR_ERROR_STOCK_INVALID_COMPANY;
		case StockRefusal::InvalidAction: return STR_ERROR_STOCK_INVALID_ACTION;
		case StockRefusal::InvalidAmount: return STR_ERROR_STOCK_INVALID_AMOUNT;
		case StockRefusal::AlreadyListed: return STR_ERROR_STOCK_ALREADY_LISTED;
		case StockRefusal::NotListed: return STR_ERROR_STOCK_NOT_LISTED;
		case StockRefusal::AccountsTooShort: return STR_ERROR_STOCK_ACCOUNTS_TOO_SHORT;
		case StockRefusal::BookValueNotPositive: return STR_ERROR_STOCK_BOOK_VALUE_NOT_POSITIVE;
		case StockRefusal::IpoSizeOutOfRange: return STR_ERROR_STOCK_IPO_SIZE;
		case StockRefusal::IssueAllowanceExceeded: return STR_ERROR_STOCK_ISSUE_ALLOWANCE;
		case StockRefusal::CapitalCoolingOff: return STR_ERROR_STOCK_COOLING_OFF;
		case StockRefusal::TooManyShares: return STR_ERROR_STOCK_TOO_MANY_SHARES;
		case StockRefusal::NotEnoughFloat: return STR_ERROR_STOCK_NOT_ENOUGH_FLOAT;
		case StockRefusal::MonthlyVolumeExceeded: return STR_ERROR_STOCK_MONTHLY_VOLUME;
		case StockRefusal::NotEnoughShares: return STR_ERROR_STOCK_NOT_ENOUGH_SHARES;
		case StockRefusal::NotEnoughCash: return STR_ERROR_STOCK_NOT_ENOUGH_CASH;
		case StockRefusal::NotEnoughFortune: return STR_ERROR_STOCK_NOT_ENOUGH_FORTUNE;
		case StockRefusal::AmountTooSmall: return STR_ERROR_STOCK_AMOUNT_TOO_SMALL;
		case StockRefusal::OwnShares: return STR_ERROR_STOCK_OWN_SHARES;
		case StockRefusal::NoControl: return STR_ERROR_STOCK_NO_CONTROL;
		case StockRefusal::VehicleLimit: return STR_ERROR_TOO_MANY_VEHICLES_IN_GAME;
		case StockRefusal::DividendTooHigh: return STR_ERROR_STOCK_DIVIDEND_TOO_HIGH;
		default: return STR_ERROR_STOCK_INVALID_ACTION;
	}
}

/**
 * Get the banked fortune of a company's founder.
 * @param company The company.
 * @return The fortune; zero for a company the exchange does not know.
 */
Money GetFounderFortune(CompanyID company)
{
	return _stock_market.HasCompany(company) ? _stock_market.Get(company).fortune : Money{0};
}

/**
 * Get the net worth of a company's founder, the score: fortune plus founder shares at the market
 * price, or at the book value per share while unlisted (and while the exchange is off).
 * @param company The company.
 * @return The net worth; zero for a company the exchange does not know.
 */
Money GetFounderNetWorth(CompanyID company)
{
	return _stock_market.HasCompany(company) ? _stock_market.GetFounderNetWorth(company) : Money{0};
}

/**
 * Get the market value of the shares a company holds in other companies; part of upstream's company value.
 * @param holder The holding company.
 * @return The value; zero for a company the exchange does not know.
 */
Money GetStockHoldingsMarketValue(CompanyID holder)
{
	return _stock_market.HasCompany(holder) ? _stock_market.GetHoldingsMarketValue(holder) : Money{0};
}

/**
 * Get the founders whose companies ceased to exist, for the league table.
 * @return The retired founders, in the order they retired. Valid until the next change of game state.
 */
std::span<const RetiredFounder> GetRetiredFounders()
{
	return _stock_market.retired_founders;
}

/**
 * Get the name of a retired founder, in the local language.
 * @param founder The retired founder.
 * @return The name.
 */
std::string GetRetiredFounderName(const RetiredFounder &founder)
{
	if (!founder.president_name.empty()) return founder.president_name;
	return GetString(founder.president_name_1, founder.president_name_2);
}

/**
 * Get the name of a retired founder's company, in the local language.
 * @param founder The retired founder.
 * @return The company's name.
 */
std::string GetRetiredCompanyName(const RetiredFounder &founder)
{
	if (!founder.company_name.empty()) return founder.company_name;
	return GetString(founder.company_name_1, founder.company_name_2);
}
