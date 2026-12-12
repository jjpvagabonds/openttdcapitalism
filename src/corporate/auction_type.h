/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file auction_type.h Types of auctions: an asset is sold to the highest bidder.
 *
 * An auction is announced, open for a stated period, takes sealed bids from every company that may
 * hold the asset (but the seller and its creditors), and is won by the highest bid the bidder can
 * pay when it closes; without a valid bid the public buys the asset at the reserve. The proceeds, less
 * the auctioneer's fee, pay the claims of the auction in order (each up to what is owed when it
 * closes); what is left goes to the seller. Seized collateral is the first thing sold this way;
 * industries (M3) and the assets of an insolvent company are meant to follow.
 */

#ifndef AUCTION_TYPE_H
#define AUCTION_TYPE_H

#include "debt_type.h"

/** Why an asset is auctioned. The numeric values are saved: append only. */
enum class AuctionReason : uint8_t {
	Seizure, ///< A creditor seized a pledged asset.
	Liquidation, ///< A company in liquidation sells its assets; the proceeds go to its estate, which pays its creditors in order of seniority.

	End, ///< End marker.
};

/** One sealed bid. */
struct AuctionBid {
	CompanyID bidder = CompanyID::Invalid(); ///< The bidding company.
	Money amount = 0; ///< What it offers to pay.
	TimerGameEconomy::Date placed{}; ///< When it bid (or last changed its bid): the earlier of equal bids wins.

	/**
	 * Compare two bids field by field.
	 * @param other The bid to compare with.
	 * @return True when both are identical.
	 */
	bool operator==(const AuctionBid &other) const = default;
};

/** A claim the proceeds of an auction pay, up to what is owed on the debt when the auction closes. */
struct AuctionClaim {
	DebtRef debt{}; ///< The debt paid.
	Creditor creditor{}; ///< Who is paid.

	/**
	 * Compare two claims field by field.
	 * @param other The claim to compare with.
	 * @return True when both are identical.
	 */
	bool operator==(const AuctionClaim &other) const = default;
};

/** One auction. Saved. */
struct Auction {
	uint32_t id = 0; ///< The auction's number; never reused.
	AuctionReason reason = AuctionReason::Seizure; ///< Why the asset is sold.
	AssetRef asset{}; ///< What is sold.
	CompanyID seller = CompanyID::Invalid(); ///< Whose asset it is; it receives what the claims leave.
	uint32_t lien = 0; ///< The lien whose seizure the auction sells, if any.
	std::vector<AuctionClaim> claims{}; ///< The claims the proceeds pay, in order.
	Money reserve = 0; ///< The lowest valid bid, and what the public pays without one: the asset's value when it opened, less a discount.
	TimerGameEconomy::Date opened{}; ///< When it opened.
	TimerGameEconomy::Date closes{}; ///< It closes with the monthly work of this day (the first of a month); bids are taken until then.
	std::vector<AuctionBid> bids{}; ///< The bids, one per bidder, in the order placed.

	/**
	 * Compare two auctions field by field.
	 * @param other The auction to compare with.
	 * @return True when both are identical.
	 */
	bool operator==(const Auction &other) const = default;
};

/** How an auction ended, kept in the record of recent auctions (AuctionHouse::results) for the windows. */
struct AuctionResult {
	uint32_t id = 0; ///< The auction.
	AuctionReason reason = AuctionReason::Seizure; ///< Why the asset was sold.
	AssetRef asset{}; ///< What was sold.
	CompanyID seller = CompanyID::Invalid(); ///< Whose asset it was; invalid once it ceased to exist.
	Money reserve = 0; ///< The reserve.
	TimerGameEconomy::Date closed{}; ///< When it closed.
	CompanyID winner = CompanyID::Invalid(); ///< The buyer; invalid for the public (or a cancelled auction).
	Money price = 0; ///< What the buyer paid; zero for a cancelled auction.
	bool cancelled = false; ///< Whether it ended without a sale: the asset ceased to exist.
	std::vector<AuctionBid> bids{}; ///< The sealed bids it had at the close, revealed now.

	/**
	 * Compare two results field by field.
	 * @param other The result to compare with.
	 * @return True when both are identical.
	 */
	bool operator==(const AuctionResult &other) const = default;
};

/** What a closed auction comes to. */
struct AuctionOutcome {
	CompanyID winner = CompanyID::Invalid(); ///< The highest valid bidder; invalid when the public buys.
	Money price = 0; ///< What the buyer pays.
	Money fee = 0; ///< The auctioneer's fee, out of the price.
	Money net = 0; ///< What the claims and the seller share: the price less the fee.
};

#endif /* AUCTION_TYPE_H */
