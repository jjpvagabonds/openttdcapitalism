/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file stock_balance.h Tunables of the stock exchange (GAME_PLAN.md §5.2 and §11).
 *
 * Ratios are #BasisPoints (1/10000), prices #SharePrice (millionths of a pound), counts of
 * shares #ShareCount. Deviations from the plan are explained where the value is defined; the
 * consistency of the whole table is checked at compile time at the end of the file.
 */

#ifndef STOCK_BALANCE_H
#define STOCK_BALANCE_H

#include "climate_type.h"
#include "stock_type.h"

/* Share structure. */

/** Founder shares a company is founded with (shares). They are never sold. */
static constexpr ShareCount STOCK_FOUNDER_SHARES{10'000};
/** Most shares a company may have outstanding (shares); keeps every product of shares and prices far from overflow. */
static constexpr ShareCount STOCK_MAX_TOTAL_SHARES{1'000'000'000'000};
/** Lowest share price (one penny). Market prices and fair values never go below it, so a price is always positive. */
static constexpr SharePrice STOCK_MIN_PRICE{SHARE_PRICE_SCALE / 100};
/** Highest share price (a billion pounds). */
static constexpr SharePrice STOCK_MAX_PRICE{SHARE_PRICE_SCALE * 1'000'000'000};

/* Listing and capital actions. */

/** Complete quarters of accounts a company needs before an IPO: two full financial years. */
static constexpr uint8_t STOCK_IPO_MIN_QUARTERS = 8;
/** Smallest IPO, as a share of the post-issue total (5 %). */
static constexpr BasisPoints STOCK_IPO_MIN_SIZE{500};
/** Largest IPO, as a share of the post-issue total (40 %). */
static constexpr BasisPoints STOCK_IPO_MAX_SIZE{4'000};
/** Discount of the IPO price below the fair value per share (10 %). */
static constexpr BasisPoints STOCK_IPO_DISCOUNT{1'000};
/** Underwriting fee on the gross proceeds of an IPO or follow-on issue (3 %). */
static constexpr BasisPoints STOCK_UNDERWRITING_FEE{300};
/** New shares a company may issue per economy year in follow-on issues and its IPO together, as a share of the shares outstanding at the start of the year (20 %). */
static constexpr BasisPoints STOCK_ISSUE_ALLOWANCE{2'000};
/** Discount of a follow-on issue below the fair value per share, before the size component (5 %). */
static constexpr BasisPoints STOCK_ISSUE_DISCOUNT_BASE{500};
/** Additional follow-on discount per 100 % of the shares outstanding issued (25 %, so an issue of 20 % gets 5 + 5 = 10 %). */
static constexpr BasisPoints STOCK_ISSUE_DISCOUNT_PER_SIZE{2'500};
/**
 * Months that must pass between an issue (or IPO) and a buyback, in either order. Not in the plan:
 * without it, a company could issue shares and buy them back once its fair value had dipped, so
 * the public would be a counterparty to round trips.
 */
static constexpr uint8_t STOCK_CAPITAL_COOLING_OFF_MONTHS = 12;

/* Trading. */

/** Broker fee on the value of every trade and buyback (1 %). */
static constexpr BasisPoints STOCK_BROKER_FEE{100};
/**
 * Shares of one issuer a trader may buy and sell per month together, as a share of the issuer's
 * total shares (5 %); a company's buybacks of its own shares count the same way. Per month, not per
 * day as the plan first had it: a game day lasts about two real seconds, so a daily cap let a raider
 * go from nothing to control in well under a minute. Per month, control from nothing takes eleven
 * months and the 5, 10, 25 and 50 % disclosures arrive months apart, which leaves the target time
 * to defend itself.
 */
static constexpr BasisPoints STOCK_MONTHLY_VOLUME_CAP{500};
/**
 * Price impact of a trade the size of the whole public float (50 %): impact = slippage * shares /
 * (float including the traded shares). The impact is the trader's own: it moves the price of the
 * trader's next trade in the same shares until the month ends, and leaves the price everybody else
 * sees untouched. Before, every trade pushed a shared order pressure that faded over weeks: a large
 * sale left the price predictably low for days (a sure gain for whoever bought the dip), and a
 * friendly purchase or a buyback lifted the founder's score for weeks.
 */
static constexpr BasisPoints STOCK_SLIPPAGE{5'000};
/** Highest price impact a trader can build up in one issuer in a month: at most double the settled price (+100 %). */
static constexpr BasisPoints STOCK_MAX_ORDER_PRESSURE{10'000};
/** Lowest price impact a trader can build up in one issuer in a month: at most half the settled price (-50 %). */
static constexpr BasisPoints STOCK_MIN_ORDER_PRESSURE{-5'000};

/* Valuation. */

/**
 * Share of the earnings value (trailing earnings times the multiple) in the fair value (60 %).
 * Fair equity = book value + 60 % of the earnings value. The plan's blend weighted the book value
 * with 40 %, which values cash at 40 pence in the pound: dividends then raised the founder's net
 * worth and an issue followed by a buyback made money from the public. Book value counts in full.
 */
static constexpr BasisPoints STOCK_EARNINGS_VALUE_WEIGHT{6'000};
/**
 * Discount on a private company's earnings value against a listed company's (5 %): an unlisted
 * founder's stake cannot be sold, so the earnings it capitalises are worth less than on the
 * exchange. A private company is valued on the same fundamentals as a listed one (book value plus
 * the weighted earnings value), with this discount on the earnings value only. The book value
 * counts in full, so paying a dividend out of a private company or injecting fortune into it leaves
 * the founder's net worth unchanged. Listing then gains the founder at most this share of the
 * earnings value, while its IPO discount and fee dilute the founder by about 13 % of the new shares'
 * value: a small listing of a company that is mostly earnings value gains a few percent, a large
 * one costs a few percent, so a listing is a trade-off of capital and liquidity against dilution and
 * exposure to raiders, not a jump of the score. (Before, a private company counted at book value
 * alone, so a profitable company's founder gained the whole earnings value on the day it listed; at
 * 10 % even the largest IPO of a leveraged company still gained 5 % for nothing.)
 */
static constexpr BasisPoints STOCK_PRIVATE_COMPANY_DISCOUNT{500};
/** Lowest effective price/earnings multiple after all adjustments (2x). */
static constexpr BasisPoints STOCK_MIN_MULTIPLE{20'000};
/** Highest effective price/earnings multiple after all adjustments (30x). */
static constexpr BasisPoints STOCK_MAX_MULTIPLE{300'000};
/** Multiple adjustment per 100 % profit growth year on year (25 %; a profit that doubled lifts the multiple by a quarter, before the cap). */
static constexpr BasisPoints STOCK_TREND_SENSITIVITY{2'500};
/** Largest multiple adjustment for the profit trend, either way (20 %). */
static constexpr BasisPoints STOCK_TREND_MAX_ADJUSTMENT{2'000};
/**
 * Largest multiple bonus for a dividend record (8 %), earned by a record of
 * #STOCK_DIVIDEND_RECORD_FULL_QUARTERS quarters that paid out #STOCK_DIVIDEND_RECORD_FULL_PAYOUT of
 * the earnings on average; shorter records and smaller payouts earn proportionally less. Before, any
 * dividend of a 1 % yield earned 1 % per quarter up to 8 %, so a token dividend bought the bonus.
 */
static constexpr BasisPoints STOCK_DIVIDEND_RECORD_MAX_BONUS{800};
/** Quarters of uninterrupted dividends that earn the full record bonus (three years); the streak counter stops there. */
static constexpr uint8_t STOCK_DIVIDEND_RECORD_FULL_QUARTERS = 12;
/** Share of the annual earnings a dividend record must pay out on average to earn the full bonus (50 %). */
static constexpr BasisPoints STOCK_DIVIDEND_RECORD_FULL_PAYOUT{5'000};
/** Quarters per year, to annualise a quarterly dividend or a short profit history. */
static constexpr int64_t STOCK_QUARTERS_PER_YEAR = 4;

/* Market sentiment (MarketSentiment): settled price = fair value * (1 + sentiment). */

/**
 * Largest daily random move of the sentiment's mood per phase of the business cycle, either way:
 * calm in an expansion, nervous in a depression. A month of them moves the mood by about 0.6 % to
 * 1.6 % (standard deviation); with the slow reversion below, a company's mood is typically within
 * 6 % (expansion) to 14 % (depression) of neutral.
 */
inline constexpr std::array<BasisPoints, CLIMATE_PHASE_COUNT> _stock_daily_noise{{
	BasisPoints{30}, // Recovery
	BasisPoints{20}, // Expansion
	BasisPoints{30}, // Boom
	BasisPoints{40}, // Recession
	BasisPoints{50}, // Depression
}};
/**
 * Share of the mood that fades every month (0.6 %; half of it in about ten years). The mood is
 * nearly a random walk: it does not come back to neutral at a pace that pays for the broker fees,
 * so a share below fair value is not a bargain because it is below fair value. Bounded by
 * #STOCK_SENTIMENT_MOOD_MAX, it does come back over decades.
 */
static constexpr BasisPoints STOCK_SENTIMENT_MOOD_REVERSION{60};
/**
 * Share of the news part that fades every month (3 %; half of it in about two years). News is
 * readable, so its fading is predictable; it is slow enough that the recovery from even the worst
 * news (#STOCK_SENTIMENT_NEWS_MAX) earns little more than the fees of a round trip within a year.
 */
static constexpr BasisPoints STOCK_SENTIMENT_NEWS_REVERSION{300};
/** Largest mood either way (20 %). */
static constexpr BasisPoints STOCK_SENTIMENT_MOOD_MAX{2'000};
/** Largest news part either way (10 %). */
static constexpr BasisPoints STOCK_SENTIMENT_NEWS_MAX{1'000};
/** Largest sentiment either way (25 %): the settled price stays between three and five quarters of the fair value. */
static constexpr BasisPoints STOCK_SENTIMENT_MAX{2'500};
/** Sentiment gained per unit of annual dividend yield a raise adds, if the earnings cover the dividend (100 %: a dividend raised by 1 % of the price lifts the sentiment by 1 %). */
static constexpr BasisPoints STOCK_SENTIMENT_DIVIDEND_PER_YIELD{10'000};
/** Smallest move of the sentiment a dividend raise makes to count as news (0.1 %): a penny's raise is no news. */
static constexpr BasisPoints STOCK_SENTIMENT_MIN_NEWS{10};
/** Largest sentiment gained by one dividend raise (3 %). */
static constexpr BasisPoints STOCK_SENTIMENT_DIVIDEND_RAISE_MAX{300};
/** Sentiment lost by any dividend cut (1 %), on top of the yield it removes at #STOCK_SENTIMENT_DIVIDEND_PER_YIELD. */
static constexpr BasisPoints STOCK_SENTIMENT_DIVIDEND_CUT_BASE{100};
/** Largest sentiment lost by one dividend cut (5 %). */
static constexpr BasisPoints STOCK_SENTIMENT_DIVIDEND_CUT_MAX{500};
/** Sentiment lost by a missed dividend (5 %). */
static constexpr BasisPoints STOCK_SENTIMENT_DIVIDEND_MISS{500};
/** Sentiment per unit of earnings surprise, the latest quarter against the trend the quarters before it extrapolate to (10 %: a quarter 20 % above that trend lifts the sentiment by 2 %). */
static constexpr BasisPoints STOCK_SENTIMENT_EARNINGS_SENSITIVITY{1'000};
/** Smallest earnings surprise the market reacts to (5 %); smaller ones are the ordinary ups and downs of a business. */
static constexpr BasisPoints STOCK_SENTIMENT_EARNINGS_MIN_SURPRISE{500};
/** Largest sentiment one earnings surprise moves, either way (2.5 %). */
static constexpr BasisPoints STOCK_SENTIMENT_EARNINGS_MAX{250};
/** Sentiment a disclosed stake moves when its holder could win control from the float (1 % per threshold crossed, up or down, so trading a stake in and out nets nothing). */
static constexpr BasisPoints STOCK_SENTIMENT_SPECULATION{100};
/** Sentiment an acquirer loses with a merger (3 %): markets doubt the price paid. */
static constexpr BasisPoints STOCK_SENTIMENT_TAKEOVER{300};
/** Pieces of news kept to explain a sentiment. */
static constexpr size_t STOCK_SENTIMENT_NEWS_KEPT = 3;
/** Months a piece of news is kept to explain a sentiment. */
static constexpr uint8_t STOCK_SENTIMENT_NEWS_MONTHS = 24;
/** Sentiment from which the market is warm (or, below the negative value, cool) on a company (4 %). */
static constexpr BasisPoints STOCK_SENTIMENT_WARM{400};
/** Sentiment from which the market is enthusiastic (or, below the negative value, gloomy) about a company (10 %). */
static constexpr BasisPoints STOCK_SENTIMENT_ENTHUSIASTIC{1'000};
/** Months the outlook looks ahead: where the sentiment is expected to be then if nothing new happens (a year). */
static constexpr int STOCK_OUTLOOK_MONTHS = 12;

/* Stakes and control. */

/** Stake thresholds, in #StakeLevel order from StakeLevel::Disclosure: 5 %, 10 %, 25 % (at least) and 50 % (more than; see StakeLevel::Control). */
inline constexpr std::array<BasisPoints, to_underlying(StakeLevel::End) - 1> _stock_stake_thresholds{{
	BasisPoints{500},
	BasisPoints{1'000},
	BasisPoints{2'500},
	BasisPoints{5'000},
}};
/** Premium over the market price (or the fair value, if higher) at which a merger buys out the minority and the founder (15 %). */
static constexpr BasisPoints STOCK_MERGER_PREMIUM{1'500};

/* Newspaper. */

/**
 * How far below a reported threshold a stake must fall before the newspaper reports it reduced, as a
 * share of the threshold (20 %: a stake reported at 10 % is reported reduced below 8 %). Without
 * it, a stake wobbling around a threshold (an investor trading in and out, a holder diluted by an
 * issue and concentrated by a buyback) made an item every time; a 25 year game had up to 86 of them.
 */
static constexpr BasisPoints STOCK_NEWS_STAKE_HYSTERESIS{2'000};
/**
 * Lowest stake level the newspaper reports between two companies other than the local company: from
 * 25 % a holder is a contender for control. Smaller stakes between rivals are routine investment;
 * every stake the local company holds, and every stake in it, is reported from the first threshold.
 */
static constexpr StakeLevel STOCK_NEWS_MIN_THIRD_PARTY_LEVEL = StakeLevel::Tender;

/* History. */

/** Daily closes kept per listed company (about two months). */
static constexpr size_t STOCK_HISTORY_DAYS = 60;
/** Monthly closes kept per listed company (twenty years). */
static constexpr size_t STOCK_HISTORY_MONTHS = 240;
/** Retired founders kept for the league table; when the list is full the poorest one is dropped. */
static constexpr size_t STOCK_RETIRED_FOUNDERS_MAX = 64;

/**
 * Check the consistency of the stock balance at compile time.
 * @return True when every ratio is within its sensible range and the thresholds are ordered.
 */
constexpr bool IsStockBalanceValid()
{
	if (STOCK_FOUNDER_SHARES <= 0 || STOCK_FOUNDER_SHARES > STOCK_MAX_TOTAL_SHARES) return false;
	if (STOCK_MIN_PRICE <= 0 || STOCK_MIN_PRICE >= STOCK_MAX_PRICE) return false;
	if (STOCK_IPO_MIN_SIZE <= 0 || STOCK_IPO_MIN_SIZE > STOCK_IPO_MAX_SIZE || STOCK_IPO_MAX_SIZE >= BASIS_POINTS_FULL) return false;
	for (BasisPoints ratio : {STOCK_IPO_DISCOUNT, STOCK_UNDERWRITING_FEE, STOCK_ISSUE_ALLOWANCE, STOCK_ISSUE_DISCOUNT_BASE, STOCK_BROKER_FEE,
			STOCK_MONTHLY_VOLUME_CAP, STOCK_SLIPPAGE, STOCK_EARNINGS_VALUE_WEIGHT, STOCK_PRIVATE_COMPANY_DISCOUNT, STOCK_DIVIDEND_RECORD_MAX_BONUS,
			STOCK_DIVIDEND_RECORD_FULL_PAYOUT, STOCK_SENTIMENT_MOOD_REVERSION, STOCK_SENTIMENT_NEWS_REVERSION, STOCK_SENTIMENT_DIVIDEND_PER_YIELD,
			STOCK_SENTIMENT_EARNINGS_SENSITIVITY, STOCK_SENTIMENT_EARNINGS_MIN_SURPRISE}) {
		if (ratio < 0 || ratio > BASIS_POINTS_FULL) return false;
	}
	if (STOCK_DIVIDEND_RECORD_FULL_PAYOUT <= 0 || STOCK_DIVIDEND_RECORD_FULL_QUARTERS == 0) return false;
	/* The sentiment stays far from -100 %, so the settled price stays positive; each part fits in the whole, and every single event fits in the news part. */
	if (STOCK_SENTIMENT_MAX <= 0 || STOCK_SENTIMENT_MAX.base() >= BASIS_POINTS_PER_UNIT / 2) return false;
	if (STOCK_SENTIMENT_MOOD_MAX <= 0 || STOCK_SENTIMENT_MOOD_MAX > STOCK_SENTIMENT_MAX || STOCK_SENTIMENT_NEWS_MAX <= 0 || STOCK_SENTIMENT_NEWS_MAX > STOCK_SENTIMENT_MAX) return false;
	if (STOCK_SENTIMENT_MIN_NEWS <= 0 || STOCK_SENTIMENT_MIN_NEWS > STOCK_SENTIMENT_DIVIDEND_RAISE_MAX) return false;
	for (BasisPoints impact : {STOCK_SENTIMENT_DIVIDEND_RAISE_MAX, STOCK_SENTIMENT_DIVIDEND_CUT_BASE, STOCK_SENTIMENT_DIVIDEND_CUT_MAX, STOCK_SENTIMENT_DIVIDEND_MISS,
			STOCK_SENTIMENT_EARNINGS_MAX, STOCK_SENTIMENT_SPECULATION, STOCK_SENTIMENT_TAKEOVER}) {
		if (impact <= 0 || impact > STOCK_SENTIMENT_NEWS_MAX) return false;
	}
	if (STOCK_SENTIMENT_DIVIDEND_CUT_BASE > STOCK_SENTIMENT_DIVIDEND_CUT_MAX) return false;
	if (STOCK_SENTIMENT_WARM <= 0 || STOCK_SENTIMENT_WARM >= STOCK_SENTIMENT_ENTHUSIASTIC || STOCK_SENTIMENT_ENTHUSIASTIC > STOCK_SENTIMENT_MAX) return false;
	if (STOCK_SENTIMENT_NEWS_KEPT == 0 || STOCK_SENTIMENT_NEWS_MONTHS == 0 || STOCK_OUTLOOK_MONTHS <= 0) return false;
	/* A follow-on issue of the whole allowance must still be sold below fair value. */
	if (STOCK_ISSUE_DISCOUNT_BASE.base() + static_cast<int64_t>(STOCK_ISSUE_DISCOUNT_PER_SIZE.base()) * STOCK_ISSUE_ALLOWANCE.base() / BASIS_POINTS_PER_UNIT >= BASIS_POINTS_PER_UNIT) return false;
	if (STOCK_MIN_ORDER_PRESSURE > 0 || STOCK_MIN_ORDER_PRESSURE.base() <= -BASIS_POINTS_PER_UNIT || STOCK_MAX_ORDER_PRESSURE < 0) return false;
	if (STOCK_MIN_MULTIPLE <= 0 || STOCK_MIN_MULTIPLE > STOCK_MAX_MULTIPLE) return false;
	for (size_t i = 1; i < _stock_stake_thresholds.size(); i++) {
		if (_stock_stake_thresholds[i - 1] >= _stock_stake_thresholds[i]) return false;
	}
	if (_stock_stake_thresholds.back() != BASIS_POINTS_FULL.base() / 2) return false;
	/* The newspaper's band below a threshold must not reach the threshold below it, so reported levels stay ordered. */
	if (STOCK_NEWS_STAKE_HYSTERESIS <= 0 || STOCK_NEWS_STAKE_HYSTERESIS >= BASIS_POINTS_FULL) return false;
	for (size_t i = 1; i < _stock_stake_thresholds.size(); i++) {
		if (_stock_stake_thresholds[i].base() * (BASIS_POINTS_PER_UNIT - STOCK_NEWS_STAKE_HYSTERESIS.base()) / BASIS_POINTS_PER_UNIT <= _stock_stake_thresholds[i - 1].base()) return false;
	}
	if (STOCK_NEWS_MIN_THIRD_PARTY_LEVEL <= StakeLevel::None || STOCK_NEWS_MIN_THIRD_PARTY_LEVEL >= StakeLevel::End) return false;
	for (BasisPoints noise : _stock_daily_noise) {
		if (noise < 0 || noise >= BASIS_POINTS_FULL) return false;
	}
	return STOCK_HISTORY_DAYS > 0 && STOCK_HISTORY_MONTHS > 0 && STOCK_RETIRED_FOUNDERS_MAX > 0 && STOCK_IPO_MIN_QUARTERS <= MAX_HISTORY_QUARTERS;
}
static_assert(IsStockBalanceValid(), "inconsistent stock exchange balance");

#endif /* STOCK_BALANCE_H */
