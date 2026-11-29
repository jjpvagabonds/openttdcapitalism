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
/** Price impact of a trade the size of the whole public float (50 %): impact = slippage * shares / (float including the traded shares). */
static constexpr BasisPoints STOCK_SLIPPAGE{5'000};
/** Order pressure decays by this share every day (20 %): the market forgets a trade within a few weeks. */
static constexpr BasisPoints STOCK_ORDER_PRESSURE_DECAY{2'000};
/** Highest order pressure: trades can at most double the price above its base (+100 %). */
static constexpr BasisPoints STOCK_MAX_ORDER_PRESSURE{10'000};
/** Lowest order pressure: trades can at most halve the price below its base (-50 %). */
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
/** Multiple bonus per quarter of the dividend streak (1 %). */
static constexpr BasisPoints STOCK_DIVIDEND_STREAK_BONUS{100};
/** Longest dividend streak that counts (8 quarters, so at most +8 %). */
static constexpr uint8_t STOCK_DIVIDEND_STREAK_MAX = 8;
/** Multiple penalty while a cut or missed dividend is remembered (15 %). */
static constexpr BasisPoints STOCK_DIVIDEND_PENALTY{1'500};
/** Quarters a dividend cut is remembered. */
static constexpr uint8_t STOCK_DIVIDEND_CUT_PENALTY_QUARTERS = 2;
/** Quarters a missed dividend (set, but not affordable) is remembered. */
static constexpr uint8_t STOCK_DIVIDEND_MISS_PENALTY_QUARTERS = 4;
/** Smallest annual dividend yield that builds the dividend streak (1 %); token dividends do not count. */
static constexpr BasisPoints STOCK_DIVIDEND_MIN_YIELD{100};
/** Quarters per year, to annualise a quarterly dividend or a short profit history. */
static constexpr int64_t STOCK_QUARTERS_PER_YEAR = 4;

/* Price dynamics. */

/** Share of the gap to the fair value the base price closes every day (5 %). */
static constexpr BasisPoints STOCK_DAILY_CONVERGENCE{500};
/** Share of the gap to the fair value the base price closes at once when quarterly results are out (25 %): the earnings surprise. */
static constexpr BasisPoints STOCK_EARNINGS_REACTION{2'500};

/** Largest daily random move of the base price per phase of the business cycle, either way: calm in an expansion, nervous in a depression. */
inline constexpr std::array<BasisPoints, CLIMATE_PHASE_COUNT> _stock_daily_noise{{
	BasisPoints{100}, // Recovery: 1 %
	BasisPoints{50}, // Expansion: 0.5 %
	BasisPoints{100}, // Boom: 1 %
	BasisPoints{150}, // Recession: 1.5 %
	BasisPoints{200}, // Depression: 2 %
}};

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
			STOCK_MONTHLY_VOLUME_CAP, STOCK_SLIPPAGE, STOCK_ORDER_PRESSURE_DECAY, STOCK_EARNINGS_VALUE_WEIGHT, STOCK_PRIVATE_COMPANY_DISCOUNT, STOCK_DAILY_CONVERGENCE, STOCK_EARNINGS_REACTION}) {
		if (ratio < 0 || ratio > BASIS_POINTS_FULL) return false;
	}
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
