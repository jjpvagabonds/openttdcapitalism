/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file stock_calc.cpp Pure formulas of the stock exchange: valuation, market sentiment, trades, issues, dividends and stakes. */

#include "../stdafx.h"
#include "stock_calc.h"

#include "../safeguards.h"

/** Quarters in the trailing year of a valuation. */
static constexpr size_t TRAILING_QUARTERS = STOCK_PROFIT_QUARTERS / 2;

/**
 * Get the profit of every complete quarter as the exchange counts it: upstream's profit corrected by
 * the exchange's profit adjustment of that quarter (see GetValuationEarnings()). The banks' balance
 * sheet counts the same profits.
 * @param fundamentals The company's fundamentals.
 * @param profit_adjustments Adjustments per quarter: [0] the current quarter, [1] the last complete quarter, and so on.
 * @return The corrected profits, [0] the most recent quarter; zero for quarters without accounts.
 */
std::array<Money, STOCK_PROFIT_QUARTERS> GetCorrectedQuarterlyProfits(const CompanyFundamentals &fundamentals, std::span<const Money> profit_adjustments)
{
	std::array<Money, STOCK_PROFIT_QUARTERS> profits{};
	const size_t known = std::min<size_t>(fundamentals.quarters, STOCK_PROFIT_QUARTERS);
	for (size_t quarter = 0; quarter < known; quarter++) {
		const Money adjustment = quarter + 1 < profit_adjustments.size() ? profit_adjustments[quarter + 1] : Money{0};
		profits[quarter] = fundamentals.quarterly_profit[quarter] + adjustment;
	}
	return profits;
}

/**
 * Get the earnings a valuation is based on: the profit of the trailing four quarters and of the
 * four quarters before, each corrected by the exchange's profit adjustment of that quarter. The
 * adjustments take out the operating flows the exchange itself booked (dividends received, broker
 * and underwriting fees) and add the profits of companies absorbed in a merger. Dividends received
 * are taken out because the holding that pays them is already in the book value (otherwise
 * colluding companies could pay each other dividends and have them capitalised at the multiple);
 * fees because they are one-off costs that already lowered the cash. Absorbed profits are added
 * because the acquirer now owns the business that earned them.
 * @param fundamentals The company's fundamentals.
 * @param profit_adjustments Adjustments per quarter: [0] the current quarter, [1] the last complete quarter, and so on.
 * @return The earnings.
 */
ValuationEarnings GetValuationEarnings(const CompanyFundamentals &fundamentals, std::span<const Money> profit_adjustments)
{
	const size_t known = std::min<size_t>(fundamentals.quarters, STOCK_PROFIT_QUARTERS);
	const std::array<Money, STOCK_PROFIT_QUARTERS> profits = GetCorrectedQuarterlyProfits(fundamentals, profit_adjustments);
	auto adjusted = [&](size_t quarter) -> Money { return profits[quarter]; };

	ValuationEarnings earnings;
	const size_t recent = std::min(known, TRAILING_QUARTERS);
	if (recent > 0) {
		Money sum = 0;
		for (size_t quarter = 0; quarter < recent; quarter++) sum += adjusted(quarter);
		earnings.annual = MulDivSaturating(static_cast<int64_t>(sum), STOCK_QUARTERS_PER_YEAR, static_cast<int64_t>(recent), Rounding::TowardZero);
	}
	if (known == STOCK_PROFIT_QUARTERS) {
		Money sum = 0;
		for (size_t quarter = TRAILING_QUARTERS; quarter < STOCK_PROFIT_QUARTERS; quarter++) sum += adjusted(quarter);
		earnings.previous = sum;
	}
	return earnings;
}

/**
 * Extrapolate a run of quarterly profits one quarter on: the least-squares line through them, read off
 * at the next quarter. For k quarters y(1) ... y(k), y(1) the newest, that is
 * sum of 2 (2k + 1 - 3x) y(x) over x, divided by k (k - 1); a company whose profit grows (or shrinks)
 * by the same amount every quarter meets its trend exactly. Each profit is split into a multiple of the
 * divisor and a remainder, so that large profits cannot overflow and small ones are not rounded.
 * @param earlier The profits, the newest first; at least two.
 * @return The extrapolated profit, rounded towards zero (saturated for absurd profits).
 */
static Money ExtrapolateProfitTrend(std::span<const Money> earlier)
{
	const int64_t count = static_cast<int64_t>(earlier.size());
	assert(count >= 2);
	const int64_t divisor = count * (count - 1);
	Money whole = 0;
	int64_t parts = 0;
	for (int64_t x = 1; x <= count; x++) {
		const int64_t weight = 2 * (2 * count + 1 - 3 * x);
		const int64_t profit = static_cast<int64_t>(earlier[x - 1]);
		whole += Money{MulDivSaturating(profit / divisor, weight, 1, Rounding::TowardZero)};
		parts += (profit % divisor) * weight;
	}
	return whole + Money{parts / divisor};
}

/**
 * Get the latest quarter of earnings and the trend it is measured against: the quarters before it
 * (up to seven) extrapolated to it (ExtrapolateProfitTrend()). A company that keeps growing at its
 * pace is no news; only a change of pace is. (Against the trailing mean, a growing company beat its
 * trend every quarter, and its price sat above its fair value for good.) Both are corrected as
 * GetValuationEarnings() corrects them, so the exchange's own flows surprise nobody.
 * @param fundamentals The company's fundamentals.
 * @param profit_adjustments Adjustments per quarter: [0] the current quarter, [1] the last complete quarter, and so on.
 * @return The surprise; std::nullopt with fewer than five complete quarters of accounts.
 */
std::optional<EarningsSurprise> GetEarningsSurprise(const CompanyFundamentals &fundamentals, std::span<const Money> profit_adjustments)
{
	if (fundamentals.quarters < TRAILING_QUARTERS + 1) return std::nullopt;
	auto adjusted = [&](size_t quarter) -> Money {
		const Money adjustment = quarter + 1 < profit_adjustments.size() ? profit_adjustments[quarter + 1] : Money{0};
		return fundamentals.quarterly_profit[quarter] + adjustment;
	};
	const size_t known = std::min<size_t>(fundamentals.quarters, STOCK_PROFIT_QUARTERS);
	std::array<Money, STOCK_PROFIT_QUARTERS - 1> earlier{};
	for (size_t quarter = 1; quarter < known; quarter++) earlier[quarter - 1] = adjusted(quarter);
	return EarningsSurprise{adjusted(0), ExtrapolateProfitTrend(std::span<const Money>(earlier).first(known - 1))};
}

/**
 * Get the multiple adjustment for the profit trend: growth year on year times the sensitivity, capped either way.
 * @param earnings The earnings; without a previous year the trend is neutral.
 * @return The adjustment, within +-#STOCK_TREND_MAX_ADJUSTMENT.
 */
BasisPoints GetProfitTrendAdjustment(const ValuationEarnings &earnings)
{
	if (!earnings.previous.has_value()) return BASIS_POINTS_NONE;

	/* Growth relative to the size of the previous year's result, whatever its sign. */
	const int64_t previous = static_cast<int64_t>(*earnings.previous);
	const int64_t base = previous == std::numeric_limits<int64_t>::min() ? std::numeric_limits<int64_t>::max() : std::max<int64_t>(std::abs(previous), 1);
	const int64_t growth = MulDivSaturating(static_cast<int64_t>(earnings.annual - *earnings.previous), BASIS_POINTS_PER_UNIT, base, Rounding::TowardZero);
	const int64_t adjustment = MulDivSaturating(growth, STOCK_TREND_SENSITIVITY.base(), BASIS_POINTS_PER_UNIT, Rounding::TowardZero);
	return BasisPoints{static_cast<int32_t>(std::clamp<int64_t>(adjustment, -STOCK_TREND_MAX_ADJUSTMENT.base(), STOCK_TREND_MAX_ADJUSTMENT.base()))};
}

/**
 * Get the multiple bonus for the dividend record: #STOCK_DIVIDEND_RECORD_MAX_BONUS, scaled by the
 * length of the record (full after #STOCK_DIVIDEND_RECORD_FULL_QUARTERS) and by the share of the
 * earnings it paid out (full from #STOCK_DIVIDEND_RECORD_FULL_PAYOUT). A token dividend, a small
 * share of the earnings, earns almost nothing however long it is paid; a cut or a miss ends the
 * record and so the bonus. Rounded down.
 * @param record The dividend record.
 * @return The bonus, from 0 to #STOCK_DIVIDEND_RECORD_MAX_BONUS.
 */
BasisPoints GetDividendRecordAdjustment(const DividendRecord &record)
{
	const int64_t length = std::min<int64_t>(record.streak, STOCK_DIVIDEND_RECORD_FULL_QUARTERS);
	const int64_t payout = std::clamp<int64_t>(record.payout.base(), 0, STOCK_DIVIDEND_RECORD_FULL_PAYOUT.base());
	/* At most 8 % * 12 * 5000: the product fits easily. */
	const int64_t bonus = STOCK_DIVIDEND_RECORD_MAX_BONUS.base() * length * payout / (static_cast<int64_t>(STOCK_DIVIDEND_RECORD_FULL_QUARTERS) * STOCK_DIVIDEND_RECORD_FULL_PAYOUT.base());
	return BasisPoints{static_cast<int32_t>(bonus)};
}

/**
 * Get the price/earnings multiple a company's earnings are valued at: the market multiple, adjusted
 * by the profit trend, the dividend record, the credit rating and the reputation.
 * @param inputs The valuation inputs.
 * @return The multiple, within [#STOCK_MIN_MULTIPLE, #STOCK_MAX_MULTIPLE].
 */
BasisPoints GetEffectiveMultiple(const ValuationInputs &inputs)
{
	const int64_t adjustment = static_cast<int64_t>(GetProfitTrendAdjustment(inputs.earnings).base()) + GetDividendRecordAdjustment(inputs.dividend_record).base() +
			inputs.credit_adjustment.base() + inputs.reputation_adjustment.base();
	const int64_t multiple = MulDivSaturating(inputs.market_multiple.base(), BASIS_POINTS_PER_UNIT + adjustment, BASIS_POINTS_PER_UNIT, Rounding::Nearest);
	return BasisPoints{static_cast<int32_t>(std::clamp<int64_t>(multiple, STOCK_MIN_MULTIPLE.base(), STOCK_MAX_MULTIPLE.base()))};
}

/**
 * Get the part of a company's fair equity its earnings make up: #STOCK_EARNINGS_VALUE_WEIGHT of the
 * positive trailing earnings times the multiple. Losses add nothing.
 * @param annual_earnings The trailing annual earnings.
 * @param multiple The effective multiple.
 * @return The weighted earnings value; zero or more.
 */
Money GetEarningsValue(Money annual_earnings, BasisPoints multiple)
{
	if (annual_earnings <= 0 || multiple <= 0) return 0;
	/* At most 30x times 60 %: the product of the two ratios fits easily. */
	const int64_t weighted_multiple = static_cast<int64_t>(multiple.base()) * STOCK_EARNINGS_VALUE_WEIGHT.base();
	return MulDivSaturating(static_cast<int64_t>(annual_earnings), weighted_multiple, static_cast<int64_t>(BASIS_POINTS_PER_UNIT) * BASIS_POINTS_PER_UNIT, Rounding::Down);
}

/**
 * Value a company. Fair equity = book value + #STOCK_EARNINGS_VALUE_WEIGHT of the earnings value
 * (positive trailing earnings times the effective multiple), never below zero. Book value counts
 * in full so that cash moved in or out of the company (issues, buybacks, dividends, injections)
 * changes the fair equity by exactly the amount moved.
 * @param inputs The valuation inputs; \a inputs.shares must be positive.
 * @return The valuation.
 */
Valuation ValueCompany(const ValuationInputs &inputs)
{
	assert(inputs.shares > 0);

	Valuation valuation;
	valuation.book_value = inputs.book_value;
	valuation.annual_earnings = inputs.earnings.annual;
	valuation.multiple = GetEffectiveMultiple(inputs);

	const Money earnings_value = GetEarningsValue(inputs.earnings.annual, valuation.multiple);
	valuation.fair_equity = std::max<Money>(inputs.book_value + earnings_value, 0);
	valuation.fair_value = ClampSharePrice(GetPricePerShare(valuation.fair_equity, inputs.shares, Rounding::Down));
	return valuation;
}

/**
 * Get what all shares of a private (unlisted) company are worth: the same fundamentals as a listed
 * company's fair equity, with #STOCK_PRIVATE_COMPANY_DISCOUNT taken off the earnings value. The book
 * value counts in full, so cash paid out of the company or into it changes the value by exactly the
 * amount moved; the discount is rounded up, so a private company is never worth more than its fair
 * equity.
 * @param valuation The company's valuation.
 * @return The value; zero or more, and at most the fair equity.
 */
Money GetPrivateEquityValue(const Valuation &valuation)
{
	const Money earnings_value = GetEarningsValue(valuation.annual_earnings, valuation.multiple);
	const Money discount = ApplyBasisPoints(earnings_value, STOCK_PRIVATE_COMPANY_DISCOUNT, Rounding::Up);
	return std::max<Money>(valuation.book_value + (earnings_value - discount), 0);
}

/**
 * Get the value per share of a private company, the price its founder's shares count at for the score.
 * @param valuation The company's valuation.
 * @param shares Shares outstanding; must be positive.
 * @return GetPrivateEquityValue() per share, rounded down; zero or more.
 */
SharePrice GetPrivateValuePerShare(const Valuation &valuation, ShareCount shares)
{
	return GetPricePerShare(GetPrivateEquityValue(valuation), shares, Rounding::Down);
}

/**
 * Get the book value per share, for the shares window's key figures.
 * @param book_value The book value; a negative one counts as zero (limited liability).
 * @param shares Shares outstanding; must be positive.
 * @return The book value per share; zero or more.
 */
SharePrice GetBookValuePerShare(Money book_value, ShareCount shares)
{
	return GetPricePerShare(std::max<Money>(book_value, 0), shares, Rounding::Down);
}

/* Market sentiment. */

/**
 * Get the whole market sentiment of a company: mood and news together, within #STOCK_SENTIMENT_MAX.
 * @param sentiment The sentiment.
 * @return The sentiment as a ratio: +5 % means the market prices the company 5 % above its fair value.
 */
BasisPoints GetTotalSentiment(const MarketSentiment &sentiment)
{
	const int32_t total = sentiment.mood.base() + sentiment.news.base();
	return BasisPoints{std::clamp(total, -STOCK_SENTIMENT_MAX.base(), STOCK_SENTIMENT_MAX.base())};
}

/**
 * Get the settled price of a listed company: its fair value as the market sees it, the fair value
 * times (1 + sentiment). It is the price everybody sees and the price the founder's shares count at
 * for the score. It moves with the fair value at once, so nothing about a change of the fair value
 * is left for the price to catch up with: no predictable drift after news.
 * @param fair_value The fair value per share.
 * @param sentiment The whole market sentiment (GetTotalSentiment()).
 * @return The settled price, rounded down, within the bounds of the exchange.
 */
SharePrice GetSettledPrice(SharePrice fair_value, BasisPoints sentiment)
{
	return ClampSharePrice(ScaleSharePrice(fair_value, BASIS_POINTS_FULL + sentiment, Rounding::Down));
}

/**
 * Get the price of a company's shares while a tender offer for them is open: the market prices them part
 * of the way from where they stood without the offer towards the offer's price, by how sure the offer is
 * to succeed and to buy what is tendered (GetBidSupportWeight()). An offer below the market moves
 * nothing; when the offer ends the price falls back to the undisturbed price.
 * @param undisturbed The price without any offer (fair value times sentiment).
 * @param bid_price The best open offer's price; zero without one.
 * @param weight How far towards it the market goes.
 * @return The price, rounded down, within the bounds of the exchange.
 */
SharePrice GetBidSupportedPrice(SharePrice undisturbed, SharePrice bid_price, BasisPoints weight)
{
	if (bid_price <= undisturbed || weight <= 0) return undisturbed;
	const int64_t move = MulDivSaturating((bid_price - undisturbed).base(), std::min(weight, BASIS_POINTS_FULL).base(), BASIS_POINTS_PER_UNIT, Rounding::Down);
	return ClampSharePrice(undisturbed + SharePrice{move});
}

/**
 * Get how the market feels about a company, in words.
 * @param sentiment The whole market sentiment.
 * @return The level.
 */
SentimentLevel GetSentimentLevel(BasisPoints sentiment)
{
	if (sentiment >= STOCK_SENTIMENT_ENTHUSIASTIC) return SentimentLevel::Enthusiastic;
	if (sentiment >= STOCK_SENTIMENT_WARM) return SentimentLevel::Warm;
	if (sentiment.base() <= -STOCK_SENTIMENT_ENTHUSIASTIC.base()) return SentimentLevel::Gloomy;
	if (sentiment.base() <= -STOCK_SENTIMENT_WARM.base()) return SentimentLevel::Cool;
	return SentimentLevel::Neutral;
}

/**
 * Get the largest daily random move of the mood in a phase of the business cycle.
 * @param phase The phase; must be valid.
 * @return The amplitude.
 */
BasisPoints GetDailyNoiseAmplitude(ClimatePhase phase)
{
	assert(to_underlying(phase) < CLIMATE_PHASE_COUNT);
	return _stock_daily_noise[to_underlying(phase)];
}

/**
 * Draw the random move of the mood for one day.
 * @param random A full-range 32 bit random number.
 * @param amplitude The largest move either way.
 * @return A move uniformly distributed over [-amplitude, +amplitude].
 */
BasisPoints DrawDailyNoise(uint32_t random, BasisPoints amplitude)
{
	const uint32_t outcomes = static_cast<uint32_t>(2 * amplitude.base() + 1);
	return BasisPoints{static_cast<int32_t>(ScaleRandomNumber(random, outcomes)) - amplitude.base()};
}

/**
 * Move one part of the sentiment, within its limit.
 * @param part The mood or the news part.
 * @param move The move.
 * @param limit The part's limit either way.
 * @return The part afterwards.
 */
BasisPoints MoveSentimentPart(BasisPoints part, BasisPoints move, BasisPoints limit)
{
	return BasisPoints{std::clamp(part.base() + move.base(), -limit.base(), limit.base())};
}

/**
 * Let one month pass for one part of the sentiment: it loses a share of itself.
 * @param part The mood or the news part.
 * @param reversion The share it loses.
 * @return The part a month later, rounded to the nearest basis point, so it does come back to neutral.
 */
BasisPoints FadeSentimentPart(BasisPoints part, BasisPoints reversion)
{
	return part - BasisPoints{static_cast<int32_t>(MulDivSaturating(part.base(), reversion.base(), BASIS_POINTS_PER_UNIT, Rounding::Nearest))};
}

/**
 * Let a month pass for a company's sentiment: remember the whole sentiment for the trend, let the
 * mood and the news fade, and age the news kept to explain it.
 * @param sentiment The sentiment.
 */
void AdvanceSentimentMonth(MarketSentiment &sentiment)
{
	sentiment.month_ago = GetTotalSentiment(sentiment);
	sentiment.mood = FadeSentimentPart(sentiment.mood, STOCK_SENTIMENT_MOOD_REVERSION);
	sentiment.news = FadeSentimentPart(sentiment.news, STOCK_SENTIMENT_NEWS_REVERSION);
	for (SentimentNews &news : sentiment.recent) {
		if (news.age_months < UINT8_MAX) news.age_months++;
	}
	std::erase_if(sentiment.recent, [](const SentimentNews &news) { return news.age_months > STOCK_SENTIMENT_NEWS_MONTHS; });
}

/**
 * Let a piece of news move a company's sentiment, and keep it to explain the sentiment.
 * @param sentiment The sentiment.
 * @param news The news.
 */
void RecordSentimentNews(MarketSentiment &sentiment, const SentimentNews &news)
{
	sentiment.news = MoveSentimentPart(sentiment.news, news.impact, STOCK_SENTIMENT_NEWS_MAX);
	sentiment.recent.insert(sentiment.recent.begin(), news);
	if (sentiment.recent.size() > STOCK_SENTIMENT_NEWS_KEPT) sentiment.recent.resize(STOCK_SENTIMENT_NEWS_KEPT);
}

/**
 * Get where a sentiment is expected to be some months ahead if nothing new happens: its mood and its
 * news faded month by month as the exchange fades them. The random moves to come are as likely up as
 * down, so they do not change the expectation.
 * @param sentiment The sentiment now.
 * @param months How many months ahead.
 * @return The expected whole sentiment.
 */
BasisPoints GetExpectedSentiment(const MarketSentiment &sentiment, int months)
{
	MarketSentiment expected{sentiment.mood, sentiment.news, sentiment.month_ago, {}};
	for (int month = 0; month < months; month++) {
		expected.mood = FadeSentimentPart(expected.mood, STOCK_SENTIMENT_MOOD_REVERSION);
		expected.news = FadeSentimentPart(expected.news, STOCK_SENTIMENT_NEWS_REVERSION);
	}
	return GetTotalSentiment(expected);
}

/**
 * Get how the market reacts to a quarter's dividend. A raise the earnings cover is welcome in
 * proportion to the yield it adds; one they do not cover is not believed. A cut (or a stop) costs
 * a fixed amount plus the yield it takes away; a declared dividend that is missed costs most.
 * @param previous Dividend per share paid last time; zero for none.
 * @param dividend Dividend per share declared this quarter; zero for none.
 * @param paid Whether a declared dividend was paid.
 * @param price The settled price the yields are measured at; must be positive.
 * @param covered Whether the trailing earnings cover a year of the new dividend.
 * @return The news, or std::nullopt when the dividend is no news.
 */
std::optional<SentimentNews> GetDividendNews(SharePrice previous, SharePrice dividend, bool paid, SharePrice price, bool covered)
{
	if (dividend > 0 && !paid) return SentimentNews{SentimentNewsKind::DividendMissed, BasisPoints{-STOCK_SENTIMENT_DIVIDEND_MISS.base()}};
	if (dividend == previous || price <= 0) return std::nullopt;

	const BasisPoints yield_change = GetDividendYield(SharePrice{std::abs((dividend - previous).base())}, price);
	const int64_t yield_impact = MulDivSaturating(yield_change.base(), STOCK_SENTIMENT_DIVIDEND_PER_YIELD.base(), BASIS_POINTS_PER_UNIT, Rounding::Down);
	if (dividend > previous) {
		if (!covered) return std::nullopt;
		const int32_t impact = static_cast<int32_t>(std::min<int64_t>(yield_impact, STOCK_SENTIMENT_DIVIDEND_RAISE_MAX.base()));
		if (impact < STOCK_SENTIMENT_MIN_NEWS.base()) return std::nullopt;
		return SentimentNews{SentimentNewsKind::DividendRaised, BasisPoints{impact}};
	}
	const int32_t impact = static_cast<int32_t>(std::min<int64_t>(STOCK_SENTIMENT_DIVIDEND_CUT_BASE.base() + yield_impact, STOCK_SENTIMENT_DIVIDEND_CUT_MAX.base()));
	return SentimentNews{SentimentNewsKind::DividendCut, BasisPoints{-impact}};
}

/**
 * Get how the market reacts to quarterly results: the latest quarter against the trend, times
 * #STOCK_SENTIMENT_EARNINGS_SENSITIVITY, within #STOCK_SENTIMENT_EARNINGS_MAX. Surprises smaller
 * than #STOCK_SENTIMENT_EARNINGS_MIN_SURPRISE are no news.
 * @param surprise The latest quarter and the trend.
 * @return The news, or std::nullopt.
 */
std::optional<SentimentNews> GetEarningsNews(const EarningsSurprise &surprise)
{
	const int64_t trend = static_cast<int64_t>(surprise.trend);
	if (trend == 0 || trend == std::numeric_limits<int64_t>::min()) return std::nullopt;
	/* Relative to the size of the trend, whatever its sign, as the profit trend of the valuation. */
	const int64_t relative = MulDivSaturating(static_cast<int64_t>(surprise.latest - surprise.trend), BASIS_POINTS_PER_UNIT, std::abs(trend), Rounding::TowardZero);
	if (std::abs(relative) < STOCK_SENTIMENT_EARNINGS_MIN_SURPRISE.base()) return std::nullopt;
	const int64_t impact = std::clamp<int64_t>(MulDivSaturating(relative, STOCK_SENTIMENT_EARNINGS_SENSITIVITY.base(), BASIS_POINTS_PER_UNIT, Rounding::TowardZero),
			-STOCK_SENTIMENT_EARNINGS_MAX.base(), STOCK_SENTIMENT_EARNINGS_MAX.base());
	if (impact == 0) return std::nullopt;
	return SentimentNews{impact > 0 ? SentimentNewsKind::EarningsAboveTrend : SentimentNewsKind::EarningsBelowTrend, BasisPoints{static_cast<int32_t>(impact)}};
}

/**
 * Get how the market reacts to a stake crossing thresholds: takeover speculation, one
 * #STOCK_SENTIMENT_SPECULATION per threshold, up when the stake grows and down when it shrinks, so
 * a stake traded in and out moves nothing in the end. Only a holder that could win control from the
 * float is speculated about: a founder who keeps half makes every stake a mere investment.
 * @param before The stake level before.
 * @param after The stake level after.
 * @param could_win_control Whether the holder and the float together hold more than half after the change.
 * @param holder The holder.
 * @return The news, or std::nullopt.
 */
std::optional<SentimentNews> GetStakeNews(StakeLevel before, StakeLevel after, bool could_win_control, CompanyID holder)
{
	if (before == after || !could_win_control) return std::nullopt;
	const int32_t levels = static_cast<int32_t>(to_underlying(after)) - static_cast<int32_t>(to_underlying(before));
	return SentimentNews{levels > 0 ? SentimentNewsKind::TakeoverSpeculation : SentimentNewsKind::SpeculationFades, BasisPoints{levels * STOCK_SENTIMENT_SPECULATION.base()}, 0, holder};
}

/**
 * Get how many shares of an issuer a trader may buy and sell per month.
 * @param total_shares The issuer's total shares.
 * @return #STOCK_MONTHLY_VOLUME_CAP of \a total_shares, rounded down.
 */
ShareCount GetMonthlyVolumeCap(ShareCount total_shares)
{
	return ShareCount{MulDivSaturating(total_shares.base(), STOCK_MONTHLY_VOLUME_CAP.base(), BASIS_POINTS_PER_UNIT, Rounding::Down)};
}

/**
 * Keep a trader's price impact within its bounds relative to the settled price.
 * @param order_pressure The trader's price impact in an issuer this month.
 * @param settled_price The issuer's settled price.
 * @return The impact, between #STOCK_MIN_ORDER_PRESSURE and #STOCK_MAX_ORDER_PRESSURE of \a settled_price.
 */
SharePrice ClampOrderPressure(SharePrice order_pressure, SharePrice settled_price)
{
	return std::clamp(order_pressure, ScaleSharePrice(settled_price, STOCK_MIN_ORDER_PRESSURE, Rounding::TowardZero), ScaleSharePrice(settled_price, STOCK_MAX_ORDER_PRESSURE, Rounding::TowardZero));
}

/**
 * Execute a trade against the public float. The trader's price starts at the settled price plus the
 * impact of the trader's own earlier trades in these shares this month; it moves by
 * #STOCK_SLIPPAGE * shares / (float including the traded shares), up for a purchase and down for a
 * sale, and the trade executes at the midpoint. The move is rounded away from the trader's
 * interest, so splitting a trade within the month never moves the price less, and a purchase
 * followed by the sale of the same shares never ends above the price it started at. Nobody else's
 * price moves: the public sells to (and buys from) each trader at the settled price plus that
 * trader's own impact, so no trade leaves a dip or a spike for others to exploit.
 * @param settled_price The issuer's settled price.
 * @param order_pressure The trader's price impact in the issuer this month.
 * @param shares Shares traded; must be positive.
 * @param public_float Shares held by the public before the trade; for a purchase at least \a shares.
 * @param side Whether the trader buys or sells.
 * @return The terms of the trade.
 */
TradeExecution ExecuteAgainstFloat(SharePrice settled_price, SharePrice order_pressure, ShareCount shares, ShareCount public_float, StockTradeAction side)
{
	assert(shares > 0);
	const bool buy = side == StockTradeAction::Buy;
	const ShareCount float_with_trade = buy ? public_float : public_float + shares;
	assert(float_with_trade >= shares);

	TradeExecution execution;
	execution.before = ClampSharePrice(settled_price + order_pressure);

	/* Both factors are bounded by the share cap: slippage * shares stays below 10^16. */
	const SharePrice move{MulDivSaturating(execution.before.base(), static_cast<int64_t>(STOCK_SLIPPAGE.base()) * shares.base(), static_cast<int64_t>(BASIS_POINTS_PER_UNIT) * float_with_trade.base(), Rounding::Up)};
	execution.order_pressure = ClampOrderPressure(buy ? order_pressure + move : order_pressure - move, settled_price);
	execution.after = ClampSharePrice(settled_price + execution.order_pressure);

	const int64_t midpoint_sum = execution.before.base() + execution.after.base();
	execution.average_price = SharePrice{buy ? (midpoint_sum + 1) / 2 : midpoint_sum / 2};
	execution.value = GetSharesValue(shares, execution.average_price, buy ? Rounding::Up : Rounding::Down);
	execution.fee = ApplyBasisPoints(execution.value, STOCK_BROKER_FEE, Rounding::Up);
	return execution;
}

/**
 * Get the average price of a buyback: that of a purchase against the float, but at least the fair
 * value plus half the trade's price move. A company therefore never buys its shares back below
 * fair value, however cool the market is on it: a buyback never raises the fair value per share,
 * so it cannot lift the founder's score.
 * @param execution The buyback executed as a purchase against the float.
 * @param fair_value The company's fair value per share.
 * @return The average buyback price.
 */
SharePrice GetBuybackPrice(const TradeExecution &execution, SharePrice fair_value)
{
	const int64_t move = (execution.after - execution.before).base();
	const SharePrice fair_average = ClampSharePrice(fair_value + (move + 1) / 2);
	return std::max(execution.average_price, fair_average);
}

/**
 * Get the fewest new shares an IPO must sell: #STOCK_IPO_MIN_SIZE of the post-issue total.
 * @param existing_shares Shares outstanding before the IPO.
 * @return The smallest number of new shares.
 */
ShareCount GetMinIpoShares(ShareCount existing_shares)
{
	return ShareCount{MulDivSaturating(existing_shares.base(), STOCK_IPO_MIN_SIZE.base(), BASIS_POINTS_PER_UNIT - STOCK_IPO_MIN_SIZE.base(), Rounding::Up)};
}

/**
 * Get the most new shares an IPO may sell: #STOCK_IPO_MAX_SIZE of the post-issue total.
 * @param existing_shares Shares outstanding before the IPO.
 * @return The largest number of new shares.
 */
ShareCount GetMaxIpoShares(ShareCount existing_shares)
{
	return ShareCount{MulDivSaturating(existing_shares.base(), STOCK_IPO_MAX_SIZE.base(), BASIS_POINTS_PER_UNIT - STOCK_IPO_MAX_SIZE.base(), Rounding::Down)};
}

/**
 * Get the discount of a follow-on issue below fair value; it grows with the size of the issue.
 * @param new_shares Shares issued.
 * @param existing_shares Shares outstanding before the issue; must be positive.
 * @return The discount.
 */
BasisPoints GetIssueDiscount(ShareCount new_shares, ShareCount existing_shares)
{
	const int64_t size = MulDivSaturating(new_shares.base(), STOCK_ISSUE_DISCOUNT_PER_SIZE.base(), existing_shares.base(), Rounding::Up);
	return BasisPoints{static_cast<int32_t>(std::min<int64_t>(STOCK_ISSUE_DISCOUNT_BASE.base() + size, BASIS_POINTS_PER_UNIT - 1))};
}

/**
 * Get how many new shares a company may still issue this economy year.
 * @param allowance_base Shares outstanding at the start of the year (or at the IPO).
 * @param issued_this_year Shares already issued this year.
 * @return The remaining allowance; zero or more.
 */
ShareCount GetIssueAllowance(ShareCount allowance_base, ShareCount issued_this_year)
{
	const ShareCount allowance{MulDivSaturating(allowance_base.base(), STOCK_ISSUE_ALLOWANCE.base(), BASIS_POINTS_PER_UNIT, Rounding::Down)};
	return std::max(allowance - issued_this_year, ShareCount{0});
}

/**
 * Get the price an issue of new shares is priced from: the fair value, or the settled price where
 * the market is cool on the company. An issue into a cool market sells further below fair value and
 * dilutes the founder more; a warm market does not let an issue sell above fair value, so raising
 * the sentiment first (a dividend raise) and issuing then cannot take value from the public.
 * @param fair_value The issuer's fair value per share.
 * @param sentiment The issuer's whole market sentiment; zero for an IPO.
 * @return The reference price.
 */
SharePrice GetIssueReferencePrice(SharePrice fair_value, BasisPoints sentiment)
{
	return std::min(fair_value, GetSettledPrice(fair_value, sentiment));
}

/**
 * Price an issue of new shares to the public: at a discount to the reference price, less the underwriting fee.
 * @param reference_price The price the issue is priced from (GetIssueReferencePrice()).
 * @param discount The discount to the reference price.
 * @param new_shares Shares issued.
 * @return The terms of the issue.
 */
IssueTerms PriceIssue(SharePrice reference_price, BasisPoints discount, ShareCount new_shares)
{
	IssueTerms terms;
	terms.price = ClampSharePrice(ScaleSharePrice(reference_price, BASIS_POINTS_FULL - discount, Rounding::Down));
	terms.gross = GetSharesValue(new_shares, terms.price, Rounding::Down);
	terms.fee = ApplyBasisPoints(terms.gross, STOCK_UNDERWRITING_FEE, Rounding::Up);
	return terms;
}

/**
 * Get the dividend paid on a number of shares; every holder's amount is rounded down.
 * @param shares The shares held.
 * @param dividend The dividend per share.
 * @return The payout.
 */
Money GetDividendPayout(ShareCount shares, SharePrice dividend)
{
	return GetSharesValue(shares, dividend, Rounding::Down);
}

/**
 * Get the annual yield of a quarterly dividend at a share price.
 * @param dividend The dividend per share per quarter.
 * @param price The share price.
 * @return Four quarters' dividend as a share of the price, rounded to the nearest basis point; zero without a positive price.
 */
BasisPoints GetDividendYield(SharePrice dividend, SharePrice price)
{
	if (price <= 0) return BasisPoints{0};
	return ToBasisPoints(dividend.base() * STOCK_QUARTERS_PER_YEAR, price.base(), Rounding::Nearest);
}

/**
 * Get the share of a year's earnings a quarterly dividend pays out, annualised.
 * @param dividend The dividend per share per quarter.
 * @param shares The shares it is paid on.
 * @param annual_earnings The trailing annual earnings.
 * @return Four quarters' payout as a share of the earnings, rounded down, at most 100 %; zero without positive earnings (a dividend paid out of losses earns no record).
 */
BasisPoints GetDividendPayoutRatio(SharePrice dividend, ShareCount shares, Money annual_earnings)
{
	if (annual_earnings <= 0 || dividend <= 0) return BASIS_POINTS_NONE;
	const Money annual_payout = MulDivSaturating(static_cast<int64_t>(GetDividendPayout(shares, dividend)), STOCK_QUARTERS_PER_YEAR, 1, Rounding::Down);
	const BasisPoints ratio = ToBasisPoints(static_cast<int64_t>(annual_payout), static_cast<int64_t>(annual_earnings), Rounding::Down);
	return std::min(ratio, BASIS_POINTS_FULL);
}

/**
 * Check whether the trailing earnings cover a year of a dividend.
 * @param dividend The dividend per share per quarter.
 * @param shares The shares it is paid on.
 * @param annual_earnings The trailing annual earnings.
 * @return True when four quarters' payout is at most the earnings.
 */
bool IsDividendCoveredByEarnings(SharePrice dividend, ShareCount shares, Money annual_earnings)
{
	return Money{MulDivSaturating(static_cast<int64_t>(GetDividendPayout(shares, dividend)), STOCK_QUARTERS_PER_YEAR, 1, Rounding::Down)} <= annual_earnings;
}

/**
 * Get the largest dividend per share an amount pays for one quarter, e.g. the retained earnings
 * (what may be paid out) or the cash (what can be paid now).
 * @param amount The amount; nothing is paid out of a negative one.
 * @param shares The shares the dividend is paid on; must be positive.
 * @return The dividend, rounded down, so its payout never exceeds \a amount.
 */
SharePrice GetLargestDividendCovered(Money amount, ShareCount shares)
{
	if (amount <= 0) return SharePrice{0};
	return std::min(GetPricePerShare(amount, shares, Rounding::Down), STOCK_MAX_PRICE);
}

/**
 * Update a dividend record for one quarter. The quarter's dividend extends the record (if it is no
 * cut), and its payout ratio enters the record's average; a cut (a lower dividend than last time, or
 * none after one) or a missed dividend (declared but not affordable) ends the record.
 * @param record The record before the quarter.
 * @param dividend The dividend per share declared for the quarter; zero for none.
 * @param paid Whether a declared dividend was paid; ignored without a dividend.
 * @param payout_ratio The share of the earnings the dividend pays out (GetDividendPayoutRatio()).
 * @return The record after the quarter.
 */
DividendRecord UpdateDividendRecord(const DividendRecord &record, SharePrice dividend, bool paid, BasisPoints payout_ratio)
{
	if (dividend <= 0) return {};

	DividendRecord next = record;
	if (!paid || dividend < record.last_paid) {
		next.streak = 0;
		next.payout = BASIS_POINTS_NONE;
		if (paid) next.last_paid = dividend;
		return next;
	}

	/* The running mean over the record; the counter stops at the full length, so older quarters weigh less from then on. */
	next.streak = static_cast<uint8_t>(std::min<int>(record.streak + 1, STOCK_DIVIDEND_RECORD_FULL_QUARTERS));
	next.payout = record.payout + BasisPoints{(payout_ratio - record.payout).base() / next.streak};
	next.last_paid = dividend;
	return next;
}

/**
 * Check whether a holding gives control: strictly more than half of the shares.
 * @param held The shares held.
 * @param total_shares The issuer's total shares.
 * @return True for a controlling stake.
 */
bool HasMergerControl(ShareCount held, ShareCount total_shares)
{
	return held.base() > total_shares.base() - held.base();
}

/**
 * Check whether a holder could win control by buying from the public float: its holding and the
 * float together are more than half of the shares.
 * @param held The holder's shares.
 * @param public_float The shares the public holds.
 * @param total_shares The issuer's total shares.
 * @return True when control is within reach.
 */
bool CouldWinControl(ShareCount held, ShareCount public_float, ShareCount total_shares)
{
	return HasMergerControl(held + public_float, total_shares);
}

/**
 * Get the fewest shares that make up a stake.
 * @param total_shares The issuer's total shares.
 * @param stake The stake.
 * @return The shares, rounded up.
 */
ShareCount GetSharesForStake(ShareCount total_shares, BasisPoints stake)
{
	return ShareCount{MulDivSaturating(total_shares.base(), stake.base(), BASIS_POINTS_PER_UNIT, Rounding::Up)};
}

/**
 * Get the threshold of a stake level.
 * @param level The level; not StakeLevel::None.
 * @return The share of the issuer the level starts at.
 */
BasisPoints GetStakeThreshold(StakeLevel level)
{
	assert(level > StakeLevel::None && level < StakeLevel::End);
	return _stock_stake_thresholds[to_underlying(level) - 1];
}

/**
 * Get a holding as a share of the issuer's shares, rounded down: a stake shown as 5.00 % has
 * reached the disclosure threshold. (A stake of exactly half shows as 50.00 % without control,
 * which takes strictly more; see GetStakeLevel().)
 * @param held The shares held.
 * @param total_shares The issuer's total shares.
 * @return The share; zero when there are no shares.
 */
BasisPoints GetStakeShare(ShareCount held, ShareCount total_shares)
{
	if (held <= 0 || total_shares <= 0) return BasisPoints{0};
	return ToBasisPoints(held.base(), total_shares.base(), Rounding::Down);
}

/**
 * Get the stake level of a holding.
 * @param held The shares held.
 * @param total_shares The issuer's total shares.
 * @return The level; StakeLevel::Control strictly above half, the others from their threshold on.
 */
StakeLevel GetStakeLevel(ShareCount held, ShareCount total_shares)
{
	if (held <= 0 || total_shares <= 0) return StakeLevel::None;
	if (HasMergerControl(held, total_shares)) return StakeLevel::Control;
	for (uint8_t level = to_underlying(StakeLevel::Tender); level > to_underlying(StakeLevel::None); level--) {
		/* Shares are capped at 10^12, so both products fit. */
		if (held.base() * BASIS_POINTS_PER_UNIT >= total_shares.base() * GetStakeThreshold(static_cast<StakeLevel>(level)).base()) return static_cast<StakeLevel>(level);
	}
	return StakeLevel::None;
}

/**
 * Get the price per share a merger pays the minority and the founder: the settled price or the
 * fair value, whichever is higher, plus #STOCK_MERGER_PREMIUM. Basing it on the fair value too
 * means a cool market lets nobody take a company over below its fair value.
 * @param settled_price The target's settled price.
 * @param fair_value The target's fair value per share.
 * @return The merger price.
 */
SharePrice GetMergerPrice(SharePrice settled_price, SharePrice fair_value)
{
	return ClampSharePrice(ScaleSharePrice(std::max(settled_price, fair_value), BASIS_POINTS_FULL + STOCK_MERGER_PREMIUM, Rounding::Up));
}

/**
 * Get a founder's net worth, the score: banked fortune plus the founder shares at a price.
 * @param fortune The banked fortune.
 * @param founder_shares The founder shares.
 * @param price The settled price (StockIssuer::GetSettledPrice()): of a listed company its fair value times the sentiment, of an unlisted one the private value per share.
 * @return The net worth.
 */
Money GetFounderNetWorth(Money fortune, ShareCount founder_shares, SharePrice price)
{
	return fortune + GetFounderStakeValue(founder_shares, price);
}

/**
 * Get the value of a founder's shares, the part of the net worth that is not banked.
 * @param founder_shares The founder shares.
 * @param price The settled price (StockIssuer::GetSettledPrice()): of a listed company its fair value times the sentiment, of an unlisted one the private value per share.
 * @return The value; never negative.
 */
Money GetFounderStakeValue(ShareCount founder_shares, SharePrice price)
{
	return GetSharesValue(founder_shares, std::max(price, SharePrice{0}), Rounding::Down);
}

/**
 * Get the level the newspaper reports a stake at, given the level it last reported. A stake that
 * grows past a threshold is reported at once. A stake that shrinks keeps its reported level until
 * it is clearly below the threshold (#STOCK_NEWS_STAKE_HYSTERESIS), so a stake wobbling around a
 * threshold is announced once. Control is exact both ways: gaining or losing the right to merge is
 * always news.
 * @param held The shares held.
 * @param total_shares The issuer's total shares.
 * @param announced The level the newspaper reported last.
 * @return The level to report now; a change from \a announced is a newspaper item.
 */
StakeLevel GetAnnouncedStakeLevel(ShareCount held, ShareCount total_shares, StakeLevel announced)
{
	const StakeLevel actual = GetStakeLevel(held, total_shares);
	if (actual >= announced) return actual;

	const BasisPoints band_floor = BASIS_POINTS_FULL - STOCK_NEWS_STAKE_HYSTERESIS;
	for (uint8_t level = to_underlying(std::min(announced, StakeLevel::Tender)); level > to_underlying(actual); level--) {
		const BasisPoints floor = BasisPoints{static_cast<int32_t>(static_cast<int64_t>(GetStakeThreshold(static_cast<StakeLevel>(level)).base()) * band_floor.base() / BASIS_POINTS_PER_UNIT)};
		/* Shares are capped at 10^12, so both products fit. */
		if (held.base() * BASIS_POINTS_PER_UNIT >= total_shares.base() * floor.base()) return static_cast<StakeLevel>(level);
	}
	return actual;
}

/**
 * Check whether a change of a reported stake level makes a newspaper item. From
 * #STOCK_NEWS_MIN_THIRD_PARTY_LEVEL on, where a holder contends for control, every change is news.
 * Below it only a stake that grows, and only when it concerns the local company (its own stakes and
 * every stake in it): a rival buying into the player's company is a warning, a small investor
 * selling out again is not (a 25 year game had investors trading in and out at 5 % a dozen times).
 * @param before The level reported before.
 * @param after The level to report now.
 * @param concerns_local_company Whether the holder or the issuer is the local company.
 * @return True when the change is news.
 */
bool IsStakeNewsworthy(StakeLevel before, StakeLevel after, bool concerns_local_company)
{
	if (before == after) return false;
	if (std::max(before, after) >= STOCK_NEWS_MIN_THIRD_PARTY_LEVEL) return true;
	return concerns_local_company && after > before;
}

/**
 * Append a sample to a price series, dropping the oldest sample when it is full.
 * @param series The series, oldest sample first.
 * @param sample The new sample.
 * @param capacity Most samples the series keeps; positive.
 */
void AppendPriceSample(std::vector<SharePrice> &series, SharePrice sample, size_t capacity)
{
	while (series.size() >= capacity) series.erase(series.begin());
	series.push_back(sample);
}
