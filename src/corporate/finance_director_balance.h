/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file finance_director_balance.h Tunables of the finance director (GAME_PLAN.md §5.10).
 *
 * What each personality does differently is one row of #_director_profiles; what the aggression
 * setting changes is one row of #_director_aggression_profiles. Ratios are #BasisPoints, so 2'500
 * is 25 %. The rules that use these values are in finance_director_calc.cpp.
 */

#ifndef FINANCE_DIRECTOR_BALANCE_H
#define FINANCE_DIRECTOR_BALANCE_H

#include "finance_director_type.h"
#include "stock_balance.h"

/* Spare cash: what a director may spend without touching what the transport business needs. */

/**
 * Smallest cash reserve, as a share of the company's maximum loan (50 %). The maximum loan follows
 * inflation, so the reserve does too; it covers a few vehicles and repairs whatever the size.
 */
static constexpr BasisPoints DIRECTOR_RESERVE_MAX_LOAN_SHARE{5'000};
/** Cash reserve in quarters of operating costs (running costs, property maintenance, interest): half a year. */
static constexpr int64_t DIRECTOR_RESERVE_QUARTERS = 2;
/** Quarters of accounts the operating costs are averaged over (a year), so one dear quarter does not move the reserve. */
static constexpr size_t DIRECTOR_COST_AVERAGE_QUARTERS = 4;
/** A company without spare cash that has borrowed at least this share of its maximum loan (75 %) is short of capital: it lists or issues for it. */
static constexpr BasisPoints DIRECTOR_SHORT_OF_CAPITAL_LOAN_SHARE{7'500};
/** Smallest trade worth making, as a share of the cash reserve (5 %): smaller trades are noise in the log and fees in the accounts. */
static constexpr BasisPoints DIRECTOR_MIN_TRADE_RESERVE_SHARE{500};

/* Board meetings. */

/** Months between two board meetings of a company (a quarter). Companies meet in different months, by company index, so they do not all act at once. */
static constexpr uint8_t DIRECTOR_BOARD_INTERVAL_MONTHS = 3;

/* Listing and issues. */

/** Market multiple from which shares count as dear for listing (13x; the neutral market pays 12x, a boom 16x). */
static constexpr BasisPoints DIRECTOR_DEAR_LISTING_MULTIPLE{130'000};
/** Market multiple from which an opportunist sells equity it does not need (15x: late expansion or boom). */
static constexpr BasisPoints DIRECTOR_DEAR_ISSUE_MULTIPLE{150'000};
/** Months a company that lists "when calm" waits after becoming eligible before it lists in a calm economy (half a year). */
static constexpr uint8_t DIRECTOR_CALM_LISTING_WAIT_MONTHS = 6;
/**
 * Smallest gain of the founder's stake, once the price has settled at the fair value, for which a
 * director lists without needing capital (1 %). The private value discounts the earnings value
 * (#STOCK_PRIVATE_COMPANY_DISCOUNT) and the IPO dilutes the founder at a discount, so a listing pays
 * only for a company whose earnings make up enough of its value; the margin covers the IPO day,
 * when the price starts at the offer price, and the exposure to raiders.
 */
static constexpr BasisPoints DIRECTOR_MIN_LISTING_GAIN{100};
/**
 * An issue needs the market sentiment at most this far below neutral (5 %): an issue into a cool
 * market is priced from the settled price, below fair value, and dilutes the founder more, so no
 * director sells shares the market thinks cheap unless it must.
 */
static constexpr BasisPoints DIRECTOR_ISSUE_SENTIMENT_TOLERANCE{500};

/* Dividends. */

/** Most of the spare cash one quarter's dividend may take when it is set or raised (25 %). */
static constexpr BasisPoints DIRECTOR_DIVIDEND_SPARE_SHARE{2'500};
/** A dividend is started or raised only while the spare cash is at least this many reserves: the business is comfortably in cash, not just above the line. */
static constexpr int64_t DIRECTOR_DIVIDEND_COMFORT_RESERVES = 1;
/**
 * A dividend already paid is cut at once when its quarterly payout exceeds the spare cash plus this
 * share of the reserve (50 %). Between this and the comfort above the dividend stays as it is, so a
 * script AI's spending does not make it go up and down from month to month.
 */
static constexpr BasisPoints DIRECTOR_DIVIDEND_CUT_RESERVE_SHARE{5'000};
/** A dividend is raised only to a target at least this far above it (20 %), and trimmed only to a target this far below: a steady dividend builds the record. */
static constexpr BasisPoints DIRECTOR_DIVIDEND_BAND{2'000};
/** Months after a cut before a director raises or resumes the dividend (a year). */
static constexpr uint8_t DIRECTOR_DIVIDEND_RESTORE_MONTHS = 12;
/** Dividends per share are set in whole pennies. */
static constexpr SharePrice DIRECTOR_DIVIDEND_STEP{SHARE_PRICE_SCALE / 100};
/** Smallest annual yield a director starts a dividend with (1 %): a smaller one is a token the market hardly rewards. */
static constexpr BasisPoints DIRECTOR_DIVIDEND_START_YIELD{100};
/**
 * Quarters of a dividend the retained earnings must cover before a director starts or raises it (a
 * year): dividends are paid out of profits only, and a dividend the profits cover for one quarter
 * would be cut, or missed, soon after.
 */
static constexpr int64_t DIRECTOR_DIVIDEND_COVER_QUARTERS = 4;

/* Buybacks, investments and raids. */

/** Smallest share of the investment budget a director commits in a month (50 %); a random share of the rest is added, so directors do not move in lockstep. */
static constexpr BasisPoints DIRECTOR_MIN_CONVICTION{5'000};
/** Smallest annual dividend yield of a company a conservative invests in (2 %). */
static constexpr BasisPoints DIRECTOR_INVEST_MIN_YIELD{200};
/**
 * Months a director holds an investment before it sells it again, unless the business needs the
 * cash (a year). Without it, opportunists bought on a dip and sold on the next uptick, and paid
 * the broker twice for noise.
 */
static constexpr uint8_t DIRECTOR_MIN_HOLDING_MONTHS = 12;
/**
 * Expected return of a holding over the next year (its dividend yield and the outlook of its
 * sentiment) below which a director sells it after the minimum holding period (-2 %): far below
 * every personality's buying threshold, so a holding is not sold at the first wobble.
 */
static constexpr BasisPoints DIRECTOR_SELL_RETURN{-200};
/**
 * Fall of a company's sentiment over the last month from which a director does not buy it (1 %):
 * the market is still turning against it, and buying now would fight the market. It waits for the
 * sentiment to settle.
 */
static constexpr BasisPoints DIRECTOR_FALLING_SENTIMENT{100};
/** A raid aims at this stake (51 %): a little more than half, so a small issue does not take control away at once. */
static constexpr BasisPoints DIRECTOR_RAID_STAKE{5'100};
/**
 * A raider buys a toehold in a company whose locked shares, those of the founder and of other
 * companies, are less than this (60 %), though still half or more: one issue more, and the float
 * could give control. With more locked, no float could ever give control.
 */
static constexpr BasisPoints DIRECTOR_TOEHOLD_LOCKED_STAKE{6'000};
/** Stake of a toehold (25 %): enough to win control quickly once the founder dilutes below half. */
static constexpr BasisPoints DIRECTOR_TOEHOLD_STAKE{2'500};
/** A bargain, for a director that raids bargains only, trades at least this far below fair value (10 %). */
static constexpr BasisPoints DIRECTOR_RAID_BARGAIN_DISCOUNT{1'000};

/* Defence. */

/** A holder who can buy control from the float within this many months is a critical threat. */
static constexpr uint8_t DIRECTOR_CRITICAL_THREAT_MONTHS = 3;
/**
 * Smallest founder injection, in new shares as a share of the shares outstanding (1 %), unless it
 * reaches the defence target: the fortune is saved up for injections that change the balance
 * instead of trickling in every month.
 */
static constexpr BasisPoints DIRECTOR_MIN_INJECTION_STAKE{100};
/** A dividend raised in defence goes up by this share (25 %). */
static constexpr BasisPoints DIRECTOR_DEFENCE_DIVIDEND_RAISE{2'500};
/** Months between two dividend rises in defence (a year). */
static constexpr uint8_t DIRECTOR_DEFENCE_DIVIDEND_INTERVAL_MONTHS = 12;

/**
 * Months before the default at which a director in arrears that cannot raise the cash files for
 * restructuring itself: a settlement a month earlier, with a month less of arrears, instead of the
 * court's at the default. Never sooner: a company that may still pay its arrears does not file.
 */
static constexpr uint8_t DIRECTOR_FILE_MONTHS_BEFORE_DEFAULT = 1;

/**
 * Premium over what a holding is worth (the higher of the market price without the offer and the fair
 * value) from which a director tenders its shares to a tender offer (5 %): an offer that pays well over
 * what the shares are worth is the obviously sensible sale. Directors that could contend for the target
 * themselves (a stake from a quarter, or a raid on it) keep their shares.
 */
static constexpr BasisPoints DIRECTOR_TENDER_MIN_PREMIUM{500};

/** How one personality behaves. */
struct DirectorProfile {
	DirectorPersonality personality; ///< The personality described; must equal the row's position in #_director_profiles.
	std::string_view name; ///< Name for the log.

	DirectorListingStyle listing; ///< When it lists.
	BasisPoints ipo_size; ///< Share of the post-issue total its IPO sells.
	uint8_t listing_patience_months; ///< Months an eligible company waits for its conditions before it lists anyway.

	BasisPoints control_floor; ///< Lowest stake its issues dilute the founder to; below half, the company can be taken over.
	bool issues_while_shares_are_dear; ///< Whether it sells equity it does not need while the market pays a high multiple.

	BasisPoints payout_ratio; ///< Share of the trailing earnings it pays out.
	bool smooths_dividend; ///< Keeps the dividend through a dip in earnings as long as the cash covers it.

	BasisPoints invest_share; ///< Share of the spare cash left after everything else that it invests in a month.
	BasisPoints buy_return; ///< Buys a rival only when its expected return over a year (dividend yield and sentiment outlook) is at least this; well above the round trip's fees.
	BasisPoints sell_premium; ///< Sells a holding once it trades this far above fair value, after the minimum holding period.
	BasisPoints stake_cap; ///< Largest stake it holds as an investment.
	bool dividend_payers_only; ///< Invests only in profitable dividend payers, and leaves those that stop paying or make losses.

	DirectorRaidStyle raid; ///< Whether and what it raids.
	DirectorThreat dividend_defence_from; ///< Threat from which it raises the dividend; #DirectorThreat::End: never.
	DirectorThreat buyback_defence_from; ///< Threat from which it buys back shares.
	DirectorThreat injection_defence_from; ///< Threat from which the founder injects fortune.
	BasisPoints defence_target; ///< Founder stake its buybacks and injections restore.
};

/** The personalities. */
inline constexpr std::array<DirectorProfile, DIRECTOR_PERSONALITY_COUNT> _director_profiles{{
	{
		DirectorPersonality::Conservative, "Conservative",
		DirectorListingStyle::WhenCalm, BasisPoints{1'500}, 24,
		BasisPoints{6'000}, false,
		BasisPoints{5'000}, true,
		BasisPoints{2'500}, BasisPoints{300}, BasisPoints{1'500}, BasisPoints{499}, true,
		DirectorRaidStyle::Never, DirectorThreat::Contested, DirectorThreat::Contested, DirectorThreat::Contested, BasisPoints{6'000},
	},
	{
		DirectorPersonality::Opportunist, "Opportunist",
		DirectorListingStyle::WhenSharesAreDear, BasisPoints{3'000}, 36,
		BasisPoints{4'500}, true,
		BasisPoints{2'500}, false,
		BasisPoints{5'000}, BasisPoints{250}, BasisPoints{800}, BasisPoints{1'500}, false,
		DirectorRaidStyle::Bargains, DirectorThreat::End, DirectorThreat::Serious, DirectorThreat::Serious, BasisPoints{5'100},
	},
	{
		DirectorPersonality::Raider, "Raider",
		DirectorListingStyle::AtOnce, BasisPoints{4'000}, 0,
		BasisPoints{5'500}, false,
		BasisPoints{1'000}, false,
		BasisPoints{4'000}, BasisPoints{350}, BasisPoints{1'000}, BasisPoints{1'000}, false,
		DirectorRaidStyle::Vulnerable, DirectorThreat::End, DirectorThreat::Watch, DirectorThreat::Contested, BasisPoints{6'000},
	},
}};

/** What the aggression setting changes. */
struct DirectorAggressionProfile {
	DirectorAggression aggression; ///< The level described; must equal the row's position in #_director_aggression_profiles.
	std::string_view name; ///< Name for the log.
	bool raids; ///< Whether directors raid at all.
	bool raids_human_companies; ///< Whether companies played by humans are raid targets.
	bool bargain_hunters_raid; ///< Whether directors with #DirectorRaidStyle::Bargains raid.
	BasisPoints raid_max_premium; ///< Most a raid target may trade above its fair value.
	BasisPoints raid_budget_share; ///< Share of the spare cash a raid may commit: a target is chosen when this buys a toehold in it, and a month's purchases spend at most this share of the budget.
};

/** The aggression levels. */
inline constexpr std::array<DirectorAggressionProfile, DIRECTOR_AGGRESSION_COUNT> _director_aggression_profiles{{
	{DirectorAggression::Passive, "passive", false, false, false, BasisPoints{0}, BasisPoints{0}},
	{DirectorAggression::Normal, "normal", true, true, false, BasisPoints{500}, BasisPoints{8'000}},
	{DirectorAggression::Aggressive, "aggressive", true, true, true, BasisPoints{1'500}, BasisPoints{10'000}},
}};

/**
 * Check the consistency of the director balance at compile time.
 * @return True when the tables are in order and every ratio is within its sensible range.
 */
constexpr bool IsDirectorBalanceValid()
{
	for (size_t i = 0; i < _director_profiles.size(); i++) {
		const DirectorProfile &p = _director_profiles[i];
		if (to_underlying(p.personality) != i) return false;
		if (p.ipo_size < STOCK_IPO_MIN_SIZE || p.ipo_size > STOCK_IPO_MAX_SIZE) return false;
		if (p.control_floor <= 0 || p.control_floor >= BASIS_POINTS_FULL) return false;
		/* After its own IPO the founder must still be above the floor, or the director could never issue. */
		if (BASIS_POINTS_FULL - p.ipo_size < p.control_floor) return false;
		if (p.defence_target <= BasisPoints{BASIS_POINTS_PER_UNIT / 2} || p.defence_target >= BASIS_POINTS_FULL) return false;
		for (BasisPoints ratio : {p.payout_ratio, p.invest_share, p.buy_return, p.sell_premium, p.stake_cap}) {
			if (ratio < 0 || ratio > BASIS_POINTS_FULL) return false;
		}
		/* Hysteresis: buying needs clearly more than the round trip's broker fees, selling clearly less. */
		if (p.buy_return.base() <= 2 * STOCK_BROKER_FEE.base() || p.buy_return <= DIRECTOR_SELL_RETURN) return false;
		/* An investment stays below half: control is the business of a raid. */
		if (p.stake_cap >= BasisPoints{BASIS_POINTS_PER_UNIT / 2}) return false;
	}
	for (size_t i = 0; i < _director_aggression_profiles.size(); i++) {
		const DirectorAggressionProfile &a = _director_aggression_profiles[i];
		if (to_underlying(a.aggression) != i) return false;
		if (a.raid_budget_share < 0 || a.raid_budget_share > BASIS_POINTS_FULL || a.raid_max_premium < 0) return false;
		if (!a.raids && (a.raids_human_companies || a.bargain_hunters_raid)) return false;
	}
	if (_director_aggression_profiles[to_underlying(DirectorAggression::Passive)].raids) return false;
	if (DIRECTOR_MIN_LISTING_GAIN < 0 || DIRECTOR_MIN_LISTING_GAIN >= BASIS_POINTS_FULL) return false;
	for (BasisPoints ratio : {DIRECTOR_RESERVE_MAX_LOAN_SHARE, DIRECTOR_SHORT_OF_CAPITAL_LOAN_SHARE, DIRECTOR_MIN_TRADE_RESERVE_SHARE,
			DIRECTOR_ISSUE_SENTIMENT_TOLERANCE, DIRECTOR_DIVIDEND_SPARE_SHARE, DIRECTOR_DIVIDEND_CUT_RESERVE_SHARE, DIRECTOR_DIVIDEND_BAND,
			DIRECTOR_MIN_CONVICTION, DIRECTOR_RAID_BARGAIN_DISCOUNT, DIRECTOR_DEFENCE_DIVIDEND_RAISE, DIRECTOR_FALLING_SENTIMENT}) {
		if (ratio < 0 || ratio > BASIS_POINTS_FULL) return false;
	}
	if (DIRECTOR_SELL_RETURN >= 0 || DIRECTOR_MIN_HOLDING_MONTHS == 0 || DIRECTOR_DIVIDEND_COVER_QUARTERS <= 0) return false;
	if (DIRECTOR_RAID_STAKE <= BasisPoints{BASIS_POINTS_PER_UNIT / 2} || DIRECTOR_RAID_STAKE >= BASIS_POINTS_FULL) return false;
	if (DIRECTOR_TOEHOLD_STAKE <= 0 || DIRECTOR_TOEHOLD_STAKE >= DIRECTOR_RAID_STAKE) return false;
	if (DIRECTOR_TOEHOLD_LOCKED_STAKE <= BasisPoints{BASIS_POINTS_PER_UNIT / 2} || DIRECTOR_TOEHOLD_LOCKED_STAKE >= BASIS_POINTS_FULL) return false;
	if (DIRECTOR_MIN_INJECTION_STAKE <= 0 || DIRECTOR_MIN_INJECTION_STAKE >= BASIS_POINTS_FULL) return false;
	return DIRECTOR_RESERVE_QUARTERS > 0 && DIRECTOR_COST_AVERAGE_QUARTERS > 0 && DIRECTOR_BOARD_INTERVAL_MONTHS > 0 && DIRECTOR_DIVIDEND_STEP > 0 && DIRECTOR_CRITICAL_THREAT_MONTHS > 0 && DIRECTOR_DIVIDEND_COMFORT_RESERVES >= 0;
}
static_assert(IsDirectorBalanceValid(), "inconsistent finance director balance");

#endif /* FINANCE_DIRECTOR_BALANCE_H */
