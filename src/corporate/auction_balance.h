/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file auction_balance.h Tunables of auctions. */

#ifndef AUCTION_BALANCE_H
#define AUCTION_BALANCE_H

#include "auction_type.h"

/** Months an auction is open: it opens with the month's work and closes with the next month's. */
static constexpr uint AUCTION_OPEN_MONTHS = 1;

/**
 * Discount of the reserve on the asset's value when the auction opens (20 %): the reserve is what the
 * public pays for an asset nobody bid for, a forced sale's price, and the lowest valid bid, so a friend
 * of the seller cannot buy it for a song.
 */
static constexpr BasisPoints AUCTION_PUBLIC_DISCOUNT{2'000};

/** The auctioneer's fee: a share of the price (2 %), out of the proceeds. Leaves the game economy. */
static constexpr BasisPoints AUCTION_FEE{200};

/** Most bids one auction keeps (one per company at most). */
static constexpr size_t AUCTION_MAX_BIDS = MAX_COMPANIES;
/** How many closed auctions the record of recent auctions keeps (their bidders see the results), newest last. */
static constexpr size_t AUCTION_RESULTS_KEPT = 16;

/**
 * Check the consistency of the auction tunables, at compile time.
 * @return True when the period, the discount and the fee make sense.
 */
constexpr bool IsAuctionBalanceValid()
{
	return AUCTION_OPEN_MONTHS > 0 && AUCTION_PUBLIC_DISCOUNT >= BASIS_POINTS_NONE && AUCTION_PUBLIC_DISCOUNT < BASIS_POINTS_FULL &&
			AUCTION_FEE >= BASIS_POINTS_NONE && AUCTION_FEE < BASIS_POINTS_FULL;
}
static_assert(IsAuctionBalanceValid(), "inconsistent auction balance");

#endif /* AUCTION_BALANCE_H */
