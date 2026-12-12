/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file offer_type.h Types of the offer protocol: one company proposes terms to another, which
 * accepts or declines; an unanswered offer lapses.
 *
 * The protocol is independent of what is offered: a system defines the payload (the terms) and uses
 * an #OfferBook of it (offer_book.h). Loans between companies are the first user; treaties, tenders
 * and settlements are meant to be the next ones.
 */

#ifndef OFFER_TYPE_H
#define OFFER_TYPE_H

#include "../company_type.h"
#include "../timer/timer_game_economy.h"

/** Why the protocol refuses an answer or a withdrawal (before the system checks its terms). */
enum class OfferRefusal : uint8_t {
	None, ///< Allowed.
	Unknown, ///< No such open offer.
	NotAddressee, ///< Only the company the offer is addressed to may answer it.
	NotProposer, ///< Only the company that made the offer may withdraw it.
	Expired, ///< The offer has lapsed.

	End, ///< End marker.
};

/** How an offer ended, for the log. */
enum class OfferOutcome : uint8_t {
	Accepted, ///< The addressee accepted.
	Declined, ///< The addressee declined.
	Withdrawn, ///< The proposer withdrew it.
	Lapsed, ///< Nobody answered in time.
	Void, ///< A party ceased to exist or merged.
};

/**
 * One open offer. Offers are immutable: to change the terms, the proposer withdraws the offer and
 * makes a new one, which gets a new number, so an answer always concerns the terms it saw.
 * @tparam TPayload The terms of the system that uses the protocol.
 */
template <typename TPayload>
struct Offer {
	uint32_t id = 0; ///< The offer's number; never reused.
	CompanyID from = CompanyID::Invalid(); ///< The proposer.
	CompanyID to = CompanyID::Invalid(); ///< The addressee.
	TimerGameEconomy::Date made{}; ///< When it was made.
	TimerGameEconomy::Date expires{}; ///< It lapses at the start of this day.
	TPayload payload{}; ///< The terms.

	/**
	 * Check whether the offer has lapsed.
	 * @param today Today.
	 * @return True from the day it expires.
	 */
	bool HasExpired(TimerGameEconomy::Date today) const { return today >= this->expires; }

	/**
	 * Compare two offers field by field.
	 * @param other The offer to compare with.
	 * @return True when both are identical.
	 */
	bool operator==(const Offer &other) const = default;
};

#endif /* OFFER_TYPE_H */
