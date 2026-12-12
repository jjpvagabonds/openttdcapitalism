/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file stock_calc.h Pure formulas of the stock exchange: valuation, market sentiment, trade execution, issue terms, dividends and stakes.
 *
 * Nothing here reads game state or draws random numbers. Rounding always favours the public, the
 * other shareholders or the fee side over the acting company, so no sequence of actions gains
 * from rounding.
 */

#ifndef STOCK_CALC_H
#define STOCK_CALC_H

#include "stock_balance.h"

/* Conversions between money, shares and prices. */

/**
 * Value of a number of shares at a price.
 * @param shares The shares.
 * @param price The price per share.
 * @param rounding How to round to whole money.
 * @return shares * price, saturated.
 */
constexpr Money GetSharesValue(ShareCount shares, SharePrice price, Rounding rounding)
{
	return MulDivSaturating(shares.base(), price.base(), SHARE_PRICE_SCALE, rounding);
}

/**
 * Amount of money per share.
 * @param amount The amount.
 * @param shares The number of shares; must be positive.
 * @param rounding How to round to whole price units.
 * @return amount / shares as a price, saturated.
 */
constexpr SharePrice GetPricePerShare(Money amount, ShareCount shares, Rounding rounding)
{
	return SharePrice{MulDivSaturating(static_cast<int64_t>(amount), SHARE_PRICE_SCALE, shares.base(), rounding)};
}

/**
 * Apply a ratio to a price.
 * @param price The price.
 * @param ratio The ratio; may be negative or above 100 %.
 * @param rounding How to round.
 * @return price * ratio, saturated.
 */
constexpr SharePrice ScaleSharePrice(SharePrice price, BasisPoints ratio, Rounding rounding)
{
	return SharePrice{MulDivSaturating(price.base(), ratio.base(), BASIS_POINTS_PER_UNIT, rounding)};
}

/**
 * Bring a price within the bounds of the exchange.
 * @param price The price.
 * @return \a price clamped to [#STOCK_MIN_PRICE, #STOCK_MAX_PRICE].
 */
constexpr SharePrice ClampSharePrice(SharePrice price)
{
	return std::clamp(price, STOCK_MIN_PRICE, STOCK_MAX_PRICE);
}

/**
 * Get how far a price is from a reference price.
 * @param price The price.
 * @param reference The reference, e.g. the fair value.
 * @return (price - reference) / reference, rounded to the nearest basis point; zero without a positive reference.
 */
constexpr BasisPoints GetPriceGap(SharePrice price, SharePrice reference)
{
	if (reference <= 0) return BASIS_POINTS_NONE;
	return ToBasisPoints((price - reference).base(), reference.base(), Rounding::Nearest);
}

/* Valuation. */

/** The earnings a valuation is based on. */
struct ValuationEarnings {
	Money annual = 0; ///< Profit of the trailing year, annualised when fewer than four quarters are known.
	std::optional<Money> previous; ///< Profit of the year before, when two full years are known.
};

/**
 * Everything the fair value of a company depends on. The reputation comes with a later milestone;
 * until then its adjustment stays at the neutral 0.
 */
struct ValuationInputs {
	Money book_value = 0; ///< Vehicles at sale value + cash - total debt + shareholdings at fair value.
	ValuationEarnings earnings{}; ///< Trailing earnings, corrected as GetValuationEarnings() describes.
	BasisPoints market_multiple{0}; ///< Price/earnings multiple of the market (economic climate).
	DividendRecord dividend_record{}; ///< The company's dividend record.
	BasisPoints credit_adjustment{0}; ///< Multiple adjustment for the credit rating (GetCreditValuationAdjustment(): a weak grade depresses the multiple); 0 is neutral.
	BasisPoints reputation_adjustment{0}; ///< Multiple adjustment for the reputation (M5); 0 is neutral.
	ShareCount shares{0}; ///< Shares outstanding; must be positive.
};

/** The latest quarter of earnings against the trend of the year before it, for the market's reaction to quarterly results. */
struct EarningsSurprise {
	Money latest = 0; ///< Profit of the quarter that just ended, corrected as the valuation corrects it.
	Money trend = 0; ///< Profit the quarters before it extrapolate to (the least-squares line through up to seven of them): steady growth meets it.
};

std::array<Money, STOCK_PROFIT_QUARTERS> GetCorrectedQuarterlyProfits(const CompanyFundamentals &fundamentals, std::span<const Money> profit_adjustments);
ValuationEarnings GetValuationEarnings(const CompanyFundamentals &fundamentals, std::span<const Money> profit_adjustments);
std::optional<EarningsSurprise> GetEarningsSurprise(const CompanyFundamentals &fundamentals, std::span<const Money> profit_adjustments);
BasisPoints GetProfitTrendAdjustment(const ValuationEarnings &earnings);
BasisPoints GetDividendRecordAdjustment(const DividendRecord &record);
BasisPoints GetEffectiveMultiple(const ValuationInputs &inputs);
Money GetEarningsValue(Money annual_earnings, BasisPoints multiple);
Valuation ValueCompany(const ValuationInputs &inputs);
Money GetPrivateEquityValue(const Valuation &valuation);
SharePrice GetPrivateValuePerShare(const Valuation &valuation, ShareCount shares);
SharePrice GetBookValuePerShare(Money book_value, ShareCount shares);

/* Market sentiment. */

BasisPoints GetTotalSentiment(const MarketSentiment &sentiment);
SharePrice GetSettledPrice(SharePrice fair_value, BasisPoints sentiment);
SharePrice GetBidSupportedPrice(SharePrice undisturbed, SharePrice bid_price, BasisPoints weight);
SentimentLevel GetSentimentLevel(BasisPoints sentiment);
BasisPoints GetDailyNoiseAmplitude(ClimatePhase phase);
BasisPoints DrawDailyNoise(uint32_t random, BasisPoints amplitude);
BasisPoints MoveSentimentPart(BasisPoints part, BasisPoints move, BasisPoints limit);
BasisPoints FadeSentimentPart(BasisPoints part, BasisPoints reversion);
void AdvanceSentimentMonth(MarketSentiment &sentiment);
void RecordSentimentNews(MarketSentiment &sentiment, const SentimentNews &news);
BasisPoints GetExpectedSentiment(const MarketSentiment &sentiment, int months);
std::optional<SentimentNews> GetDividendNews(SharePrice previous, SharePrice dividend, bool paid, SharePrice price, bool covered);
std::optional<SentimentNews> GetEarningsNews(const EarningsSurprise &surprise);
std::optional<SentimentNews> GetStakeNews(StakeLevel before, StakeLevel after, bool could_win_control, CompanyID holder);

/* Trading. */

/** Terms of a trade against the public float. */
struct TradeExecution {
	SharePrice before{0}; ///< The trader's price before the trade: the settled price plus the trader's price impact this month.
	SharePrice after{0}; ///< The trader's price after the trade.
	SharePrice order_pressure{0}; ///< The trader's price impact after the trade.
	SharePrice average_price{0}; ///< Average price per share: the midpoint of the price before and after.
	Money value = 0; ///< shares * average price.
	Money fee = 0; ///< Broker fee on the value.
};

ShareCount GetMonthlyVolumeCap(ShareCount total_shares);
SharePrice ClampOrderPressure(SharePrice order_pressure, SharePrice settled_price);
TradeExecution ExecuteAgainstFloat(SharePrice settled_price, SharePrice order_pressure, ShareCount shares, ShareCount public_float, StockTradeAction side);
SharePrice GetBuybackPrice(const TradeExecution &execution, SharePrice fair_value);

/* Issues. */

/** Terms of an issue of new shares to the public. */
struct IssueTerms {
	SharePrice price{0}; ///< Offer price per share.
	Money gross = 0; ///< What the public pays.
	Money fee = 0; ///< Underwriting fee.
};

ShareCount GetMinIpoShares(ShareCount existing_shares);
ShareCount GetMaxIpoShares(ShareCount existing_shares);
BasisPoints GetIssueDiscount(ShareCount new_shares, ShareCount existing_shares);
ShareCount GetIssueAllowance(ShareCount allowance_base, ShareCount issued_this_year);
SharePrice GetIssueReferencePrice(SharePrice fair_value, BasisPoints sentiment);
IssueTerms PriceIssue(SharePrice reference_price, BasisPoints discount, ShareCount new_shares);

/* Dividends, stakes and the score. */

Money GetDividendPayout(ShareCount shares, SharePrice dividend);
BasisPoints GetDividendYield(SharePrice dividend, SharePrice price);
BasisPoints GetDividendPayoutRatio(SharePrice dividend, ShareCount shares, Money annual_earnings);
bool IsDividendCoveredByEarnings(SharePrice dividend, ShareCount shares, Money annual_earnings);
SharePrice GetLargestDividendCovered(Money amount, ShareCount shares);
DividendRecord UpdateDividendRecord(const DividendRecord &record, SharePrice dividend, bool paid, BasisPoints payout_ratio);
BasisPoints GetStakeShare(ShareCount held, ShareCount total_shares);
ShareCount GetSharesForStake(ShareCount total_shares, BasisPoints stake);
StakeLevel GetStakeLevel(ShareCount held, ShareCount total_shares);
bool HasMergerControl(ShareCount held, ShareCount total_shares);
bool CouldWinControl(ShareCount held, ShareCount public_float, ShareCount total_shares);
BasisPoints GetStakeThreshold(StakeLevel level);
SharePrice GetMergerPrice(SharePrice settled_price, SharePrice fair_value);
Money GetFounderStakeValue(ShareCount founder_shares, SharePrice price);
Money GetFounderNetWorth(Money fortune, ShareCount founder_shares, SharePrice price);
void AppendPriceSample(std::vector<SharePrice> &series, SharePrice sample, size_t capacity);

/* The newspaper's view of stakes. */

StakeLevel GetAnnouncedStakeLevel(ShareCount held, ShareCount total_shares, StakeLevel announced);
bool IsStakeNewsworthy(StakeLevel before, StakeLevel after, bool concerns_local_company);

#endif /* STOCK_CALC_H */
