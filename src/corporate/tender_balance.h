/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file tender_balance.h Tunables of tender offers, checked at compile time. */

#ifndef TENDER_BALANCE_H
#define TENDER_BALANCE_H

#include "corporate_type.h"
#include "stock_type.h"

/* Launching. */

/** The stake level from which a holder may put a company in play with an offer (a quarter of the shares, GAME_PLAN.md §5.2). Once a company is in play anyone may compete. */
static constexpr StakeLevel TENDER_MIN_STAKE_LEVEL = StakeLevel::Tender;
/**
 * Lowest premium of an offer over the target's market price without any offer (10 %). An offer
 * buys outside the monthly volume cap and without the broker fee; at less than this premium a raider
 * would use it to skip months of buying at the market for nothing.
 */
static constexpr BasisPoints TENDER_MIN_PREMIUM{1'000};
/** Lowest step by which a rival offer or a raise must beat the best other offer for the target (3 %), so that a bidding war ends. */
static constexpr BasisPoints TENDER_MIN_STEP{300};
/** Fewest shares an offer may seek, as a share of the target's shares (5 %), unless fewer are left to buy. */
static constexpr BasisPoints TENDER_MIN_SOUGHT{500};
/** Open offers one company may have at a time. */
static constexpr size_t TENDER_MAX_OFFERS_PER_BIDDER = 2;
/** Times an offer may be raised. With the step, the number of offers per target and the last closing day, a bidding war ends. */
static constexpr uint8_t TENDER_MAX_RAISES = 3;

/* Timing. */

/** Months an offer stays open: it closes on the first of the month this many months after its launch (about three months). */
static constexpr uint TENDER_OFFER_MONTHS = 3;
/**
 * After a rival offer or a raise every offer for the target stays open at least until the first of the
 * month this many months later (one to two months), so the other bidders, the holders and the target can
 * answer it; a company's finance director reviews once a month, so one month alone could close before it saw it.
 */
static constexpr uint TENDER_ANSWER_MONTHS = 2;
/** The latest close of a contest: the first of the month this many months after the first open offer for the target was launched. Nobody can stall a contest beyond it. */
static constexpr uint TENDER_CONTEST_MAX_MONTHS = 6;
/** Months a bidder whose offer failed (condition, outbid, withdrawn) waits before it may bid for the same target again (a year). */
static constexpr uint TENDER_COOLDOWN_MONTHS = 12;
/** How many ended offers the record of recent takeovers keeps (the Takeovers window lists them), newest first. */
static constexpr size_t TENDER_RESULTS_KEPT = 12;

/* Costs. */

/** The advisers' fee of a launch or a raise, a share of the consideration it adds (1 %); paid at once, whatever the outcome. */
static constexpr BasisPoints TENDER_ADVISER_FEE{100};
/** What an offer that ends without buying costs its bidder on top, a share of its consideration (1 %): the bankers' commitment and the advisers' work. */
static constexpr BasisPoints TENDER_FAILURE_COST{100};

/* The public's acceptance (GetPublicAcceptance()). */

/** Share of the public float that tenders at an offer exactly at the public's reservation price (20 %): some holders always want out. */
static constexpr BasisPoints TENDER_ACCEPTANCE_BASE{2'000};
/** Share of the float each unit of premium over the reservation price adds (250 %: a 1 % premium adds 2.5 % of the float, 30 % all but the most loyal). */
static constexpr BasisPoints TENDER_ACCEPTANCE_PER_PREMIUM{25'000};
/** The most of the public float that ever tenders (95 %): some holders never answer. */
static constexpr BasisPoints TENDER_ACCEPTANCE_MAX{9'500};
/** The largest random deviation of the public's acceptance at the close from its expected value, either way (10 % of the float). */
static constexpr BasisPoints TENDER_ACCEPTANCE_NOISE{1'000};
/** Weight of the dividend record's bonus in the public's loyalty (100 %: a full record makes holders hold out for 8 % more). */
static constexpr BasisPoints TENDER_LOYALTY_DIVIDEND_WEIGHT{10'000};
/** Weight of the rating's valuation adjustment in the public's loyalty (50 %: holders of a company rated D sell 17.5 % cheaper). */
static constexpr BasisPoints TENDER_LOYALTY_CREDIT_WEIGHT{5'000};
/** Largest loyalty either way (10 %). */
static constexpr BasisPoints TENDER_LOYALTY_MAX{1'000};

/* The market's reaction. */

/**
 * How far towards an offer's price the market prices the target when the offer is sure to succeed and
 * to buy every share tendered (90 %): money held until the close and the risk of a rival's or the
 * target's move are worth the rest. Less sure offers move it less (GetBidSupportWeight()).
 */
static constexpr BasisPoints TENDER_PRICE_CONFIDENCE{9'000};

/**
 * Check the consistency of the tender balance at compile time.
 * @return True when every ratio is within its sensible range.
 */
constexpr bool IsTenderBalanceValid()
{
	for (BasisPoints ratio : {TENDER_MIN_PREMIUM, TENDER_MIN_STEP, TENDER_MIN_SOUGHT, TENDER_ADVISER_FEE, TENDER_FAILURE_COST, TENDER_ACCEPTANCE_BASE,
			TENDER_ACCEPTANCE_MAX, TENDER_ACCEPTANCE_NOISE, TENDER_LOYALTY_DIVIDEND_WEIGHT, TENDER_LOYALTY_CREDIT_WEIGHT, TENDER_LOYALTY_MAX, TENDER_PRICE_CONFIDENCE}) {
		if (ratio < 0 || ratio > BASIS_POINTS_FULL) return false;
	}
	if (TENDER_MIN_PREMIUM <= 0 || TENDER_MIN_STEP <= 0 || TENDER_MIN_SOUGHT <= 0 || TENDER_ACCEPTANCE_PER_PREMIUM <= 0) return false;
	if (TENDER_ACCEPTANCE_BASE > TENDER_ACCEPTANCE_MAX || TENDER_ACCEPTANCE_NOISE >= TENDER_ACCEPTANCE_MAX) return false;
	if (TENDER_MAX_OFFERS_PER_BIDDER == 0 || TENDER_MAX_RAISES == 0) return false;
	/* An offer closes before the contest's last day, and an answer to a rival fits in a contest. */
	if (TENDER_OFFER_MONTHS == 0 || TENDER_ANSWER_MONTHS == 0 || TENDER_OFFER_MONTHS > TENDER_CONTEST_MAX_MONTHS || TENDER_ANSWER_MONTHS > TENDER_CONTEST_MAX_MONTHS) return false;
	return TENDER_COOLDOWN_MONTHS > TENDER_CONTEST_MAX_MONTHS && TENDER_MIN_STAKE_LEVEL > StakeLevel::None && TENDER_MIN_STAKE_LEVEL < StakeLevel::Control;
}
static_assert(IsTenderBalanceValid(), "inconsistent tender offer balance");

#endif /* TENDER_BALANCE_H */
