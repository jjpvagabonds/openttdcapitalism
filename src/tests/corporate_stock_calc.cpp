/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file corporate_stock_calc.cpp Tests of the stock exchange formulas: valuation, market sentiment, trade execution, issues, dividends and stakes. */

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

	/* Dividend record: a full record (three years, half the earnings paid out) earns the whole bonus. */
	inputs.dividend_record.streak = STOCK_DIVIDEND_RECORD_FULL_QUARTERS;
	inputs.dividend_record.payout = STOCK_DIVIDEND_RECORD_FULL_PAYOUT;
	CHECK(GetEffectiveMultiple(inputs) == BasisPoints{120'000 + 120'000 * STOCK_DIVIDEND_RECORD_MAX_BONUS.base() / BASIS_POINTS_PER_UNIT});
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

TEST_CASE("Stock calc - a dividend record is earned by length and payout; a token dividend buys almost nothing", "[corporate]")
{
	DividendRecord record;
	CHECK(GetDividendRecordAdjustment(record) == BasisPoints{0});

	/* The bonus grows with the length of the record, up to the full length. */
	record.payout = STOCK_DIVIDEND_RECORD_FULL_PAYOUT;
	BasisPoints previous{0};
	for (uint8_t streak = 1; streak <= STOCK_DIVIDEND_RECORD_FULL_QUARTERS; streak++) {
		record.streak = streak;
		CHECK(GetDividendRecordAdjustment(record) > previous);
		previous = GetDividendRecordAdjustment(record);
	}
	CHECK(previous == STOCK_DIVIDEND_RECORD_MAX_BONUS);

	/* ... and with the share of the earnings it pays out, up to the full payout. */
	record.streak = STOCK_DIVIDEND_RECORD_FULL_QUARTERS;
	record.payout = BasisPoints{STOCK_DIVIDEND_RECORD_FULL_PAYOUT.base() / 2};
	CHECK(GetDividendRecordAdjustment(record) == BasisPoints{STOCK_DIVIDEND_RECORD_MAX_BONUS.base() / 2});
	record.payout = BASIS_POINTS_FULL;
	CHECK(GetDividendRecordAdjustment(record) == STOCK_DIVIDEND_RECORD_MAX_BONUS);

	/* A token dividend: a 1 % yield of a company at 12 times earnings pays out 12 % of them. Before, three
	 * quarters of it earned 3 % on the multiple; now a full record of it earns less than 2 %, and a 0.1 %
	 * yield (1.2 % payout) less than 0.2 %: negligible. */
	const SharePrice price = Pounds(120);
	const Money earnings = 100'000;
	const ShareCount shares{10'000};
	const SharePrice token{SHARE_PRICE_SCALE * 3 / 100}; // 0.03 a quarter: 0.12 a year on 120, 0.1 %
	const BasisPoints token_payout = GetDividendPayoutRatio(token, shares, earnings);
	CHECK(token_payout == BasisPoints{120});
	DividendRecord token_record;
	for (int quarter = 0; quarter < 3 * STOCK_DIVIDEND_RECORD_FULL_QUARTERS; quarter++) token_record = UpdateDividendRecord(token_record, token, true, token_payout);
	CHECK(token_record.streak == STOCK_DIVIDEND_RECORD_FULL_QUARTERS);
	CHECK(GetDividendRecordAdjustment(token_record) < BasisPoints{20});
	CHECK(GetDividendYield(token, price) == BasisPoints{10});
	ValuationInputs inputs = MakeInputs(0, earnings);
	const BasisPoints bare = GetEffectiveMultiple(inputs);
	inputs.dividend_record = token_record;
	CHECK(GetEffectiveMultiple(inputs).base() - bare.base() <= bare.base() / 500); // at most 0.2 % on the multiple

	/* Losses earn no record credit: a dividend paid out of losses counts as no payout. */
	CHECK(GetDividendPayoutRatio(token, shares, -1) == BasisPoints{0});
	CHECK(GetDividendPayoutRatio(Pounds(1'000), shares, earnings) == BASIS_POINTS_FULL);
}

TEST_CASE("Stock calc - a dividend record: raises extend it, cuts and misses end it", "[corporate]")
{
	const SharePrice one = Pounds(1);
	DividendRecord record = UpdateDividendRecord({}, one, true, BasisPoints{4'000});
	CHECK(record.streak == 1);
	CHECK(record.payout == BasisPoints{4'000});
	CHECK(record.last_paid == one);

	/* A raise extends the record; the payout is the mean over it. */
	record = UpdateDividendRecord(record, Pounds(2), true, BasisPoints{2'000});
	CHECK(record.streak == 2);
	CHECK(record.payout == BasisPoints{3'000});

	/* The counter stops at the full length. */
	for (int quarter = 0; quarter < 30; quarter++) record = UpdateDividendRecord(record, Pounds(2), true, BasisPoints{3'000});
	CHECK(record.streak == STOCK_DIVIDEND_RECORD_FULL_QUARTERS);

	/* A cut ends the record, and so does a miss; a stop forgets the last dividend. */
	DividendRecord cut = UpdateDividendRecord(record, one, true, BasisPoints{1'500});
	CHECK(cut.streak == 0);
	CHECK(cut.payout == BasisPoints{0});
	CHECK(cut.last_paid == one);
	DividendRecord missed = UpdateDividendRecord(record, Pounds(2), false, BasisPoints{3'000});
	CHECK(missed.streak == 0);
	CHECK(missed.last_paid == Pounds(2));
	CHECK(UpdateDividendRecord(record, SharePrice{0}, false, BasisPoints{0}) == DividendRecord{});
	/* Resuming at the level paid before a miss is no cut. */
	CHECK(UpdateDividendRecord(missed, Pounds(2), true, BasisPoints{3'000}).streak == 1);
}

TEST_CASE("Stock calc - the settled price is the fair value times the sentiment", "[corporate]")
{
	CHECK(GetSettledPrice(Pounds(100), BasisPoints{0}) == Pounds(100));
	CHECK(GetSettledPrice(Pounds(100), BasisPoints{-1'250}) == Pounds(87, 500'000));
	CHECK(GetSettledPrice(Pounds(100), BasisPoints{800}) == Pounds(108));
	CHECK(GetSettledPrice(STOCK_MIN_PRICE, BasisPoints{-2'000}) == STOCK_MIN_PRICE);
	CHECK(GetSettledPrice(STOCK_MAX_PRICE, BasisPoints{2'000}) == STOCK_MAX_PRICE);

	/* The whole sentiment is mood plus news, within its bounds. */
	MarketSentiment sentiment;
	sentiment.mood = STOCK_SENTIMENT_MOOD_MAX;
	sentiment.news = STOCK_SENTIMENT_NEWS_MAX;
	CHECK(GetTotalSentiment(sentiment) == STOCK_SENTIMENT_MAX);
	sentiment.mood = BasisPoints{-300};
	sentiment.news = BasisPoints{100};
	CHECK(GetTotalSentiment(sentiment) == BasisPoints{-200});

	/* In words. */
	CHECK(GetSentimentLevel(BasisPoints{0}) == SentimentLevel::Neutral);
	CHECK(GetSentimentLevel(STOCK_SENTIMENT_WARM) == SentimentLevel::Warm);
	CHECK(GetSentimentLevel(BasisPoints{-STOCK_SENTIMENT_WARM.base()}) == SentimentLevel::Cool);
	CHECK(GetSentimentLevel(STOCK_SENTIMENT_ENTHUSIASTIC) == SentimentLevel::Enthusiastic);
	CHECK(GetSentimentLevel(BasisPoints{-STOCK_SENTIMENT_ENTHUSIASTIC.base()}) == SentimentLevel::Gloomy);

	/* An issue into a cool market is priced from the settled price, into a warm one from the fair value. */
	CHECK(GetIssueReferencePrice(Pounds(100), BasisPoints{-1'000}) == Pounds(90));
	CHECK(GetIssueReferencePrice(Pounds(100), BasisPoints{1'000}) == Pounds(100));
}

TEST_CASE("Stock calc - the sentiment moves within its bounds, fades and keeps its latest news", "[corporate]")
{
	CHECK(MoveSentimentPart(BasisPoints{1'990}, BasisPoints{50}, STOCK_SENTIMENT_MOOD_MAX) == STOCK_SENTIMENT_MOOD_MAX);
	CHECK(MoveSentimentPart(BasisPoints{-1'990}, BasisPoints{-50}, STOCK_SENTIMENT_MOOD_MAX) == BasisPoints{-STOCK_SENTIMENT_MOOD_MAX.base()});

	/* Each part fades by its own share a month, rounded to the nearest basis point. */
	CHECK(FadeSentimentPart(BasisPoints{1'000}, BasisPoints{300}) == BasisPoints{970});
	CHECK(FadeSentimentPart(BasisPoints{-1'000}, BasisPoints{300}) == BasisPoints{-970});
	CHECK(FadeSentimentPart(BasisPoints{0}, BasisPoints{300}) == BasisPoints{0});
	/* The news fades faster than the mood: half of it in about two years, of the mood in about ten. */
	BasisPoints news{1'000};
	BasisPoints mood{1'000};
	for (int month = 0; month < 24; month++) {
		news = FadeSentimentPart(news, STOCK_SENTIMENT_NEWS_REVERSION);
		mood = FadeSentimentPart(mood, STOCK_SENTIMENT_MOOD_REVERSION);
	}
	CHECK(news > BasisPoints{450});
	CHECK(news < BasisPoints{550});
	CHECK(mood > BasisPoints{850});

	/* The news is kept to explain the sentiment: the latest first, a few of them, none too old. */
	MarketSentiment sentiment;
	for (int i = 1; i <= 5; i++) RecordSentimentNews(sentiment, {SentimentNewsKind::EarningsAboveTrend, BasisPoints{i * 10}});
	CHECK(sentiment.news == BasisPoints{150});
	REQUIRE(sentiment.recent.size() == STOCK_SENTIMENT_NEWS_KEPT);
	CHECK(sentiment.recent.front().impact == BasisPoints{50});
	for (int month = 0; month <= STOCK_SENTIMENT_NEWS_MONTHS; month++) AdvanceSentimentMonth(sentiment);
	CHECK(sentiment.recent.empty());

	/* The expectation of the sentiment is its fading, month by month as the exchange fades it. */
	MarketSentiment expected;
	expected.mood = BasisPoints{-1'000};
	expected.news = BasisPoints{-500};
	MarketSentiment faded = expected;
	for (int month = 0; month < 12; month++) AdvanceSentimentMonth(faded);
	CHECK(GetExpectedSentiment(expected, 12) == GetTotalSentiment(faded));
	CHECK(GetExpectedSentiment(expected, 12) > GetTotalSentiment(expected));
}

TEST_CASE("Stock calc - news moves the sentiment in proportion, within bounds", "[corporate]")
{
	const SharePrice price = Pounds(100);
	/* A raise the earnings cover is welcome in proportion to the yield it adds: 0.25 a quarter on 100 is 1 % a year. */
	std::optional<SentimentNews> news = GetDividendNews(Pounds(1), Pounds(1, 250'000), true, price, true);
	REQUIRE(news.has_value());
	CHECK(news->kind == SentimentNewsKind::DividendRaised);
	CHECK(news->impact == BasisPoints{100});
	/* ... up to a limit; and a raise the earnings do not cover is not believed. */
	CHECK(GetDividendNews(SharePrice{0}, Pounds(10), true, price, true)->impact == STOCK_SENTIMENT_DIVIDEND_RAISE_MAX);
	CHECK_FALSE(GetDividendNews(Pounds(1), Pounds(2), true, price, false).has_value());
	/* A penny raise is no news: it would buy the sentiment for nothing. */
	CHECK_FALSE(GetDividendNews(Pounds(1), Pounds(1, 10'000), true, price, true).has_value());
	/* A cut costs a fixed amount plus the yield it takes, a stop too; a miss costs most. */
	news = GetDividendNews(Pounds(2), Pounds(1, 750'000), true, price, true);
	REQUIRE(news.has_value());
	CHECK(news->kind == SentimentNewsKind::DividendCut);
	CHECK(news->impact == BasisPoints{-STOCK_SENTIMENT_DIVIDEND_CUT_BASE.base() - 100});
	CHECK(GetDividendNews(Pounds(2), SharePrice{0}, false, price, true)->kind == SentimentNewsKind::DividendCut);
	CHECK(GetDividendNews(Pounds(50), SharePrice{0}, false, price, true)->impact == BasisPoints{-STOCK_SENTIMENT_DIVIDEND_CUT_MAX.base()});
	CHECK(GetDividendNews(Pounds(2), Pounds(2), false, price, true)->impact == BasisPoints{-STOCK_SENTIMENT_DIVIDEND_MISS.base()});
	CHECK_FALSE(GetDividendNews(Pounds(2), Pounds(2), true, price, true).has_value());
	CHECK_FALSE(GetDividendNews(SharePrice{0}, SharePrice{0}, false, price, true).has_value());

	/* Earnings against the trend: 20 % above lifts by 2 %, a small surprise is no news, a big one is capped. */
	CHECK(GetEarningsNews({120, 100})->impact == BasisPoints{200});
	CHECK(GetEarningsNews({80, 100})->kind == SentimentNewsKind::EarningsBelowTrend);
	CHECK_FALSE(GetEarningsNews({103, 100}).has_value());
	CHECK(GetEarningsNews({500, 100})->impact == STOCK_SENTIMENT_EARNINGS_MAX);
	CHECK(GetEarningsNews({-500, 100})->impact == BasisPoints{-STOCK_SENTIMENT_EARNINGS_MAX.base()});
	CHECK_FALSE(GetEarningsNews({100, 0}).has_value());

	/* Takeover speculation: one step per threshold, both ways, only about a holder who could win control. */
	const CompanyID holder{3};
	news = GetStakeNews(StakeLevel::None, StakeLevel::Insider, true, holder);
	REQUIRE(news.has_value());
	CHECK(news->impact == BasisPoints{2 * STOCK_SENTIMENT_SPECULATION.base()});
	CHECK(news->other == holder);
	CHECK(GetStakeNews(StakeLevel::Insider, StakeLevel::None, true, holder)->impact == BasisPoints{-2 * STOCK_SENTIMENT_SPECULATION.base()});
	CHECK_FALSE(GetStakeNews(StakeLevel::None, StakeLevel::Tender, false, holder).has_value());
}

/**
 * Make fundamentals whose quarterly profits follow a path, the most recent quarter first.
 * @param path Profit by quarter, newest first; as many quarters as there are entries.
 * @return The fundamentals.
 */
static CompanyFundamentals MakeProfitPath(std::initializer_list<int64_t> path)
{
	CompanyFundamentals fundamentals;
	size_t quarter = 0;
	for (int64_t profit : path) fundamentals.quarterly_profit[quarter++] = profit;
	fundamentals.quarters = static_cast<uint8_t>(quarter);
	return fundamentals;
}

TEST_CASE("Stock calc - an earnings surprise is measured against the extrapolated trend", "[corporate]")
{
	const std::array<Money, STOCK_PROFIT_QUARTERS + 1> no_adjustments{};

	/* Steady growth is no news: a company that grows by the same amount, or the same share, every quarter meets its trend. */
	std::optional<EarningsSurprise> surprise = GetEarningsSurprise(MakeProfitPath({180, 170, 160, 150, 140, 130, 120, 110}), no_adjustments);
	REQUIRE(surprise.has_value());
	CHECK(surprise->trend == 180);
	CHECK_FALSE(GetEarningsNews(*surprise).has_value());
	surprise = GetEarningsSurprise(MakeProfitPath({123'000, 119'400, 115'900, 112'600, 109'300, 106'100, 103'000, 100'000}), no_adjustments);
	REQUIRE(surprise.has_value());
	CHECK_FALSE(GetEarningsNews(*surprise).has_value());
	/* So is steady decline. */
	surprise = GetEarningsSurprise(MakeProfitPath({60, 70, 80, 90, 100, 110, 120, 130}), no_adjustments);
	REQUIRE(surprise.has_value());
	CHECK(surprise->trend == 60);
	CHECK_FALSE(GetEarningsNews(*surprise).has_value());

	/* A change of pace is news: growth that stops is bad news, growth that starts is good news. */
	surprise = GetEarningsSurprise(MakeProfitPath({140, 140, 130, 120, 110, 100, 90, 80}), no_adjustments);
	REQUIRE(surprise.has_value());
	CHECK(GetEarningsNews(*surprise)->kind == SentimentNewsKind::EarningsBelowTrend);
	surprise = GetEarningsSurprise(MakeProfitPath({130, 100, 100, 100, 100, 100, 100, 100}), no_adjustments);
	REQUIRE(surprise.has_value());
	CHECK(surprise->trend == 100);
	CHECK(GetEarningsNews(*surprise)->kind == SentimentNewsKind::EarningsAboveTrend);

	/* Five quarters are enough; fewer are no trend. */
	surprise = GetEarningsSurprise(MakeProfitPath({150, 140, 130, 120, 110}), no_adjustments);
	REQUIRE(surprise.has_value());
	CHECK(surprise->trend == 150);
	CHECK_FALSE(GetEarningsSurprise(MakeProfitPath({150, 140, 130, 120}), no_adjustments).has_value());

	/* The exchange's own flows are corrected away before the trend is drawn. */
	std::array<Money, STOCK_PROFIT_QUARTERS + 1> adjustments{};
	adjustments[1] = -30;
	surprise = GetEarningsSurprise(MakeProfitPath({210, 170, 160, 150, 140, 130, 120, 110}), adjustments);
	REQUIRE(surprise.has_value());
	CHECK(surprise->latest == 180);
	CHECK(surprise->trend == 180);

	/* Huge profits saturate instead of overflowing. */
	const int64_t huge = std::numeric_limits<int64_t>::max() / 2;
	surprise = GetEarningsSurprise(MakeProfitPath({huge, huge, huge, huge, huge, huge, huge, huge}), no_adjustments);
	REQUIRE(surprise.has_value());
	CHECK(surprise->trend > 0);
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

TEST_CASE("Stock calc - a trader's price impact stays bounded", "[corporate]")
{
	CHECK(ClampOrderPressure(Pounds(500), Pounds(100)) == Pounds(100));
	CHECK(ClampOrderPressure(Pounds(-500), Pounds(100)) == Pounds(-50));
	/* A trade starts at the settled price plus the trader's own impact. */
	CHECK(ExecuteAgainstFloat(Pounds(100), Pounds(-20), ShareCount{1}, ShareCount{1'000'000}, StockTradeAction::Buy).before == Pounds(80));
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
