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
 * of capital actions and mergers value the company: with StockQueryBasis::Now from the vehicles as
 * they are (a walk over all vehicles; commands and directors), with StockQueryBasis::LastValuation
 * from the vehicles' value of the last valuation (cheap; the windows). Trade quotes and the other
 * queries are cheap.
 *
 * While the stock exchange is switched off every action is refused with
 * StockRefusal::ExchangeDisabled, no company is listed and the founder's net worth is the fortune
 * plus the private value of the company (GetPrivateEquityValue()).
 */

#ifndef STOCK_FUNC_H
#define STOCK_FUNC_H

#include "../core/convertible_through_base.hpp"
#include "stock_type.h"

bool IsStockExchangeEnabled();

/**
 * What the valuation behind a capital or merger quote takes the company's vehicles from. Everything
 * else (cash, loan, profits) is read as it is now either way.
 */
enum class StockQueryBasis : uint8_t {
	Now, ///< Walk the vehicles now, as the commands do: the quote is exactly what a command executes in the same tick. Game logic (commands, finance directors) uses this.
	LastValuation, ///< The vehicles' value at the company's last valuation (monthly and after every action of the exchange): no walk, for windows that refresh every day. Display only; never game logic.
};

/** Market data of one company. */
struct StockQuoteInfo {
	bool listed = false; ///< Whether the company is listed.
	SharePrice price{0}; ///< The settled price (StockIssuer::GetSettledPrice()): the fair value times the market sentiment; while unlisted the private value per share, the fair value with a discount on the earnings part (#STOCK_PRIVATE_COMPANY_DISCOUNT).
	SharePrice previous_close{0}; ///< Settled price at the end of the previous day; equal to #price while unlisted or on the day of the listing.
	BasisPoints day_change{0}; ///< Change of the price since the previous close.
	SharePrice fair_value{0}; ///< The exchange's fair value per share.
	BasisPoints sentiment{0}; ///< The market sentiment: how far above (or below) the fair value the market prices the company; zero while unlisted.
	BasisPoints sentiment_news{0}; ///< The part of the sentiment readable news moved; it fades within a year or two.
	BasisPoints sentiment_change{0}; ///< Change of the sentiment since the end of the previous month.
	SentimentLevel sentiment_level = SentimentLevel::Neutral; ///< The sentiment in words.
	BasisPoints outlook{0}; ///< Where the settled price is expected to be in #STOCK_OUTLOOK_MONTHS months against now, if neither the fair value nor anything else changes: the fading of the sentiment. Small; the random moves of the market are as likely either way.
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
	BasisPoints dividend_record_bonus{0}; ///< What the record adds to the earnings multiple (GetDividendRecordAdjustment()).
	Money retained_earnings = 0; ///< Profits since founding less dividends paid: what dividends may be paid out of; negative after losses.
};

/** What a company's dividend may be, and what pays for it. */
struct StockDividendCoverage {
	Money retained_earnings = 0; ///< Profits since founding less dividends paid; dividends are paid out of them only.
	SharePrice by_profits{0}; ///< Largest dividend per share the retained earnings pay for one quarter: the largest the exchange accepts.
	SharePrice by_cash{0}; ///< Largest dividend per share today's cash pays for one quarter; a dividend above it is missed unless the cash grows.
	Money distributable = 0; ///< The most the retained earnings pay out in one quarter's dividend (#by_profits on every share); a company in arrears or under a court order pays none at all.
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
	ShareCount pledged{0}; ///< Shares of the holding pledged as security (or seized); they cannot be sold.
};

class PledgeableAssetClass;

CompanyFundamentals GatherCompanyFundamentals(CompanyID company, StockQueryBasis basis);
bool IsStockCompanyRegistered(CompanyID company);
/** Fundamentals of every company, by company. */
using CompanyFundamentalsTable = TypedIndexContainer<std::array<CompanyFundamentals, MAX_COMPANIES>, CompanyID>;
CompanyFundamentalsTable GatherAllCompanyFundamentals();

StockQuoteInfo GetStockQuote(CompanyID company);
std::span<const SentimentNews> GetStockSentimentNews(CompanyID company);
StockDividendCoverage GetStockDividendCoverage(CompanyID company);
StockShareholders GetStockShareholders(CompanyID issuer);
std::vector<StockPosition> GetStockPortfolio(CompanyID holder);
StakeLevel GetStockStakeLevel(CompanyID holder, CompanyID issuer);
std::span<const SharePrice> GetStockPriceHistory(CompanyID company, StockHistoryPeriod period);
size_t GetStockPriceHistoryCapacity(StockHistoryPeriod period);

BasisPoints GetStockStakeShare(ShareCount shares, ShareCount total_shares);
BasisPoints GetStockStakeThreshold(StakeLevel level);

StockQuote QuoteStockCapitalAction(CompanyID company, StockCapitalAction action, int64_t amount, StockQueryBasis basis);
StockRange GetStockCapitalActionRange(CompanyID company, StockCapitalAction action, StockQueryBasis basis);
StockOrderPreview PreviewStockCapitalAction(CompanyID company, StockCapitalAction action, int64_t amount, StockQueryBasis basis);
StockQuote QuoteStockTrade(CompanyID trader, StockTradeAction action, CompanyID issuer, ShareCount shares);
StockRange GetStockTradeRange(CompanyID trader, StockTradeAction action, CompanyID issuer);
StockOrderPreview PreviewStockTrade(CompanyID trader, StockTradeAction action, CompanyID issuer, ShareCount shares);
Money GetStockStakeCost(CompanyID trader, CompanyID issuer, ShareCount shares);
StockQuote QuoteStockMerger(CompanyID acquirer, CompanyID target, StockQueryBasis basis);
StockOrderPreview PreviewStockMerger(CompanyID acquirer, CompanyID target, StockQueryBasis basis);
/**
 * One company's capital actions quoted many times on fundamentals gathered once (one walk over the
 * vehicles, StockQueryBasis::Now): for a finance director's review, which sizes its actions by
 * trying amounts. Valid within the tick it was made in.
 */
class StockCapitalQuotes {
public:
	explicit StockCapitalQuotes(CompanyID company);
	StockOrderPreview Preview(StockCapitalAction action, int64_t amount) const;
	StockRange Range(StockCapitalAction action) const;

private:
	CompanyID company; ///< The company.
	StockRefusal refusal = StockRefusal::None; ///< Why the company may not act at all; StockRefusal::None when it may.
	CompanyFundamentals fundamentals{}; ///< Its fundamentals, gathered once.
	Money available_cash = 0; ///< Cash it may spend.
	BasisPoints market_multiple{0}; ///< Price/earnings multiple of the market.
	bool in_arrears = false; ///< Whether it is in arrears (no dividend).
	CourtRestriction court = CourtRestriction::None; ///< Its insolvency court order.
	bool in_tender = false; ///< Whether a tender offer for it is open (no issues).
};

StringID GetStockRefusalMessage(StockRefusal refusal);
std::string GetStockRefusalReason(StockRefusal refusal);
std::string_view GetStockRefusalName(StockRefusal refusal);

Money GetFounderFortune(CompanyID company);
Money GetFounderNetWorth(CompanyID company);
Money GetFounderStakeValue(CompanyID company);
Money GetStockHoldingsMarketValue(CompanyID holder);
Money GetStockHoldingsFairValue(CompanyID holder);
std::array<Money, STOCK_PROFIT_QUARTERS> GetStockCorrectedProfits(CompanyID company, const CompanyFundamentals &fundamentals);
const PledgeableAssetClass &GetShareAssets();
void TransferStockShares(CompanyID issuer, CompanyID from, CompanyID to, ShareCount shares);
void ChargeStockRetainedEarnings(CompanyID company, Money loss);
void InvalidateStockVehicleValues();

/**
 * While one lives, game logic takes every company's vehicle value from a single walk over the vehicles
 * (StockQueryBasis::Now): the corporate layer's periodic work opens one around all of its subsystems'
 * callbacks. See stock.cpp.
 */
struct StockVehicleValueScope {
	StockVehicleValueScope();
	~StockVehicleValueScope();
	StockVehicleValueScope(const StockVehicleValueScope &) = delete;
	StockVehicleValueScope &operator=(const StockVehicleValueScope &) = delete;
};
std::span<const RetiredFounder> GetRetiredFounders();
std::string GetRetiredFounderName(const RetiredFounder &founder);
std::string GetRetiredCompanyName(const RetiredFounder &founder);

int64_t GetLocalCurrencyRate();
int64_t GetSharePriceInLocalHundredths(SharePrice price);
SharePrice GetSharePriceFromLocalHundredths(int64_t hundredths);
std::string GetStockPriceString(SharePrice price);

#endif /* STOCK_FUNC_H */
