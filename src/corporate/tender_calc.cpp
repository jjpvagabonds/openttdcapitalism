/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file tender_calc.cpp Pure formulas of tender offers. */

#include "../stdafx.h"
#include "stock_calc.h"
#include "tender_calc.h"

#include "../safeguards.h"

/**
 * Get the lowest price an offer may have now: the minimum premium over the target's market price, and
 * at least the minimum step over the best rival offer, so that a contest moves up by real steps.
 * @param market_price The target's market price without any offer.
 * @param best_rival_price The best price of another open offer for the target; zero if none.
 * @return The lowest price allowed, rounded up.
 */
SharePrice GetTenderMinimumPrice(SharePrice market_price, SharePrice best_rival_price)
{
	SharePrice minimum = ScaleSharePrice(market_price, BASIS_POINTS_FULL + TENDER_MIN_PREMIUM, Rounding::Up);
	if (best_rival_price > 0) minimum = std::max(minimum, ScaleSharePrice(best_rival_price, BASIS_POINTS_FULL + TENDER_MIN_STEP, Rounding::Up));
	return ClampSharePrice(minimum);
}

/**
 * Get the most an offer can cost: its price times the shares it seeks. This is the escrow.
 * @param price The price per share.
 * @param shares The shares sought.
 * @return The consideration, rounded up.
 */
Money GetTenderConsideration(SharePrice price, ShareCount shares)
{
	return GetSharesValue(shares, price, Rounding::Up);
}

/**
 * Get the advisers' fee of a launch or a raise.
 * @param consideration_added The consideration the launch or the raise adds; nothing for a raise that adds none.
 * @return The fee, rounded up.
 */
Money GetTenderAdviserFee(Money consideration_added)
{
	return ApplyBasisPoints(std::max<Money>(consideration_added, 0), TENDER_ADVISER_FEE, Rounding::Up);
}

/**
 * Get what an offer that ends without buying costs its bidder on top of the fee it paid.
 * @param consideration The offer's consideration (its escrow).
 * @return The cost, rounded up.
 */
Money GetTenderFailureCost(Money consideration)
{
	return ApplyBasisPoints(std::max<Money>(consideration, 0), TENDER_FAILURE_COST, Rounding::Up);
}

/**
 * Get the fewest shares an offer may seek: a share of the target's shares, or every share there is to
 * buy if fewer are left.
 * @param total_shares The target's shares outstanding.
 * @param available The shares the public and the other holders own.
 * @return The minimum; at least one share.
 */
ShareCount GetTenderMinimumSought(ShareCount total_shares, ShareCount available)
{
	const ShareCount minimum = GetSharesForStake(total_shares, TENDER_MIN_SOUGHT);
	return std::max(std::min(minimum, available), ShareCount{1});
}

/**
 * Check whether a bidder's holding meets an offer's condition: more than the condition's share of the
 * target's shares. A condition of 50 % is control, as a merger needs it; zero is met by any holding.
 * @param held The bidder's holding after the close.
 * @param total_shares The target's shares outstanding.
 * @param condition The condition.
 * @return True when met.
 */
bool MeetsTenderCondition(ShareCount held, ShareCount total_shares, BasisPoints condition)
{
	if (total_shares <= 0) return false;
	if (condition <= 0) return held > 0;
	return MulDivSaturating(held.base(), BASIS_POINTS_PER_UNIT, 1, Rounding::Down) > MulDivSaturating(total_shares.base(), condition.base(), 1, Rounding::Down);
}

/**
 * Check whether an offer's condition can be met at all: if every share sought is bought.
 * @param held The bidder's holding now.
 * @param sought The shares sought.
 * @param total_shares The target's shares outstanding.
 * @param condition The condition.
 * @return True when reachable.
 */
bool IsTenderConditionReachable(ShareCount held, ShareCount sought, ShareCount total_shares, BasisPoints condition)
{
	return MeetsTenderCondition(held + sought, total_shares, condition);
}

/**
 * Get the shares a bidder must buy to meet a condition: the fewest that take its holding above the
 * condition's share of the target (MeetsTenderCondition()).
 * @param held The bidder's holding now.
 * @param total_shares The target's shares outstanding.
 * @param condition The condition; zero asks for any holding at all.
 * @return The shares; zero when the holding meets the condition already (or there are no shares).
 */
ShareCount GetTenderSharesForCondition(ShareCount held, ShareCount total_shares, BasisPoints condition)
{
	if (total_shares <= 0) return ShareCount{0};
	const int64_t needed = condition <= 0 ? 1 : MulDivSaturating(total_shares.base(), condition.base(), BASIS_POINTS_PER_UNIT, Rounding::Down) + 1;
	return ShareCount{std::max<int64_t>(needed - held.base(), 0)};
}

/**
 * Get how much more than the market price the public holds out for: loyal to a company that pays a
 * reliable dividend, eager to sell one whose rating is poor.
 * @param dividend_bonus What the target's dividend record adds to its multiple.
 * @param credit_adjustment What the target's rating does to its multiple.
 * @return The loyalty, within #TENDER_LOYALTY_MAX either way.
 */
BasisPoints GetPublicLoyalty(BasisPoints dividend_bonus, BasisPoints credit_adjustment)
{
	const int64_t dividend = MulDivSaturating(dividend_bonus.base(), TENDER_LOYALTY_DIVIDEND_WEIGHT.base(), BASIS_POINTS_PER_UNIT, Rounding::TowardZero);
	const int64_t credit = MulDivSaturating(credit_adjustment.base(), TENDER_LOYALTY_CREDIT_WEIGHT.base(), BASIS_POINTS_PER_UNIT, Rounding::TowardZero);
	return BasisPoints{static_cast<int32_t>(std::clamp<int64_t>(dividend + credit, -TENDER_LOYALTY_MAX.base(), TENDER_LOYALTY_MAX.base()))};
}

/**
 * Estimate the share of the public float that tenders to an offer. The public weighs the offer against
 * its reservation price: the higher of the market price and the fair value (a holder does not sell
 * below what the share is worth, nor below what the market pays), times its loyalty. At exactly that
 * price #TENDER_ACCEPTANCE_BASE tenders; every unit of premium adds #TENDER_ACCEPTANCE_PER_PREMIUM, up
 * to #TENDER_ACCEPTANCE_MAX. The price enters only through the premium, which grows with it, so a
 * better price never attracts fewer shares. The close adds a bounded random deviation
 * (ApplyAcceptanceNoise()); the estimate gives its range, which is what a bidder's bankers know.
 * @param inputs The offer and the target.
 * @return The estimate.
 */
TenderAcceptanceEstimate EstimatePublicAcceptance(const TenderAcceptanceInputs &inputs)
{
	TenderAcceptanceEstimate estimate;
	estimate.loyalty = GetPublicLoyalty(inputs.dividend_bonus, inputs.credit_adjustment);
	const SharePrice reference = std::max({inputs.market_price, inputs.fair_value, STOCK_MIN_PRICE});
	estimate.reservation_price = ClampSharePrice(ScaleSharePrice(reference, BASIS_POINTS_FULL + estimate.loyalty, Rounding::Up));
	estimate.premium = ToBasisPoints(inputs.offer_price.base() - estimate.reservation_price.base(), estimate.reservation_price.base(), Rounding::Down);
	const int64_t acceptance = TENDER_ACCEPTANCE_BASE.base() + MulDivSaturating(estimate.premium.base(), TENDER_ACCEPTANCE_PER_PREMIUM.base(), BASIS_POINTS_PER_UNIT, Rounding::Down);
	estimate.expected = BasisPoints{static_cast<int32_t>(std::clamp<int64_t>(acceptance, 0, TENDER_ACCEPTANCE_MAX.base()))};
	estimate.low = ApplyAcceptanceNoise(estimate.expected, BasisPoints{-TENDER_ACCEPTANCE_NOISE.base()});
	estimate.high = ApplyAcceptanceNoise(estimate.expected, TENDER_ACCEPTANCE_NOISE);
	return estimate;
}

/**
 * Get the share of the public float expected to tender to an offer (EstimatePublicAcceptance()).
 * @param inputs The offer and the target.
 * @return The expected acceptance.
 */
BasisPoints GetPublicAcceptance(const TenderAcceptanceInputs &inputs)
{
	return EstimatePublicAcceptance(inputs).expected;
}

/**
 * Get the lowest price at which the public is expected to tender all it ever tenders (#TENDER_ACCEPTANCE_MAX):
 * a bidder that pays more buys no more acceptance, only a better chance against the noise of the close and
 * against rival offers.
 * @param reservation_price The price the public weighs an offer against (TenderAcceptanceEstimate::reservation_price).
 * @return The price; the premium over the reservation price that the acceptance's ceiling needs, rounded up.
 */
SharePrice GetTenderFullAcceptancePrice(SharePrice reservation_price)
{
	const int64_t premium = MulDivSaturating(TENDER_ACCEPTANCE_MAX.base() - TENDER_ACCEPTANCE_BASE.base(), BASIS_POINTS_PER_UNIT, TENDER_ACCEPTANCE_PER_PREMIUM.base(), Rounding::Up);
	return ClampSharePrice(ScaleSharePrice(reservation_price, BasisPoints{static_cast<int32_t>(BASIS_POINTS_FULL.base() + premium)}, Rounding::Up));
}

/**
 * Turn a random number into the public's deviation from its expected acceptance at a close: uniform
 * over whole basis points within #TENDER_ACCEPTANCE_NOISE either way.
 * @param random A full-range random number of the game.
 * @return The deviation.
 */
BasisPoints DrawAcceptanceNoise(uint32_t random)
{
	const uint32_t span = static_cast<uint32_t>(2 * TENDER_ACCEPTANCE_NOISE.base() + 1);
	return BasisPoints{static_cast<int32_t>(ScaleRandomNumber(random, span)) - TENDER_ACCEPTANCE_NOISE.base()};
}

/**
 * Apply the public's deviation to its expected acceptance.
 * @param expected The expected acceptance.
 * @param noise The deviation.
 * @return The acceptance, within zero and #TENDER_ACCEPTANCE_MAX.
 */
BasisPoints ApplyAcceptanceNoise(BasisPoints expected, BasisPoints noise)
{
	return BasisPoints{std::clamp<int32_t>(expected.base() + noise.base(), 0, TENDER_ACCEPTANCE_MAX.base())};
}

/**
 * Get the shares the public tenders.
 * @param public_float The public float.
 * @param acceptance The share of it that tenders.
 * @return The shares, rounded down.
 */
ShareCount GetPublicTendered(ShareCount public_float, BasisPoints acceptance)
{
	if (public_float <= 0 || acceptance <= 0) return ShareCount{0};
	return std::min(ShareCount{MulDivSaturating(public_float.base(), acceptance.base(), BASIS_POINTS_PER_UNIT, Rounding::Down)}, public_float);
}

/**
 * Allocate the shares an over-subscribed offer buys among those who tendered, in proportion to what
 * each tendered (rounded down); the shares the rounding leaves go one each to the tenderers in order.
 * An offer that is not over-subscribed buys everything tendered.
 * @param sought The most shares the offer buys.
 * @param tendered What each tenderer tendered, in a fixed order (the public first, then the companies by index).
 * @return What is bought from each, in the same order; the sum is min(sought, the sum tendered).
 */
std::vector<ShareCount> AllocateProRata(ShareCount sought, std::span<const ShareCount> tendered)
{
	std::vector<ShareCount> bought(tendered.begin(), tendered.end());
	ShareCount total{0};
	for (const ShareCount &shares : tendered) total += std::max(shares, ShareCount{0});
	if (total <= sought) return bought;

	ShareCount allocated{0};
	for (size_t i = 0; i < bought.size(); i++) {
		bought[i] = tendered[i] <= 0 ? ShareCount{0} : ShareCount{MulDivSaturating(tendered[i].base(), sought.base(), total.base(), Rounding::Down)};
		allocated += bought[i];
	}
	ShareCount left = sought - allocated;
	for (size_t i = 0; i < bought.size() && left > 0; i++) {
		if (bought[i] >= tendered[i]) continue;
		bought[i]++;
		left--;
	}
	return bought;
}

/**
 * Get what an offer buys at its close for a given deviation of the public.
 * @param inputs The offer and the target.
 * @param noise The public's deviation from its expected acceptance.
 * @return The outcome.
 */
TenderOutcome GetTenderOutcome(const TenderOutcomeInputs &inputs, BasisPoints noise)
{
	TenderOutcome outcome;
	outcome.public_tendered = GetPublicTendered(inputs.public_float, ApplyAcceptanceNoise(inputs.expected, noise));
	outcome.available = outcome.public_tendered + std::max(inputs.companies_tendered, ShareCount{0});
	outcome.bought = std::min(outcome.available, inputs.sought);
	outcome.succeeds = outcome.bought > 0 && MeetsTenderCondition(inputs.held + outcome.bought, inputs.total_shares, inputs.condition);
	return outcome;
}

/**
 * Get the chance that an offer succeeds at its close, over the public's possible deviations (uniform
 * over whole basis points). More acceptance never buys less, so success holds from some deviation on;
 * it is found by bisection.
 * @param inputs The offer and the target.
 * @return The chance, from zero to 100 %.
 */
BasisPoints GetTenderSuccessChance(const TenderOutcomeInputs &inputs)
{
	const int32_t noise = TENDER_ACCEPTANCE_NOISE.base();
	if (!GetTenderOutcome(inputs, BasisPoints{noise}).succeeds) return BASIS_POINTS_NONE;
	if (GetTenderOutcome(inputs, BasisPoints{-noise}).succeeds) return BASIS_POINTS_FULL;
	/* Invariant: fails at low, succeeds at high. */
	int32_t low = -noise;
	int32_t high = noise;
	while (high - low > 1) {
		const int32_t mid = low + (high - low) / 2;
		if (GetTenderOutcome(inputs, BasisPoints{mid}).succeeds) {
			high = mid;
		} else {
			low = mid;
		}
	}
	return ToBasisPoints(noise - high + 1, 2 * noise + 1, Rounding::Down);
}

/**
 * Get the share of a tendered share an offer is expected to buy: all of it, unless more is expected to
 * be tendered than the offer seeks.
 * @param inputs The offer and the target.
 * @return The ratio at the public's expected acceptance; zero when nothing is expected.
 */
BasisPoints GetTenderFillRatio(const TenderOutcomeInputs &inputs)
{
	const TenderOutcome expected = GetTenderOutcome(inputs, BASIS_POINTS_NONE);
	if (expected.available <= 0 || inputs.sought <= 0) return BASIS_POINTS_NONE;
	return std::min(ToBasisPoints(inputs.sought.base(), expected.available.base(), Rounding::Down), BASIS_POINTS_FULL);
}

/**
 * Get how far the market moves a target's price towards an offer's: #TENDER_PRICE_CONFIDENCE for an
 * offer sure to succeed and to buy every share tendered, less for doubt (the chance it fails) and for
 * the shares it will not buy (an over-subscribed offer buys part of each holding).
 * @param success_chance The chance the offer succeeds (GetTenderSuccessChance()).
 * @param fill_ratio The share of a tendered share it buys (GetTenderFillRatio()).
 * @return The weight of the offer's price in the market price.
 */
BasisPoints GetBidSupportWeight(BasisPoints success_chance, BasisPoints fill_ratio)
{
	const int64_t chance = std::clamp<int64_t>(success_chance.base(), 0, BASIS_POINTS_PER_UNIT);
	const int64_t fill = std::clamp<int64_t>(fill_ratio.base(), 0, BASIS_POINTS_PER_UNIT);
	const int64_t weight = MulDivSaturating(MulDivSaturating(TENDER_PRICE_CONFIDENCE.base(), chance, BASIS_POINTS_PER_UNIT, Rounding::Down), fill, BASIS_POINTS_PER_UNIT, Rounding::Down);
	return BasisPoints{static_cast<int32_t>(weight)};
}

/**
 * Get what a bank keeps lending after an offer it financed closed: its loan in proportion to the shares
 * bought, which secure it; the rest is repaid from the escrow.
 * @param borrowed What the bank lent for the offer.
 * @param bought The shares the offer bought.
 * @param sought The shares it sought.
 * @return The loan kept, rounded up; at most what was lent.
 */
Money GetAcquisitionDebtKept(Money borrowed, ShareCount bought, ShareCount sought)
{
	if (borrowed <= 0 || bought <= 0 || sought <= 0) return 0;
	if (bought >= sought) return borrowed;
	return std::min<Money>(MulDivSaturating(static_cast<int64_t>(borrowed), bought.base(), sought.base(), Rounding::Up), borrowed);
}
