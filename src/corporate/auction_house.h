/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file auction_house.h The auction house: every open auction and its sealed bids, as a
 * self-contained model.
 *
 * A general facility for "an asset is sold to the highest bidder": it knows the asset only as an
 * #AssetRef and the proceeds only as a list of claims. Whoever opens an auction states what is sold,
 * by whom, the reserve, the closing date and the claims; the debt market closes it (checking the
 * bidders' cash and the asset class's rules, applying the transfer and paying the claims). The
 * protocol rules live here: who may bid (not the seller, not a creditor of the claims), one bid per
 * company that may be raised, lowered or withdrawn until the close, and the ranking of the bids.
 */

#ifndef AUCTION_HOUSE_H
#define AUCTION_HOUSE_H

#include "auction_calc.h"

/** Every open auction. */
class AuctionHouse {
public:
	std::vector<Auction> auctions; ///< The open auctions, in the order of their numbers. Change only through the operations below; the savegame code loads it directly.
	uint32_t next_id = DEBT_FIRST_ID; ///< Number of the next auction.
	std::vector<AuctionResult> results; ///< The record of recent auctions: how the last #AUCTION_RESULTS_KEPT closed, oldest first.

	void Clear();
	const Auction *Find(uint32_t id) const;
	uint32_t Open(AuctionReason reason, const AssetRef &asset, CompanyID seller, uint32_t lien, const std::vector<AuctionClaim> &claims, Money reserve, TimerGameEconomy::Date today, TimerGameEconomy::Date closes);

	static bool IsExcluded(const Auction &auction, CompanyID company);
	DebtRefusal CheckBid(uint32_t id, CompanyID bidder, Money amount, TimerGameEconomy::Date today) const;
	void PlaceBid(uint32_t id, CompanyID bidder, Money amount, TimerGameEconomy::Date today);
	DebtRefusal CheckWithdraw(uint32_t id, CompanyID bidder, TimerGameEconomy::Date today) const;
	void WithdrawBid(uint32_t id, CompanyID bidder);
	const AuctionBid *FindBid(uint32_t id, CompanyID bidder) const;

	std::vector<uint32_t> GetDue(TimerGameEconomy::Date today) const;
	void RecordResult(const Auction &auction, CompanyID winner, Money price, bool cancelled, TimerGameEconomy::Date today);
	Auction Take(uint32_t id);
	void ReplaceCompany(CompanyID from, CompanyID to);
	void DropBidder(CompanyID company);

	std::optional<std::string> FindInconsistency() const;

private:
	Auction *FindMutable(uint32_t id);
};

#endif /* AUCTION_HOUSE_H */
