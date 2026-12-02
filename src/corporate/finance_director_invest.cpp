/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file finance_director_invest.cpp The director's investments: the portfolio of rivals' shares (bought
 * on what they promise, held for a year, sold for a reason) and auction lots bought below their value.
 * The last module of a review: it spends what the others left.
 */

#include "../stdafx.h"
#include "finance_director_review.h"
#include "stock_calc.h"

#include "../safeguards.h"

/**
 * Check whether a director would buy a rival as an investment: listed and earning, open to more of the
 * director's money (below the stake cap, not the raid target, not traded this review), a dividend payer
 * for those who only buy those, not falling (the market is still turning against it: buying now would
 * fight the market), and promising clearly more than the fees over a year (GetDirectorExpectedReturn(),
 * against the profile's #DirectorProfile::buy_return).
 * @param r The review.
 * @param rival The rival.
 * @return True when it is worth buying.
 */
static bool IsWorthBuying(const DirectorReview &r, const DirectorRival &rival)
{
	if (!rival.listed || rival.buy_max <= 0 || rival.annual_earnings <= 0 || rival.id == r.decision.memory.raid_target || r.traded.Test(rival.id)) return false;
	if (r.profile.dividend_payers_only && rival.dividend_yield < DIRECTOR_INVEST_MIN_YIELD) return false;
	if (rival.held >= GetSharesForStake(rival.total_shares, r.profile.stake_cap)) return false;
	if (rival.sentiment_change.base() <= -DIRECTOR_FALLING_SENTIMENT.base()) return false;
	return GetDirectorExpectedReturn(rival) >= r.profile.buy_return;
}

/**
 * Get why a director sells a holding it may sell (not the raid target, held for the minimum period): it
 * trades well above fair value, its outlook turned (#DIRECTOR_SELL_RETURN, far below any buying threshold,
 * so a holding is not sold at the first wobble), or, for a conservative, it stopped paying or makes losses.
 * @param r The review.
 * @param rival The holding.
 * @return The reason, or DirectorReason::End to keep it.
 */
static DirectorReason GetSellReason(const DirectorReview &r, const DirectorRival &rival)
{
	if (GetPriceGap(rival.price, rival.fair_value) >= r.profile.sell_premium) return DirectorReason::SellOvervalued;
	if (GetDirectorExpectedReturn(rival) <= DIRECTOR_SELL_RETURN) return DirectorReason::SellOutlook;
	if (r.profile.dividend_payers_only && (rival.annual_earnings <= 0 || rival.dividend_yield <= 0)) return DirectorReason::SellWeakIssuer;
	return DirectorReason::End;
}

/**
 * The portfolio. Spare cash earns nothing in the bank, so a director puts part of it into rivals' shares;
 * but a share below fair value is no bargain for that alone (the market's mood is as likely to sink
 * further), so a director buys only what promises clearly more than the round trip's fees over a year
 * (IsWorthBuying()), the best of them, up to the profile's stake cap, one company a month. It holds what
 * it bought for #DIRECTOR_MIN_HOLDING_MONTHS and sells only for a reason (GetSellReason()), so it does not
 * trade in and out and pay the broker for noise; the buying and selling thresholds are far apart.
 * @param r The review.
 */
static void ReviewPortfolio(DirectorReview &r)
{
	for (const DirectorRival &rival : r.snapshot.rivals) {
		if (rival.held <= 0 || r.IsStrategicHolding(rival) || r.traded.Test(rival.id)) continue;
		const int64_t sellable = r.GetSellableShares(rival);
		if (sellable <= 0 || r.decision.memory.months_held[rival.id] < DIRECTOR_MIN_HOLDING_MONTHS) continue;
		const DirectorReason reason = GetSellReason(r, rival);
		if (reason == DirectorReason::End) continue;
		const BasisPoints detail = reason == DirectorReason::SellOutlook ? GetDirectorExpectedReturn(rival) : GetPriceGap(rival.price, rival.fair_value);
		r.Sell(rival, sellable, reason, detail);
	}

	if (r.budget.own <= 0) return;
	const BasisPoints conviction{DIRECTOR_MIN_CONVICTION.base() + static_cast<int32_t>(ScaleRandomNumber(r.snapshot.random, static_cast<uint32_t>(BASIS_POINTS_PER_UNIT - DIRECTOR_MIN_CONVICTION.base() + 1)))};
	const Money invest = std::min(ApplyBasisPoints(ApplyBasisPoints(r.budget.own, r.profile.invest_share, Rounding::Down), conviction, Rounding::Down), r.budget.liquid);

	const DirectorRival *best = nullptr;
	for (const DirectorRival &rival : r.snapshot.rivals) {
		if (!IsWorthBuying(r, rival)) continue;
		if (best == nullptr || GetDirectorExpectedReturn(rival) > GetDirectorExpectedReturn(*best)) best = &rival;
	}
	if (best == nullptr) return;

	/* Up to the stake cap: the cap's share count rounded down, so the stake stays below it. */
	const ShareCount cap{MulDivSaturating(best->total_shares.base(), r.profile.stake_cap.base(), BASIS_POINTS_PER_UNIT, Rounding::Down)};
	auto cost = [&](int64_t count) { return r.GetPurchaseCost(*best, count); };
	const int64_t shares = GetDirectorAffordableCount(std::min((cap - best->held).base(), best->buy_max), invest, cost);
	if (shares <= 0 || cost(shares) < r.min_trade) return;
	r.Buy(*best, shares, DirectorReason::BuyOutlook, GetDirectorExpectedReturn(*best));
}

/**
 * Auction lots as investments. A lot of shares is sold whole below its value (the reserve is the value less
 * the public's discount) and is announced a month ahead, so it is a real discount on the market, not the
 * market's mood: a director bids its profile's share of the lot's value for a lot of a sound issuer it
 * would hold anyway (earning, within its stake cap). The bid stays committed until the close: it comes out
 * of the budget now. One bid per review, the largest discount first; a bid already placed stands.
 * @param r The review.
 */
static void ReviewAuctionLots(DirectorReview &r)
{
	if (!r.credit.banking) return;
	const DirectorAuction *best = nullptr;
	Money best_bid = 0;
	for (const DirectorAuction &lot : r.credit.auctions) {
		/* A standing bid stands (the review's budget has it committed already). */
		if (lot.own_bid > 0 || lot.bid_refusal != DebtRefusal::None || lot.issuer == r.decision.memory.raid_target) continue;
		const DirectorRival *issuer = r.FindRival(lot.issuer);
		if (issuer == nullptr || !issuer->listed || issuer->annual_earnings <= 0) continue;
		if (r.profile.dividend_payers_only && issuer->dividend_yield < DIRECTOR_INVEST_MIN_YIELD) continue;
		if (GetStakeShare(issuer->held, issuer->total_shares) + lot.stake >= r.profile.stake_cap) continue;
		const Money bid = std::max(ApplyBasisPoints(lot.value, r.credit_profile.auction_bid, Rounding::Down), lot.reserve);
		if (bid >= lot.value || bid > r.budget.own || bid > r.budget.liquid) continue;
		if (best == nullptr || lot.value - bid > best->value - best_bid) {
			best = &lot;
			best_bid = bid;
		}
	}
	if (best == nullptr) return;
	DirectorAction action{DirectorActionKind::Bid, DirectorReason::BidAsInvestment, best->issuer, static_cast<int64_t>(best_bid), SharePrice{0}, -best_bid,
			ToBasisPoints(static_cast<int64_t>(best->value - best_bid), static_cast<int64_t>(std::max<Money>(best->value, 1)), Rounding::Down)};
	action.subject = best->id;
	r.Push(action);
	r.budget.own -= best_bid;
	r.budget.liquid -= best_bid;
}

/**
 * Investments: auction lots first (a lot is a discount the market does not give), then the portfolio.
 * @param r The review.
 */
void ReviewInvestments(DirectorReview &r)
{
	ReviewAuctionLots(r);
	ReviewPortfolio(r);
}
