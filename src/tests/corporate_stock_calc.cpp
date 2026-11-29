/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file corporate_stock_calc.cpp Tests of the stock exchange formulas: valuation, price dynamics, trade execution, issues, dividends and stakes. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../corporate/stock_calc.h"

#include "../safeguards.h"

/** One pound as a share price. */
static constexpr SharePrice ONE_POUND{SHARE_PRICE_SCALE};

/**
 * Make a share price from pounds and millionths.
 * @param pounds Whole pounds.
 * @param millionths Millionths of a pound.
 * @return The price.
 */
static constexpr SharePrice Pounds(int64_t pounds, int64_t millionths = 0)
{
	return SharePrice{pounds * SHARE_PRICE_SCALE + millionths};
}

/**
 * Make valuation inputs with a neutral record and trend.
 * @param book Book value.
 * @param earnings Annual earnings.
 * @param shares Shares outstanding.
 * @return The inputs at a 12x market multiple.
 */
static ValuationInputs MakeInputs(Money book, Money earnings, int64_t shares = 10'000)
{
	ValuationInputs inputs;
	inputs.book_value = book;
	inputs.earnings.annual = earnings;
	inputs.market_multiple = BasisPoints{120'000};
	inputs.shares = ShareCount{shares};
	return inputs;
}

TEST_CASE("Stock calc - conversions keep precision and saturate", "[corporate]")
{
	CHECK(GetSharesValue(ShareCount{3}, Pounds(5, 500'000), Rounding::Down) == 16);
	CHECK(GetSharesValue(ShareCount{3}, Pounds(5, 500'000), Rounding::Up) == 17);
	CHECK(GetPricePerShare(10, ShareCount{3}, Rounding::Down) == SharePrice{3'333'333});
	CHECK(GetPricePerShare(10, ShareCount{3}, Rounding::Up) == SharePrice{3'333'334});

	/* The largest share count at the highest price does not fit in Money: it saturates instead of wrapping. */
	CHECK(GetSharesValue(STOCK_MAX_TOTAL_SHARES, STOCK_MAX_PRICE, Rounding::Down) == Money::max());
	CHECK(GetPricePerShare(Money::max(), ShareCount{1}, Rounding::Down) == SharePrice{std::numeric_limits<int64_t>::max()});
	CHECK(ClampSharePrice(SharePrice{-5}) == STOCK_MIN_PRICE);
	CHECK(ClampSharePrice(SharePrice{std::numeric_limits<int64_t>::max()}) == STOCK_MAX_PRICE);
}

TEST_CASE("Stock calc - fair value is book value plus weighted earnings value", "[corporate]")
{
	/* 1M book + 60 % of 200k * 12 = 1M + 1.44M. */
	const Valuation valuation = ValueCompany(MakeInputs(1'000'000, 200'000));
	CHECK(valuation.multiple == BasisPoints{120'000});
	CHECK(valuation.fair_equity == 2'440'000);
	CHECK(valuation.fair_value == Pounds(244));

	/* Losses add no earnings value; the book value remains. */
	CHECK(ValueCompany(MakeInputs(1'000'000, -500'000)).fair_equity == 1'000'000);
	CHECK(ValueCompany(MakeInputs(1'000'000, 0)).fair_equity == 1'000'000);

	/* Negative equity is worth nothing, but a share never costs less than the lowest price. */
	const Valuation broke = ValueCompany(MakeInputs(-5'000'000, 100'000));
	CHECK(broke.fair_equity == 0);
	CHECK(broke.fair_value == STOCK_MIN_PRICE);

	/* Huge values saturate instead of overflowing. */
	CHECK(ValueCompany(MakeInputs(Money::max(), Money::max(), 1)).fair_value == STOCK_MAX_PRICE);
}

TEST_CASE("Stock calc - fair value is monotonic and moves one to one with cash", "[corporate]")
{
	Money previous = -1;
	for (Money earnings = -1'000'000; earnings <= 5'000'000; earnings += 250'000) {
		const Money equity = ValueCompany(MakeInputs(2'000'000, earnings)).fair_equity;
		CHECK(equity >= previous);
		previous = equity;
	}
	previous = -1;
	for (Money book = -3'000'000; book <= 3'000'000; book += 100'000) {
		const Money equity = ValueCompany(MakeInputs(book, 300'000)).fair_equity;
		CHECK(equity >= previous);
		previous = equity;
	}
	/* Money paid out (or in) changes the fair equity by exactly that amount, so dividends and issues are value-neutral. */
	for (Money paid : {Money{1}, Money{12'345}, Money{999'999}}) {
		CHECK(ValueCompany(MakeInputs(4'000'000, 300'000)).fair_equity - ValueCompany(MakeInputs(4'000'000 - paid, 300'000)).fair_equity == paid);
	}
}

TEST_CASE("Stock calc - a private company is worth its fair value less a discount on the earnings value", "[corporate]")
{
	/* 1M book + 1.44M earnings value, of which the private discount is taken off. */
	const Valuation valuation = ValueCompany(MakeInputs(1'000'000, 200'000));
	CHECK(GetEarningsValue(valuation.annual_earnings, valuation.multiple) == 1'440'000);
	const Money discount = ApplyBasisPoints(1'440'000, STOCK_PRIVATE_COMPANY_DISCOUNT, Rounding::Up);
	CHECK(discount > 0);
	CHECK(GetPrivateEquityValue(valuation) == 1'000'000 + 1'440'000 - discount);
	CHECK(GetPrivateValuePerShare(valuation, ShareCount{10'000}) == GetPricePerShare(1'000'000 + 1'440'000 - discount, ShareCount{10'000}, Rounding::Down));

	/* Without earnings the book value counts in full; negative equity is worth nothing, not even a penny a share. */
	CHECK(GetPrivateEquityValue(ValueCompany(MakeInputs(1'000'000, -500'000))) == 1'000'000);
	CHECK(GetPrivateEquityValue(ValueCompany(MakeInputs(-5'000'000, 100'000))) == 0);
	CHECK(GetPrivateValuePerShare(ValueCompany(MakeInputs(-5'000'000, 100'000)), ShareCount{10'000}) == 0);

	/* Never above the fair equity, monotonic, and one to one with cash, so a dividend or an injection leaves the founder's net worth unchanged. */
	Money previous = -1;
	for (Money earnings = -1'000'000; earnings <= 5'000'000; earnings += 250'000) {
		const Valuation v = ValueCompany(MakeInputs(2'000'000, earnings));
		const Money value = GetPrivateEquityValue(v);
		CHECK(value <= v.fair_equity);
		CHECK(value >= previous);
		previous = value;
	}
	for (Money paid : {Money{1}, Money{12'345}, Money{999'999}}) {
		CHECK(GetPrivateEquityValue(ValueCompany(MakeInputs(4'000'000, 300'000))) - GetPrivateEquityValue(ValueCompany(MakeInputs(4'000'000 - paid, 300'000))) == paid);
	}
	/* Saturates instead of overflowing. */
	CHECK(GetPrivateEquityValue(ValueCompany(MakeInputs(Money::max(), Money::max(), 1))) == Money::max());
}

TEST_CASE("Stock calc - multiple adjustments and extension points", "[corporate]")
{
	ValuationInputs inputs = MakeInputs(0, 1'000'000);
	CHECK(GetEffectiveMultiple(inputs) == BasisPoints{120'000});

	/* Profit trend: doubled profit lifts by the sensitivity (25 %), a collapse is capped at -20 %. */
	inputs.earnings.previous = 500'000;
	CHECK(GetProfitTrendAdjustment(inputs.earnings) == BasisPoints{2'000}); // 100 % growth * 25 % = 25 %, capped at 20 %
	inputs.earnings.previous = 800'000;
	CHECK(GetProfitTrendAdjustment(inputs.earnings) == BasisPoints{625}); // 25 % growth * 25 %
	inputs.earnings.previous = 10'000'000;
	CHECK(GetProfitTrendAdjustment(inputs.earnings) == BasisPoints{-STOCK_TREND_MAX_ADJUSTMENT.base()});
	inputs.earnings.previous = -1;
	CHECK(GetProfitTrendAdjustment(inputs.earnings) == STOCK_TREND_MAX_ADJUSTMENT);
	inputs.earnings.previous = std::nullopt;

	/* Dividend record. */
	inputs.dividend_record.streak = 5;
	CHECK(GetEffectiveMultiple(inputs) == BasisPoints{126'000});
	inputs.dividend_record.streak = 200;
	CHECK(GetDividendRecordAdjustment(inputs.dividend_record) == BasisPoints{STOCK_DIVIDEND_STREAK_MAX * STOCK_DIVIDEND_STREAK_BONUS.base()});
	inputs.dividend_record = {};
	inputs.dividend_record.penalty_quarters = 1;
	CHECK(GetEffectiveMultiple(inputs) == BasisPoints{102'000});
	inputs.dividend_record = {};

	/* Credit rating and reputation hooks shift the multiple; the result stays within its bounds. */
	inputs.credit_adjustment = BasisPoints{-1'000};
	inputs.reputation_adjustment = BasisPoints{500};
	CHECK(GetEffectiveMultiple(inputs) == BasisPoints{114'000});
	inputs.credit_adjustment = BasisPoints{-20'000};
	CHECK(GetEffectiveMultiple(inputs) == STOCK_MIN_MULTIPLE);
	inputs.credit_adjustment = BasisPoints{100'000};
	CHECK(GetEffectiveMultiple(inputs) == STOCK_MAX_MULTIPLE);
}

TEST_CASE("Stock calc - valuation earnings leave out the exchange's own flows", "[corporate]")
{
	CompanyFundamentals fundamentals;
	fundamentals.quarterly_profit = {100, 100, 100, 100, 50, 50, 50, 50};
	fundamentals.quarters = 8;

	/* [0] is the quarter in progress; [1..8] line up with the quarterly profits. Dividends received of 30 in the last quarter are taken out, fees of 10 five quarters ago put back. */
	std::array<Money, STOCK_PROFIT_QUARTERS + 1> adjustments{};
	adjustments[0] = 999;
	adjustments[1] = -30;
	adjustments[5] = 10;
	ValuationEarnings earnings = GetValuationEarnings(fundamentals, adjustments);
	CHECK(earnings.annual == 370);
	REQUIRE(earnings.previous.has_value());
	CHECK(*earnings.previous == 210);

	/* A young company is annualised and has no trend yet. */
	fundamentals.quarters = 2;
	earnings = GetValuationEarnings(fundamentals, adjustments);
	CHECK(earnings.annual == 340); // (70 + 100) * 4 / 2
	CHECK_FALSE(earnings.previous.has_value());

	fundamentals.quarters = 0;
	CHECK(GetValuationEarnings(fundamentals, adjustments).annual == 0);
}

TEST_CASE("Stock calc - daily price step converges and keeps precision", "[corporate]")
{
	/* A five pound share moves by exactly half a percent with half a percent of noise. */
	CHECK(StepBasePrice(Pounds(5), Pounds(5), BasisPoints{50}) == Pounds(5, 25'000));
	CHECK(StepBasePrice(Pounds(5), Pounds(5), BasisPoints{-50}) == Pounds(4, 975'000));

	/* It closes 5 % of the gap to fair value. */
	CHECK(StepBasePrice(Pounds(100), Pounds(200), BasisPoints{0}) == Pounds(105));
	CHECK(StepBasePrice(Pounds(200), Pounds(100), BasisPoints{0}) == Pounds(195));

	/* Even a penny share moves by half a percent. */
	CHECK(StepBasePrice(STOCK_MIN_PRICE, STOCK_MIN_PRICE, BasisPoints{50}) == STOCK_MIN_PRICE + STOCK_MIN_PRICE.base() / 200);
	CHECK(StepBasePrice(STOCK_MIN_PRICE, STOCK_MIN_PRICE, BasisPoints{-200}) == STOCK_MIN_PRICE);

	/* At the top the price saturates. */
	CHECK(StepBasePrice(STOCK_MAX_PRICE, STOCK_MAX_PRICE, BasisPoints{200}) == STOCK_MAX_PRICE);
	CHECK(StepBasePrice(STOCK_MAX_PRICE, STOCK_MIN_PRICE, BasisPoints{0}) < STOCK_MAX_PRICE);

	/* Quarterly results close a quarter of the gap at once. */
	CHECK(ReactToResults(Pounds(100), Pounds(200)) == Pounds(125));
}

TEST_CASE("Stock calc - daily noise covers its range", "[corporate]")
{
	const BasisPoints amplitude{200};
	CHECK(DrawDailyNoise(0, amplitude) == BasisPoints{-amplitude.base()});
	CHECK(DrawDailyNoise(UINT32_MAX, amplitude) == amplitude);
	CHECK(DrawDailyNoise(0x8000'0000, amplitude) == BasisPoints{0});
	CHECK(DrawDailyNoise(12345, BasisPoints{0}) == BasisPoints{0});

	/* Bad times are more volatile than good ones. */
	CHECK(GetDailyNoiseAmplitude(ClimatePhase::Depression) > GetDailyNoiseAmplitude(ClimatePhase::Expansion));
	CHECK(GetDailyNoiseAmplitude(ClimatePhase::Recession) > GetDailyNoiseAmplitude(ClimatePhase::Boom));
}

TEST_CASE("Stock calc - order pressure fades and stays bounded", "[corporate]")
{
	SharePrice pressure = Pounds(10);
	for (int day = 0; day < 200; day++) pressure = DecayOrderPressure(pressure);
	CHECK(pressure == 0);
	CHECK(DecayOrderPressure(Pounds(10)) == Pounds(8));
	CHECK(DecayOrderPressure(Pounds(-10)) == Pounds(-8));

	CHECK(ClampOrderPressure(Pounds(500), Pounds(100)) == Pounds(100));
	CHECK(ClampOrderPressure(Pounds(-500), Pounds(100)) == Pounds(-50));
	CHECK(GetMarketPrice(Pounds(100), Pounds(-20)) == Pounds(80));
}

TEST_CASE("Stock calc - trades move the price by size over float", "[corporate]")
{
	/* Buying 10 % of a float of 10'000 at 100 pounds moves the price by 50 % * 1000 / 10'000 = 5 %. */
	const TradeExecution buy = ExecuteAgainstFloat(Pounds(100), SharePrice{0}, ShareCount{1'000}, ShareCount{10'000}, StockTradeAction::Buy);
	CHECK(buy.before == Pounds(100));
	CHECK(buy.after == Pounds(105));
	CHECK(buy.average_price == Pounds(102, 500'000));
	CHECK(buy.value == 102'500);
	CHECK(buy.fee == 1'025);

	/* Selling counts the sold shares as part of the float. */
	const TradeExecution sell = ExecuteAgainstFloat(Pounds(100), SharePrice{0}, ShareCount{1'000}, ShareCount{9'000}, StockTradeAction::Sell);
	CHECK(sell.after == Pounds(95));
	CHECK(sell.value == 97'500);

	/* Rounding: buyers pay up, sellers receive down, fees round up. */
	const TradeExecution tiny = ExecuteAgainstFloat(Pounds(1, 1), SharePrice{0}, ShareCount{1}, ShareCount{1'000'000}, StockTradeAction::Buy);
	CHECK(tiny.after > tiny.before);
	CHECK(tiny.value == 2);
	CHECK(tiny.fee == 1);
}

TEST_CASE("Stock calc - a round trip never ends above its start, and splitting never pays", "[corporate]")
{
	for (int64_t shares : {1, 7, 250, 1'000, 4'999}) {
		for (int64_t pressure_pounds : {-40, 0, 30, 99}) {
			const SharePrice base = Pounds(100);
			const ShareCount float_shares{5'000};
			const TradeExecution buy = ExecuteAgainstFloat(base, Pounds(pressure_pounds), ShareCount{shares}, float_shares, StockTradeAction::Buy);
			const TradeExecution sell = ExecuteAgainstFloat(base, buy.order_pressure, ShareCount{shares}, float_shares - ShareCount{shares}, StockTradeAction::Sell);
			CHECK(sell.after <= buy.before);
			/* Before fees the round trip already loses or breaks even; the fees come on top. */
			CHECK(sell.value <= buy.value);
			CHECK(sell.value - sell.fee - (buy.value + buy.fee) <= -(buy.fee + sell.fee));
		}
	}

	/* Ten small purchases move the price at least as much as one large one. */
	SharePrice pressure{0};
	ShareCount float_shares{10'000};
	for (int i = 0; i < 10; i++) {
		pressure = ExecuteAgainstFloat(Pounds(50), pressure, ShareCount{100}, float_shares, StockTradeAction::Buy).order_pressure;
		float_shares -= ShareCount{100};
	}
	const TradeExecution single = ExecuteAgainstFloat(Pounds(50), SharePrice{0}, ShareCount{1'000}, ShareCount{10'000}, StockTradeAction::Buy);
	CHECK(pressure >= single.order_pressure);
}

TEST_CASE("Stock calc - a buyback never pays less than fair value", "[corporate]")
{
	/* The market was pushed down to 60; fair value is 100. */
	const TradeExecution execution = ExecuteAgainstFloat(Pounds(100), Pounds(-40), ShareCount{500}, ShareCount{5'000}, StockTradeAction::Buy);
	CHECK(execution.average_price < Pounds(100));
	const SharePrice price = GetBuybackPrice(execution, Pounds(100));
	CHECK(price >= Pounds(100));
	CHECK(price == Pounds(100) + (execution.after - execution.before + 1).base() / 2);
	/* Above fair value the market price applies. */
	const TradeExecution high = ExecuteAgainstFloat(Pounds(150), SharePrice{0}, ShareCount{500}, ShareCount{5'000}, StockTradeAction::Buy);
	CHECK(GetBuybackPrice(high, Pounds(100)) == high.average_price);
}

TEST_CASE("Stock calc - IPO size bounds are exact", "[corporate]")
{
	for (int64_t existing : {1, 10'000, 12'345, 999'999'999}) {
		const ShareCount base{existing};
		const ShareCount min = GetMinIpoShares(base);
		const ShareCount max = GetMaxIpoShares(base);
		/* min is the smallest count reaching 5 % of the post-issue total, max the largest staying within 40 %. */
		CHECK(min.base() * BASIS_POINTS_PER_UNIT >= STOCK_IPO_MIN_SIZE.base() * (existing + min.base()));
		CHECK((min.base() - 1) * BASIS_POINTS_PER_UNIT < STOCK_IPO_MIN_SIZE.base() * (existing + min.base() - 1));
		CHECK(max.base() * BASIS_POINTS_PER_UNIT <= STOCK_IPO_MAX_SIZE.base() * (existing + max.base()));
		CHECK((max.base() + 1) * BASIS_POINTS_PER_UNIT > STOCK_IPO_MAX_SIZE.base() * (existing + max.base() + 1));
	}
	CHECK(GetMinIpoShares(STOCK_FOUNDER_SHARES) == ShareCount{527});
	CHECK(GetMaxIpoShares(STOCK_FOUNDER_SHARES) == ShareCount{6'666});
}

TEST_CASE("Stock calc - issue terms", "[corporate]")
{
	/* The follow-on discount grows with the size of the issue. */
	CHECK(GetIssueDiscount(ShareCount{1}, ShareCount{10'000}) == BasisPoints{501});
	CHECK(GetIssueDiscount(ShareCount{2'000}, ShareCount{10'000}) == BasisPoints{1'000});
	CHECK(GetIssueDiscount(ShareCount{1'000}, ShareCount{10'000}) < GetIssueDiscount(ShareCount{2'000}, ShareCount{10'000}));

	CHECK(GetIssueAllowance(ShareCount{10'000}, ShareCount{0}) == ShareCount{2'000});
	CHECK(GetIssueAllowance(ShareCount{10'000}, ShareCount{1'500}) == ShareCount{500});
	CHECK(GetIssueAllowance(ShareCount{10'000}, ShareCount{6'000}) == ShareCount{0});

	const IssueTerms ipo = PriceIssue(Pounds(100), STOCK_IPO_DISCOUNT, ShareCount{1'000});
	CHECK(ipo.price == Pounds(90));
	CHECK(ipo.gross == 90'000);
	CHECK(ipo.fee == 2'700);
	/* The offer price never drops below the lowest share price. */
	CHECK(PriceIssue(STOCK_MIN_PRICE, STOCK_IPO_DISCOUNT, ShareCount{1}).price == STOCK_MIN_PRICE);
}

TEST_CASE("Stock calc - dividend record", "[corporate]")
{
	const SharePrice price = Pounds(100);
	DividendRecord record;

	/* Paying 0.25 % per quarter (1 % a year) builds the streak. */
	for (int quarter = 1; quarter <= 10; quarter++) {
		record = UpdateDividendRecord(record, Pounds(0, 250'000), true, price);
		CHECK(record.streak == std::min(quarter, static_cast<int>(STOCK_DIVIDEND_STREAK_MAX)));
	}
	CHECK(record.last_paid == Pounds(0, 250'000));

	/* A token dividend neither builds the streak nor, at the same level, counts as a cut. */
	DividendRecord token = UpdateDividendRecord({}, SharePrice{1}, true, price);
	CHECK(token.streak == 0);
	CHECK(token.penalty_quarters == 0);

	/* A cut resets the streak and is remembered for two quarters. */
	record = UpdateDividendRecord(record, Pounds(0, 100'000), true, price);
	CHECK(record.streak == 0);
	CHECK(record.penalty_quarters == STOCK_DIVIDEND_CUT_PENALTY_QUARTERS);

	/* A miss is remembered for four quarters and keeps the last paid level. */
	record = UpdateDividendRecord(record, Pounds(0, 100'000), false, price);
	CHECK(record.penalty_quarters == STOCK_DIVIDEND_MISS_PENALTY_QUARTERS);
	CHECK(record.last_paid == Pounds(0, 100'000));

	/* Stopping the dividend is a cut too; penalties age by a quarter. */
	record = UpdateDividendRecord(record, SharePrice{0}, false, price);
	CHECK(record.penalty_quarters == STOCK_DIVIDEND_MISS_PENALTY_QUARTERS - 1);
	CHECK(record.last_paid == 0);
	for (int quarter = 0; quarter < 5; quarter++) record = UpdateDividendRecord(record, SharePrice{0}, false, price);
	CHECK(record == DividendRecord{});
}

TEST_CASE("Stock calc - stake thresholds", "[corporate]")
{
	const ShareCount total{10'000};
	CHECK(GetStakeLevel(ShareCount{499}, total) == StakeLevel::None);
	CHECK(GetStakeLevel(ShareCount{500}, total) == StakeLevel::Disclosure);
	CHECK(GetStakeLevel(ShareCount{999}, total) == StakeLevel::Disclosure);
	CHECK(GetStakeLevel(ShareCount{1'000}, total) == StakeLevel::Insider);
	CHECK(GetStakeLevel(ShareCount{2'500}, total) == StakeLevel::Tender);
	/* Control needs strictly more than half. */
	CHECK(GetStakeLevel(ShareCount{5'000}, total) == StakeLevel::Tender);
	CHECK(GetStakeLevel(ShareCount{5'001}, total) == StakeLevel::Control);
	CHECK_FALSE(HasMergerControl(ShareCount{5'000}, total));
	CHECK(HasMergerControl(ShareCount{5'001}, total));
	CHECK(GetStakeLevel(ShareCount{0}, ShareCount{0}) == StakeLevel::None);
	CHECK(GetStakeLevel(STOCK_MAX_TOTAL_SHARES, STOCK_MAX_TOTAL_SHARES) == StakeLevel::Control);
}

TEST_CASE("Stock calc - merger price and net worth", "[corporate]")
{
	CHECK(GetMergerPrice(Pounds(100), Pounds(80)) == Pounds(115));
	CHECK(GetMergerPrice(Pounds(60), Pounds(80)) == Pounds(92));
	CHECK(GetMergerPrice(STOCK_MAX_PRICE, STOCK_MAX_PRICE) == STOCK_MAX_PRICE);

	CHECK(GetFounderNetWorth(1'000, ShareCount{10'000}, Pounds(2, 500'000)) == 26'000);
	CHECK(GetFounderNetWorth(1'000, ShareCount{10'000}, SharePrice{-5}) == 1'000);
	CHECK(GetBookValuePerShare(-1'000'000, ShareCount{10'000}) == 0);
	CHECK(GetBookValuePerShare(10'000, ShareCount{10'000}) == ONE_POUND);
}

TEST_CASE("Stock calc - price history keeps its capacity", "[corporate]")
{
	std::vector<SharePrice> series;
	for (int64_t i = 1; i <= 10; i++) AppendPriceSample(series, SharePrice{i}, 4);
	REQUIRE(series.size() == 4);
	CHECK(series.front() == SharePrice{7});
	CHECK(series.back() == SharePrice{10});
}

TEST_CASE("Stock calc - stake shares, dividend yield and the founder's stake value", "[corporate]")
{
	/* Rounded down, so a stake shown at a threshold has reached it. */
	CHECK(GetStakeShare(ShareCount{499}, ShareCount{10'000}) == BasisPoints{499});
	CHECK(GetStakeShare(ShareCount{1}, ShareCount{3}) == BasisPoints{3'333});
	CHECK(GetStakeShare(ShareCount{2}, ShareCount{3}) == BasisPoints{6'666});
	CHECK(GetStakeShare(ShareCount{0}, ShareCount{3}) == BasisPoints{0});
	CHECK(GetStakeShare(ShareCount{5}, ShareCount{0}) == BasisPoints{0});
	CHECK(GetStakeShare(STOCK_MAX_TOTAL_SHARES, STOCK_MAX_TOTAL_SHARES) == BASIS_POINTS_FULL);

	/* Four quarters of 0.25 on a price of 10 is 10 %. */
	CHECK(GetDividendYield(Pounds(0, 250'000), Pounds(10)) == BasisPoints{1'000});
	CHECK(GetDividendYield(Pounds(1), SharePrice{0}) == BasisPoints{0});
	CHECK(GetDividendYield(SharePrice{0}, Pounds(10)) == BasisPoints{0});

	/* Net worth is exactly fortune plus stake value. */
	for (const SharePrice price : {Pounds(2, 500'000), SharePrice{-5}, SharePrice{1}, STOCK_MAX_PRICE}) {
		CHECK(GetFounderNetWorth(1'000, ShareCount{10'000}, price) == 1'000 + GetFounderStakeValue(ShareCount{10'000}, price));
	}
	CHECK(GetFounderStakeValue(ShareCount{10'000}, SharePrice{-5}) == 0);
}

TEST_CASE("Stock calc - the newspaper reports a stake once per threshold", "[corporate]")
{
	const ShareCount total{10'000};
	/* Growing past a threshold is reported at once, also several thresholds at a time. */
	CHECK(GetAnnouncedStakeLevel(ShareCount{500}, total, StakeLevel::None) == StakeLevel::Disclosure);
	CHECK(GetAnnouncedStakeLevel(ShareCount{2'600}, total, StakeLevel::None) == StakeLevel::Tender);
	CHECK(GetAnnouncedStakeLevel(ShareCount{5'001}, total, StakeLevel::Disclosure) == StakeLevel::Control);

	/* Falling below a reported threshold is reported only below 80 % of it: 10 % holds down to 8 %. */
	CHECK(GetAnnouncedStakeLevel(ShareCount{999}, total, StakeLevel::Insider) == StakeLevel::Insider);
	CHECK(GetAnnouncedStakeLevel(ShareCount{800}, total, StakeLevel::Insider) == StakeLevel::Insider);
	CHECK(GetAnnouncedStakeLevel(ShareCount{799}, total, StakeLevel::Insider) == StakeLevel::Disclosure);
	CHECK(GetAnnouncedStakeLevel(ShareCount{400}, total, StakeLevel::Disclosure) == StakeLevel::Disclosure);
	CHECK(GetAnnouncedStakeLevel(ShareCount{399}, total, StakeLevel::Disclosure) == StakeLevel::None);
	CHECK(GetAnnouncedStakeLevel(ShareCount{0}, total, StakeLevel::Tender) == StakeLevel::None);
	/* A big fall lands on the highest level still held within its band. */
	CHECK(GetAnnouncedStakeLevel(ShareCount{2'000}, total, StakeLevel::Tender) == StakeLevel::Tender);
	CHECK(GetAnnouncedStakeLevel(ShareCount{850}, total, StakeLevel::Tender) == StakeLevel::Insider);
	CHECK(GetAnnouncedStakeLevel(ShareCount{450}, total, StakeLevel::Tender) == StakeLevel::Disclosure);

	/* Control is exact both ways: losing the right to merge is always news. */
	CHECK(GetAnnouncedStakeLevel(ShareCount{5'000}, total, StakeLevel::Control) == StakeLevel::Tender);
	CHECK(GetAnnouncedStakeLevel(ShareCount{2'100}, total, StakeLevel::Control) == StakeLevel::Tender);
	CHECK(GetAnnouncedStakeLevel(ShareCount{1'900}, total, StakeLevel::Control) == StakeLevel::Insider);

	/* A stake wobbling around a threshold, in steps of a tenth of a percent, makes one report. */
	StakeLevel reported = StakeLevel::None;
	int reports = 0;
	for (int step = 0; step < 200; step++) {
		const int64_t held = 1'000 + (step % 2 == 0 ? 10 : -10) * (1 + step % 7);
		const StakeLevel next = GetAnnouncedStakeLevel(ShareCount{held}, total, reported);
		if (next != reported) reports++;
		reported = next;
	}
	CHECK(reports == 1);
	CHECK(reported == StakeLevel::Insider);

	/* Monotonic: a larger stake is never reported at a lower level. */
	for (const StakeLevel announced : {StakeLevel::None, StakeLevel::Disclosure, StakeLevel::Insider, StakeLevel::Tender, StakeLevel::Control}) {
		StakeLevel previous = StakeLevel::None;
		for (int64_t held = 0; held <= total.base(); held += 25) {
			const StakeLevel level = GetAnnouncedStakeLevel(ShareCount{held}, total, announced);
			CHECK(level >= previous);
			CHECK(level >= GetStakeLevel(ShareCount{held}, total));
			previous = level;
		}
	}
}

TEST_CASE("Stock calc - which stake reports are news", "[corporate]")
{
	/* A stake that concerns the local company is news as soon as it grows past the first threshold... */
	CHECK(IsStakeNewsworthy(StakeLevel::None, StakeLevel::Disclosure, true));
	CHECK(IsStakeNewsworthy(StakeLevel::Disclosure, StakeLevel::Insider, true));
	/* ... but a small stake that shrinks is not; from a contender for control on it is. */
	CHECK_FALSE(IsStakeNewsworthy(StakeLevel::Disclosure, StakeLevel::None, true));
	CHECK_FALSE(IsStakeNewsworthy(StakeLevel::Insider, StakeLevel::Disclosure, true));
	CHECK(IsStakeNewsworthy(StakeLevel::Tender, StakeLevel::Insider, true));
	CHECK(IsStakeNewsworthy(StakeLevel::Control, StakeLevel::Tender, true));
	/* Between other companies only from a contender for control on. */
	CHECK_FALSE(IsStakeNewsworthy(StakeLevel::None, StakeLevel::Disclosure, false));
	CHECK_FALSE(IsStakeNewsworthy(StakeLevel::Disclosure, StakeLevel::Insider, false));
	CHECK(IsStakeNewsworthy(StakeLevel::Insider, StakeLevel::Tender, false));
	CHECK(IsStakeNewsworthy(StakeLevel::Tender, StakeLevel::Insider, false));
	CHECK(IsStakeNewsworthy(StakeLevel::Control, StakeLevel::Tender, false));
	/* No change, no news. */
	CHECK_FALSE(IsStakeNewsworthy(StakeLevel::Control, StakeLevel::Control, true));
}
