/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file tender_calc.h Pure formulas of tender offers: the price rules, the public's acceptance, the
 * outcome of a close and its chance, the market's reaction, the allocation of an over-subscribed offer
 * and the costs. No game state, no random numbers (they are passed in).
 */

#ifndef TENDER_CALC_H
#define TENDER_CALC_H

#include "tender_balance.h"
#include "tender_type.h"

SharePrice GetTenderMinimumPrice(SharePrice market_price, SharePrice best_rival_price);
Money GetTenderConsideration(SharePrice price, ShareCount shares);
Money GetTenderAdviserFee(Money consideration_added);
Money GetTenderFailureCost(Money consideration);
ShareCount GetTenderMinimumSought(ShareCount total_shares, ShareCount available);
bool MeetsTenderCondition(ShareCount held, ShareCount total_shares, BasisPoints condition);
bool IsTenderConditionReachable(ShareCount held, ShareCount sought, ShareCount total_shares, BasisPoints condition);
ShareCount GetTenderSharesForCondition(ShareCount held, ShareCount total_shares, BasisPoints condition);

BasisPoints GetPublicLoyalty(BasisPoints dividend_bonus, BasisPoints credit_adjustment);
TenderAcceptanceEstimate EstimatePublicAcceptance(const TenderAcceptanceInputs &inputs);
BasisPoints GetPublicAcceptance(const TenderAcceptanceInputs &inputs);
SharePrice GetTenderFullAcceptancePrice(SharePrice reservation_price);
BasisPoints DrawAcceptanceNoise(uint32_t random);
BasisPoints ApplyAcceptanceNoise(BasisPoints expected, BasisPoints noise);
ShareCount GetPublicTendered(ShareCount public_float, BasisPoints acceptance);
std::vector<ShareCount> AllocateProRata(ShareCount sought, std::span<const ShareCount> tendered);

/** What decides whether an offer succeeds at its close, besides the public's random deviation. */
struct TenderOutcomeInputs {
	ShareCount public_float{0}; ///< The target's public float.
	ShareCount companies_tendered{0}; ///< Shares other holders have tendered (and still hold free of pledges).
	ShareCount held{0}; ///< The bidder's holding before the close.
	ShareCount total_shares{0}; ///< The target's shares outstanding.
	ShareCount sought{0}; ///< The most shares the offer buys.
	BasisPoints condition{0}; ///< The bidder must end with more than this share.
	BasisPoints expected{0}; ///< The public's expected acceptance at the offer's price (GetPublicAcceptance()).
};

/** What an offer would buy at a close. */
struct TenderOutcome {
	ShareCount public_tendered{0}; ///< Shares the public tenders.
	ShareCount available{0}; ///< Shares tendered in all.
	ShareCount bought{0}; ///< Shares bought: the tendered ones, up to the shares sought.
	bool succeeds = false; ///< Whether it buys anything and meets its condition.
};

TenderOutcome GetTenderOutcome(const TenderOutcomeInputs &inputs, BasisPoints noise);
BasisPoints GetTenderSuccessChance(const TenderOutcomeInputs &inputs);
BasisPoints GetTenderFillRatio(const TenderOutcomeInputs &inputs);
BasisPoints GetBidSupportWeight(BasisPoints success_chance, BasisPoints fill_ratio);
Money GetAcquisitionDebtKept(Money borrowed, ShareCount bought, ShareCount sought);

#endif /* TENDER_CALC_H */
