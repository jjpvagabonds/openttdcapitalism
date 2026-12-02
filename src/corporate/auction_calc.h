/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file auction_calc.h Pure formulas of auctions: the reserve, the order of the bids, the fee and the split of the proceeds. No game state is read. */

#ifndef AUCTION_CALC_H
#define AUCTION_CALC_H

#include "auction_balance.h"

Money GetAuctionReserve(Money value);
std::vector<AuctionBid> RankAuctionBids(std::span<const AuctionBid> bids);
AuctionOutcome GetAuctionOutcome(CompanyID winner, Money price);
std::vector<Money> DistributeAuctionProceeds(Money net, std::span<const Money> owed);

#endif /* AUCTION_CALC_H */
