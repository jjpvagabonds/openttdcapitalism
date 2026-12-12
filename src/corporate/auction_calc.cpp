/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file auction_calc.cpp Pure formulas of auctions. */

#include "../stdafx.h"
#include "auction_calc.h"

#include "../safeguards.h"

/**
 * Get an auction's reserve: the asset's value less #AUCTION_PUBLIC_DISCOUNT, what the public pays when
 * nobody bids and the lowest valid bid.
 * @param value What the asset is worth when the auction opens.
 * @return The reserve, rounded down; at least one pound for an asset worth anything.
 */
Money GetAuctionReserve(Money value)
{
	if (value <= 0) return 0;
	return std::max<Money>(ApplyBasisPoints(value, BASIS_POINTS_FULL - AUCTION_PUBLIC_DISCOUNT, Rounding::Down), 1);
}

/**
 * Order the bids of an auction: the highest first; of equal bids the one placed first, then the
 * company with the lower number. Sealed bids reveal nothing until the auction closes, so the order
 * decides the winner alone.
 * @param bids The bids.
 * @return The bids, best first.
 */
std::vector<AuctionBid> RankAuctionBids(std::span<const AuctionBid> bids)
{
	std::vector<AuctionBid> ranked(bids.begin(), bids.end());
	std::ranges::sort(ranked, [](const AuctionBid &a, const AuctionBid &b) {
		if (a.amount != b.amount) return a.amount > b.amount;
		if (a.placed != b.placed) return a.placed < b.placed;
		return a.bidder < b.bidder;
	});
	return ranked;
}

/**
 * Get what a sale comes to: the price, the auctioneer's fee (rounded up) and what is left for the
 * claims and the seller.
 * @param winner The buyer; invalid for the public.
 * @param price What the buyer pays.
 * @return The outcome; price = fee + net.
 */
AuctionOutcome GetAuctionOutcome(CompanyID winner, Money price)
{
	AuctionOutcome outcome;
	outcome.winner = winner;
	outcome.price = std::max<Money>(price, 0);
	outcome.fee = std::min(ApplyBasisPoints(outcome.price, AUCTION_FEE, Rounding::Up), outcome.price);
	outcome.net = outcome.price - outcome.fee;
	return outcome;
}

/**
 * Split the net proceeds of a sale among its claims, in order, each up to what is owed on it.
 * @param net The net proceeds.
 * @param owed What is owed on each claim, in the order they are paid.
 * @return What each claim receives; the seller receives the rest (net less the sum).
 */
std::vector<Money> DistributeAuctionProceeds(Money net, std::span<const Money> owed)
{
	std::vector<Money> paid;
	Money left = std::max<Money>(net, 0);
	for (Money claim : owed) {
		const Money amount = std::min(left, std::max<Money>(claim, 0));
		paid.push_back(amount);
		left -= amount;
	}
	return paid;
}
