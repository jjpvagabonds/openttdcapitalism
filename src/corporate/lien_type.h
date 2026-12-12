/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file lien_type.h Types of liens: security interests in a company's assets for a debt.
 *
 * A pledged asset stays with its owner (its dividends too) but cannot be sold or otherwise disposed
 * of. When the debt it secures is in default beyond its grace, the creditor seizes it: a lending
 * company that chose to keep collateral takes shares worth what is owed, otherwise the asset is
 * auctioned (auction_type.h) and the proceeds pay the debt.
 */

#ifndef LIEN_TYPE_H
#define LIEN_TYPE_H

#include "debt_type.h"

/** Actions on collateral and auctions (#CMD_COLLATERAL). The numeric values are sent over the network: append only. */
enum class CollateralAction : uint8_t {
	Pledge, ///< Pledge shares to a bank, which then lends more against them. Lender, issuer and shares.
	Release, ///< End a pledge to a bank that its loan no longer needs. Subject: the lien.
	Bid, ///< Bid in an auction, or change the bid. Subject: the auction; amount: the bid.
	WithdrawBid, ///< Withdraw a bid. Subject: the auction.

	End, ///< End marker.
};

/** State of a lien. The numeric values are saved: append only. */
enum class LienState : uint8_t {
	Pledged, ///< The asset secures the debt; the owner keeps it.
	Seized, ///< The creditor seized the asset; it is being auctioned.

	End, ///< End marker.
};

/** One security interest. Saved. */
struct Lien {
	uint32_t id = 0; ///< The lien's number; never reused.
	CompanyID owner = CompanyID::Invalid(); ///< Who pledged the asset (the debtor).
	Creditor creditor{}; ///< Who holds the security.
	DebtRef debt{}; ///< The debt it secures.
	AssetRef asset{}; ///< The asset pledged.
	LienState state = LienState::Pledged; ///< Pledged or seized.
	TimerGameEconomy::Date since{}; ///< When it was pledged.
	uint32_t auction = 0; ///< The auction selling the asset, while seized.

	/**
	 * Compare two liens field by field.
	 * @param other The lien to compare with.
	 * @return True when both are identical.
	 */
	bool operator==(const Lien &other) const = default;
};

/** A pledge or a release, with everything the debt market needs to check it. */
struct LienQuote {
	DebtRefusal refusal = DebtRefusal::None; ///< Why it is refused; DebtRefusal::None when allowed.
	AssetRef asset{}; ///< The asset.
	Money value = 0; ///< What it is worth now.
	Money lending_value = 0; ///< What the bank lends against it.
	Money limit_after = 0; ///< The bank's limit for the company afterwards.

	/**
	 * Check whether the action is allowed.
	 * @return True when nothing refuses it.
	 */
	constexpr bool IsAllowed() const { return this->refusal == DebtRefusal::None; }
};

#endif /* LIEN_TYPE_H */
