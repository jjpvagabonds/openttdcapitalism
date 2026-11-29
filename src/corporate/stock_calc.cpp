/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file stock_calc.cpp Pure formulas of the stock exchange. */

#include "../stdafx.h"
#include "stock_calc.h"

#include "../safeguards.h"

/** Quarters in the trailing year of a valuation. */
static constexpr size_t TRAILING_QUARTERS = STOCK_PROFIT_QUARTERS / 2;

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
	auto adjusted = [&](size_t quarter) -> Money {
		const Money adjustment = quarter + 1 < profit_adjustments.size() ? profit_adjustments[quarter + 1] : Money{0};
		return fundamentals.quarterly_profit[quarter] + adjustment;
	};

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
 * Get the multiple adjustment for the dividend record: a bonus per quarter of the streak, a penalty while a cut or miss is remembered.
 * @param record The dividend record.
 * @return The adjustment.
 */
BasisPoints GetDividendRecordAdjustment(const DividendRecord &record)
{
	const int32_t streak = std::min(record.streak, STOCK_DIVIDEND_STREAK_MAX);
	const int32_t penalty = record.penalty_quarters > 0 ? STOCK_DIVIDEND_PENALTY.base() : 0;
	return BasisPoints{streak * STOCK_DIVIDEND_STREAK_BONUS.base() - penalty};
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

/**
 * Get the market price: the base price plus the order pressure of recent trades.
 * @param base_price The base price.
 * @param order_pressure The order pressure.
 * @return The market price, within the bounds of the exchange.
 */
SharePrice GetMarketPrice(SharePrice base_price, SharePrice order_pressure)
{
	return ClampSharePrice(base_price + order_pressure);
}

/**
 * Keep the order pressure within its bounds relative to the base price.
 * @param order_pressure The order pressure.
 * @param base_price The base price.
 * @return The pressure, between #STOCK_MIN_ORDER_PRESSURE and #STOCK_MAX_ORDER_PRESSURE of \a base_price.
 */
SharePrice ClampOrderPressure(SharePrice order_pressure, SharePrice base_price)
{
	return std::clamp(order_pressure, ScaleSharePrice(base_price, STOCK_MIN_ORDER_PRESSURE, Rounding::TowardZero), ScaleSharePrice(base_price, STOCK_MAX_ORDER_PRESSURE, Rounding::TowardZero));
}

/**
 * Let one day pass for the order pressure: it loses #STOCK_ORDER_PRESSURE_DECAY of its size.
 * @param order_pressure The order pressure.
 * @return The pressure a day later; rounded towards zero, so it eventually reaches zero.
 */
SharePrice DecayOrderPressure(SharePrice order_pressure)
{
	return SharePrice{MulDivSaturating(order_pressure.base(), BASIS_POINTS_PER_UNIT - STOCK_ORDER_PRESSURE_DECAY.base(), BASIS_POINTS_PER_UNIT, Rounding::TowardZero)};
}

/**
 * Get the largest daily random move of prices in a phase of the business cycle.
 * @param phase The phase; must be valid.
 * @return The amplitude.
 */
BasisPoints GetDailyNoiseAmplitude(ClimatePhase phase)
{
	assert(to_underlying(phase) < CLIMATE_PHASE_COUNT);
	return _stock_daily_noise[to_underlying(phase)];
}

/**
 * Draw the random move of a base price for one day.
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
 * Move a base price by one day: it closes #STOCK_DAILY_CONVERGENCE of the gap to the fair value and moves randomly.
 * @param base_price The base price.
 * @param fair_value The fair value per share.
 * @param noise The random move of the day, relative to the base price.
 * @return The base price of the next day, within the bounds of the exchange.
 */
SharePrice StepBasePrice(SharePrice base_price, SharePrice fair_value, BasisPoints noise)
{
	const int64_t pull = MulDivSaturating((fair_value - base_price).base(), STOCK_DAILY_CONVERGENCE.base(), BASIS_POINTS_PER_UNIT, Rounding::Nearest);
	const int64_t move = MulDivSaturating(base_price.base(), noise.base(), BASIS_POINTS_PER_UNIT, Rounding::Nearest);
	return ClampSharePrice(base_price + pull + move);
}

/**
 * Let the market react to quarterly results: the base price closes #STOCK_EARNINGS_REACTION of the gap to the new fair value at once.
 * @param base_price The base price.
 * @param fair_value The fair value per share after the results.
 * @return The new base price.
 */
SharePrice ReactToResults(SharePrice base_price, SharePrice fair_value)
{
	const int64_t jump = MulDivSaturating((fair_value - base_price).base(), STOCK_EARNINGS_REACTION.base(), BASIS_POINTS_PER_UNIT, Rounding::Nearest);
	return ClampSharePrice(base_price + jump);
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
 * Execute a trade against the public float. The price moves by
 * #STOCK_SLIPPAGE * shares / (float including the traded shares) of the market price, up for a
 * purchase and down for a sale, and the trade executes at the midpoint. The move is rounded away
 * from the trader's interest, so splitting a trade never moves the price less, and a purchase
 * followed by the sale of the same shares never ends above the price it started at.
 * @param base_price The issuer's base price.
 * @param order_pressure The issuer's order pressure.
 * @param shares Shares traded; must be positive.
 * @param public_float Shares held by the public before the trade; for a purchase at least \a shares.
 * @param side Whether the trader buys or sells.
 * @return The terms of the trade.
 */
TradeExecution ExecuteAgainstFloat(SharePrice base_price, SharePrice order_pressure, ShareCount shares, ShareCount public_float, StockTradeAction side)
{
	assert(shares > 0);
	const bool buy = side == StockTradeAction::Buy;
	const ShareCount float_with_trade = buy ? public_float : public_float + shares;
	assert(float_with_trade >= shares);

	TradeExecution execution;
	execution.before = GetMarketPrice(base_price, order_pressure);

	/* Both factors are bounded by the share cap: slippage * shares stays below 10^16. */
	const SharePrice move{MulDivSaturating(execution.before.base(), static_cast<int64_t>(STOCK_SLIPPAGE.base()) * shares.base(), static_cast<int64_t>(BASIS_POINTS_PER_UNIT) * float_with_trade.base(), Rounding::Up)};
	execution.order_pressure = ClampOrderPressure(buy ? order_pressure + move : order_pressure - move, base_price);
	execution.after = GetMarketPrice(base_price, execution.order_pressure);

	const int64_t midpoint_sum = execution.before.base() + execution.after.base();
	execution.average_price = SharePrice{buy ? (midpoint_sum + 1) / 2 : midpoint_sum / 2};
	execution.value = GetSharesValue(shares, execution.average_price, buy ? Rounding::Up : Rounding::Down);
	execution.fee = ApplyBasisPoints(execution.value, STOCK_BROKER_FEE, Rounding::Up);
	return execution;
}

/**
 * Get the average price of a buyback: that of a purchase against the float, but at least the fair
 * value plus half the trade's price move. A company therefore never buys its shares back below
 * fair value, however far the market price was pushed down before.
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
 * Price an issue of new shares to the public: at a discount to fair value, less the underwriting fee.
 * @param fair_value The issuer's fair value per share.
 * @param discount The discount to fair value.
 * @param new_shares Shares issued.
 * @return The terms of the issue.
 */
IssueTerms PriceIssue(SharePrice fair_value, BasisPoints discount, ShareCount new_shares)
{
	IssueTerms terms;
	terms.price = ClampSharePrice(ScaleSharePrice(fair_value, BASIS_POINTS_FULL - discount, Rounding::Down));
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
 * Update a dividend record for one quarter. A remembered penalty ages by a quarter; then the
 * quarter's dividend extends the streak (if not a cut and large enough to count), cuts it (a lower
 * dividend than last time, or none after one), or is missed (declared but not affordable).
 * @param record The record before the quarter.
 * @param dividend The dividend per share declared for the quarter; zero for none.
 * @param paid Whether a declared dividend was paid; ignored without a dividend.
 * @param price The share price the yield is measured against; must be positive.
 * @return The record after the quarter.
 */
DividendRecord UpdateDividendRecord(const DividendRecord &record, SharePrice dividend, bool paid, SharePrice price)
{
	DividendRecord next = record;
	if (next.penalty_quarters > 0) next.penalty_quarters--;

	if (dividend <= 0) {
		if (record.last_paid > 0) next.penalty_quarters = std::max(next.penalty_quarters, STOCK_DIVIDEND_CUT_PENALTY_QUARTERS);
		next.streak = 0;
		next.last_paid = SharePrice{0};
		return next;
	}

	if (!paid) {
		next.streak = 0;
		next.penalty_quarters = std::max(next.penalty_quarters, STOCK_DIVIDEND_MISS_PENALTY_QUARTERS);
		return next;
	}

	const BasisPoints annual_yield = ToBasisPoints(dividend.base() * STOCK_QUARTERS_PER_YEAR, price.base(), Rounding::Down);
	if (dividend < record.last_paid) {
		next.streak = 0;
		next.penalty_quarters = std::max(next.penalty_quarters, STOCK_DIVIDEND_CUT_PENALTY_QUARTERS);
	} else if (annual_yield >= STOCK_DIVIDEND_MIN_YIELD) {
		next.streak = static_cast<uint8_t>(std::min<int>(next.streak + 1, STOCK_DIVIDEND_STREAK_MAX));
	}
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
 * Get the price per share a merger pays the minority and the founder: the market price or the
 * fair value, whichever is higher, plus #STOCK_MERGER_PREMIUM. Basing it on the fair value too
 * means an acquirer gains nothing by pushing the market price down before the merger.
 * @param market_price The target's market price.
 * @param fair_value The target's fair value per share.
 * @return The merger price.
 */
SharePrice GetMergerPrice(SharePrice market_price, SharePrice fair_value)
{
	return ClampSharePrice(ScaleSharePrice(std::max(market_price, fair_value), BASIS_POINTS_FULL + STOCK_MERGER_PREMIUM, Rounding::Up));
}

/**
 * Get a founder's net worth, the score: banked fortune plus the founder shares at a price.
 * @param fortune The banked fortune.
 * @param founder_shares The founder shares.
 * @param price The market price of a listed company, the private value per share of an unlisted one (GetPrivateValuePerShare()).
 * @return The net worth.
 */
Money GetFounderNetWorth(Money fortune, ShareCount founder_shares, SharePrice price)
{
	return fortune + GetFounderStakeValue(founder_shares, price);
}

/**
 * Get the value of a founder's shares, the part of the net worth that is not banked.
 * @param founder_shares The founder shares.
 * @param price The market price of a listed company, the private value per share of an unlisted one (GetPrivateValuePerShare()).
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
