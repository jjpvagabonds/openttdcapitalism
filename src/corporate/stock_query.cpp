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
#include "../currency.h"
#include "../strings_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/** Hundredths of a currency unit per currency unit: share prices are shown with two decimals. */
static constexpr int64_t LOCAL_PRICE_HUNDREDTHS = 100;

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
 * Make an empty range.
 * @param refusal Why no amount is possible.
 * @return The range.
 */
static StockRange MakeRefusedRange(StockRefusal refusal)
{
	StockRange range;
	range.refusal = refusal;
	return range;
}

/**
 * Make the preview of a refused action.
 * @param refusal Why the action is refused.
 * @return The preview.
 */
static StockOrderPreview MakeRefusedPreview(StockRefusal refusal)
{
	StockOrderPreview preview;
	preview.quote.refusal = refusal;
	return preview;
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
	info.earnings_per_share = GetPricePerShare(info.annual_earnings, issuer.total_shares, Rounding::Down);
	info.earnings_multiple = issuer.valuation.multiple;
	if (info.annual_earnings > 0) info.price_earnings = ToBasisPoints(static_cast<int64_t>(info.market_cap), static_cast<int64_t>(info.annual_earnings), Rounding::Nearest);
	info.dividend_per_share = issuer.dividend_per_share;
	info.dividend_yield = GetDividendYield(issuer.dividend_per_share, info.price);
	info.dividend_record = issuer.dividend_record;
	return info;
}

/**
 * Get a holding as a share of the issuer's shares, as the exchange counts stakes.
 * @param shares The shares held.
 * @param total_shares The issuer's shares outstanding.
 * @return The share, rounded down; zero when there are no shares.
 */
BasisPoints GetStockStakeShare(ShareCount shares, ShareCount total_shares)
{
	return GetStakeShare(shares, total_shares);
}

/**
 * Get the threshold of a stake level, e.g. for a text explaining what a stake allows.
 * @param level The level; not StakeLevel::None.
 * @return The share of the issuer the level starts at; StakeLevel::Control needs strictly more.
 */
BasisPoints GetStockStakeThreshold(StakeLevel level)
{
	return GetStakeThreshold(level);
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
		position.stake = GetStakeShare(shares, issuer.total_shares);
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
 * Get how many closes a price history keeps, so a chart can show how long a company has been listed.
 * @param period Which series.
 * @return The most closes GetStockPriceHistory() returns for the period.
 */
size_t GetStockPriceHistoryCapacity(StockHistoryPeriod period)
{
	return period == StockHistoryPeriod::Daily ? STOCK_HISTORY_DAYS : STOCK_HISTORY_MONTHS;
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
	const StockRefusal refusal = CheckStockActor(company);
	if (refusal != StockRefusal::None) return MakeRefusedRange(refusal);
	return _stock_market.GetCapitalActionRange(MakeStockCapitalRequest(company, action, 0));
}

/**
 * Preview a capital action for an order dialog: the quote QuoteStockCapitalAction() gives, and the
 * founder's share, fortune and dividend income the action would leave behind.
 * @param company The acting company.
 * @param action The action.
 * @param amount Its amount (see #StockCapitalAction).
 * @return The preview; only the quote when the action is refused.
 */
StockOrderPreview PreviewStockCapitalAction(CompanyID company, StockCapitalAction action, int64_t amount)
{
	const StockRefusal refusal = CheckStockActor(company);
	if (refusal != StockRefusal::None) return MakeRefusedPreview(refusal);
	return _stock_market.PreviewCapitalAction(MakeStockCapitalRequest(company, action, amount));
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
	const StockRefusal refusal = CheckStockActor(trader);
	if (refusal != StockRefusal::None) return MakeRefusedRange(refusal);
	if (!Company::IsValidID(issuer)) return MakeRefusedRange(StockRefusal::InvalidCompany);
	return _stock_market.GetTradeRange(MakeStockTradeRequest(trader, action, issuer, ShareCount{0}));
}

/**
 * Preview a trade for an order dialog: the quote QuoteStockTrade() gives, and the trader's stake afterwards.
 * @param trader The trading company.
 * @param action Buy or sell.
 * @param issuer The company whose shares are traded.
 * @param shares Number of shares.
 * @return The preview; only the quote when the trade is refused.
 */
StockOrderPreview PreviewStockTrade(CompanyID trader, StockTradeAction action, CompanyID issuer, ShareCount shares)
{
	const StockRefusal refusal = CheckStockActor(trader);
	if (refusal != StockRefusal::None) return MakeRefusedPreview(refusal);
	if (!Company::IsValidID(issuer)) return MakeRefusedPreview(StockRefusal::InvalidCompany);
	return _stock_market.PreviewTrade(MakeStockTradeRequest(trader, action, issuer, shares));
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
 * Preview a merger for an order dialog: the quote QuoteStockMerger() gives, what the target's
 * founder is paid, and the cash and loan the acquirer takes over.
 * @param acquirer The controlling shareholder.
 * @param target The company to absorb.
 * @return The preview; only the quote when the merger is refused.
 */
StockOrderPreview PreviewStockMerger(CompanyID acquirer, CompanyID target)
{
	const StockRefusal refusal = CheckStockActor(acquirer);
	if (refusal != StockRefusal::None) return MakeRefusedPreview(refusal);
	if (!Company::IsValidID(target)) return MakeRefusedPreview(StockRefusal::InvalidCompany);

	StockOrderPreview preview = _stock_market.PreviewMerger(MakeStockMergerRequest(acquirer, target));
	if (preview.quote.IsAllowed() && !CheckTakeoverVehicleLimit(acquirer, target)) {
		StockOrderPreview refused;
		refused.quote = preview.quote;
		refused.quote.refusal = StockRefusal::VehicleLimit;
		return refused;
	}
	return preview;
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
 * Get a refusal as a sentence for a window or tooltip, with the exchange's own limits filled in.
 * @param refusal The refusal; not StockRefusal::None.
 * @return The sentence in the local language, e.g. "A listing needs 2 full years of accounts."
 */
std::string GetStockRefusalReason(StockRefusal refusal)
{
	switch (refusal) {
		case StockRefusal::ExchangeDisabled: return GetString(STR_STOCK_REFUSAL_EXCHANGE_DISABLED);
		case StockRefusal::InvalidCompany: return GetString(STR_STOCK_REFUSAL_INVALID_COMPANY);
		case StockRefusal::InvalidAmount: return GetString(STR_STOCK_REFUSAL_INVALID_AMOUNT);
		case StockRefusal::AlreadyListed: return GetString(STR_STOCK_REFUSAL_ALREADY_LISTED);
		case StockRefusal::NotListed: return GetString(STR_STOCK_REFUSAL_NOT_LISTED);
		case StockRefusal::AccountsTooShort: return GetString(STR_STOCK_REFUSAL_ACCOUNTS_TOO_SHORT, STOCK_IPO_MIN_QUARTERS / STOCK_QUARTERS_PER_YEAR);
		case StockRefusal::BookValueNotPositive: return GetString(STR_STOCK_REFUSAL_BOOK_VALUE_NOT_POSITIVE);
		case StockRefusal::IpoSizeOutOfRange: return GetString(STR_STOCK_REFUSAL_IPO_SIZE, STOCK_IPO_MIN_SIZE.base() / BASIS_POINTS_PER_PERCENT, STOCK_IPO_MAX_SIZE.base() / BASIS_POINTS_PER_PERCENT);
		case StockRefusal::IssueAllowanceExceeded: return GetString(STR_STOCK_REFUSAL_ISSUE_ALLOWANCE, STOCK_ISSUE_ALLOWANCE.base() / BASIS_POINTS_PER_PERCENT);
		case StockRefusal::CapitalCoolingOff: return GetString(STR_STOCK_REFUSAL_COOLING_OFF, STOCK_CAPITAL_COOLING_OFF_MONTHS);
		case StockRefusal::TooManyShares: return GetString(STR_STOCK_REFUSAL_TOO_MANY_SHARES);
		case StockRefusal::NotEnoughFloat: return GetString(STR_STOCK_REFUSAL_NOT_ENOUGH_FLOAT);
		case StockRefusal::MonthlyVolumeExceeded: return GetString(STR_STOCK_REFUSAL_MONTHLY_VOLUME, STOCK_MONTHLY_VOLUME_CAP.base() / BASIS_POINTS_PER_PERCENT);
		case StockRefusal::NotEnoughShares: return GetString(STR_STOCK_REFUSAL_NOT_ENOUGH_SHARES);
		case StockRefusal::NotEnoughCash: return GetString(STR_STOCK_REFUSAL_NOT_ENOUGH_CASH);
		case StockRefusal::NotEnoughFortune: return GetString(STR_STOCK_REFUSAL_NOT_ENOUGH_FORTUNE);
		case StockRefusal::AmountTooSmall: return GetString(STR_STOCK_REFUSAL_AMOUNT_TOO_SMALL);
		case StockRefusal::OwnShares: return GetString(STR_STOCK_REFUSAL_OWN_SHARES);
		case StockRefusal::NoControl: return GetString(STR_STOCK_REFUSAL_NO_CONTROL, GetStakeThreshold(StakeLevel::Control).base() / BASIS_POINTS_PER_PERCENT);
		case StockRefusal::VehicleLimit: return GetString(STR_STOCK_REFUSAL_VEHICLE_LIMIT);
		case StockRefusal::DividendTooHigh: return GetString(STR_STOCK_REFUSAL_DIVIDEND_TOO_HIGH);
		default: return GetString(STR_STOCK_REFUSAL_INVALID_ACTION);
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
 * price, or at the private value per share while unlisted (and while the exchange is off).
 * @param company The company.
 * @return The net worth; zero for a company the exchange does not know.
 */
Money GetFounderNetWorth(CompanyID company)
{
	return _stock_market.HasCompany(company) ? _stock_market.GetFounderNetWorth(company) : Money{0};
}

/**
 * Get the value of a company's founder shares: the net worth less the banked fortune.
 * @param company The company.
 * @return Founder shares at the market price (the private value per share while unlisted); zero for a company the exchange does not know.
 */
Money GetFounderStakeValue(CompanyID company)
{
	return _stock_market.HasCompany(company) ? _stock_market.GetFounderStakeValue(company) : Money{0};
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

/**
 * Get the currency rate prices are shown at.
 * @return Units of the local currency per pound; at least one.
 */
static int64_t GetLocalCurrencyRate()
{
	return std::max<int64_t>(GetCurrency().rate, 1);
}

/**
 * Convert a share price to hundredths of the player's currency, as prices are shown.
 * @param price The price.
 * @return The price in hundredths of the local currency unit, rounded to the nearest.
 */
int64_t GetSharePriceInLocalHundredths(SharePrice price)
{
	return MulDivSaturating(price.base(), GetLocalCurrencyRate() * LOCAL_PRICE_HUNDREDTHS, SHARE_PRICE_SCALE, Rounding::Nearest);
}

/**
 * Convert an amount typed in hundredths of the player's currency to a share price.
 * @param hundredths The amount in hundredths of the local currency unit.
 * @return The share price, rounded to the nearest unit.
 */
SharePrice GetSharePriceFromLocalHundredths(int64_t hundredths)
{
	return SharePrice{MulDivSaturating(hundredths, SHARE_PRICE_SCALE, GetLocalCurrencyRate() * LOCAL_PRICE_HUNDREDTHS, Rounding::Nearest)};
}

/**
 * Format a share price in the player's currency with two decimals, e.g. "£12.34". Money amounts
 * are whole pounds ({CURRENCY_LONG}); share prices and dividends per share need the pennies.
 * @param price The price; may be negative (earnings per share).
 * @return The text.
 */
std::string GetStockPriceString(SharePrice price)
{
	const CurrencySpec &currency = GetCurrency();
	const int64_t hundredths = GetSharePriceInLocalHundredths(price);
	/* As FormatGenericCurrency(): symbol_pos 0 is a prefix, 1 a suffix, 2 both. */
	const std::string_view prefix = currency.symbol_pos != 1 ? std::string_view{currency.prefix} : std::string_view{};
	const std::string_view suffix = currency.symbol_pos != 0 ? std::string_view{currency.suffix} : std::string_view{};
	return GetString(hundredths < 0 ? STR_STOCK_PRICE_NEGATIVE : STR_STOCK_PRICE, prefix, std::abs(hundredths), 2, suffix);
}
