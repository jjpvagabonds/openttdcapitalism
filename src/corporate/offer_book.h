/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file offer_book.h The offer protocol: a saved, deterministic book of open offers between companies.
 *
 * Make → (Accept | Decline | Withdraw | Lapse | Void). The book enforces the protocol (who may
 * answer, who may withdraw, expiry, numbers never reused) and keeps only open offers; the system that
 * uses it checks and executes its own terms when an offer is accepted, and logs how offers end. A
 * system that reuses it: define a payload, keep an OfferBook<payload>, save its offers (the payload's
 * fields and the protocol's), call TakeLapsed() from the game loop and TakeInvolving() when a company
 * ceases to exist or merges. Offers are kept in the order of their numbers, so iteration is
 * deterministic.
 */

#ifndef OFFER_BOOK_H
#define OFFER_BOOK_H

#include "offer_type.h"

/**
 * The open offers of one kind between companies.
 * @tparam TPayload The terms.
 */
template <typename TPayload>
class OfferBook {
public:
	using OfferT = Offer<TPayload>; ///< One offer.

	std::vector<OfferT> offers; ///< The open offers, in the order of their numbers. Change only through the operations below; the savegame code loads it directly.
	uint32_t next_id = 1; ///< Number of the next offer; numbers are never reused, also not across a save and load.

	/** Drop every offer. */
	void Clear()
	{
		this->offers.clear();
		this->next_id = 1;
	}

	/**
	 * Find an open offer.
	 * @param id The offer.
	 * @return The offer, or nullptr when no such offer is open.
	 */
	const OfferT *Find(uint32_t id) const
	{
		for (const OfferT &offer : this->offers) {
			if (offer.id == id) return &offer;
		}
		return nullptr;
	}

	/**
	 * Count the open offers a company made.
	 * @param company The proposer.
	 * @return The number of its open offers.
	 */
	size_t CountMadeBy(CompanyID company) const
	{
		return static_cast<size_t>(std::ranges::count_if(this->offers, [company](const OfferT &offer) { return offer.from == company; }));
	}

	/**
	 * Check whether a company may answer (accept or decline) an offer now.
	 * @param id The offer.
	 * @param by The answering company.
	 * @param today Today.
	 * @return OfferRefusal::None, or why it may not.
	 */
	OfferRefusal CheckAnswer(uint32_t id, CompanyID by, TimerGameEconomy::Date today) const
	{
		const OfferT *offer = this->Find(id);
		if (offer == nullptr) return OfferRefusal::Unknown;
		if (offer->to != by) return OfferRefusal::NotAddressee;
		if (offer->HasExpired(today)) return OfferRefusal::Expired;
		return OfferRefusal::None;
	}

	/**
	 * Check whether a company may withdraw an offer.
	 * @param id The offer.
	 * @param by The withdrawing company.
	 * @return OfferRefusal::None, or why it may not.
	 */
	OfferRefusal CheckWithdraw(uint32_t id, CompanyID by) const
	{
		const OfferT *offer = this->Find(id);
		if (offer == nullptr) return OfferRefusal::Unknown;
		if (offer->from != by) return OfferRefusal::NotProposer;
		return OfferRefusal::None;
	}

	/**
	 * Make an offer; the system has checked its terms.
	 * @param from The proposer.
	 * @param to The addressee.
	 * @param payload The terms.
	 * @param today Today.
	 * @param expires The day it lapses; after today.
	 * @return The offer's number.
	 */
	uint32_t Make(CompanyID from, CompanyID to, const TPayload &payload, TimerGameEconomy::Date today, TimerGameEconomy::Date expires)
	{
		OfferT offer;
		offer.id = this->next_id++;
		offer.from = from;
		offer.to = to;
		offer.made = today;
		offer.expires = expires;
		offer.payload = payload;
		this->offers.push_back(offer);
		return offer.id;
	}

	/**
	 * Close an offer (accepted, declined or withdrawn) and take it out of the book.
	 * @param id The offer; it must be open.
	 * @return The offer.
	 */
	OfferT Take(uint32_t id)
	{
		auto it = std::ranges::find_if(this->offers, [id](const OfferT &offer) { return offer.id == id; });
		assert(it != this->offers.end());
		OfferT offer = *it;
		this->offers.erase(it);
		return offer;
	}

	/**
	 * Take every offer that has lapsed out of the book.
	 * @param today Today.
	 * @return The lapsed offers, in the order of their numbers.
	 */
	std::vector<OfferT> TakeLapsed(TimerGameEconomy::Date today)
	{
		std::vector<OfferT> lapsed;
		for (const OfferT &offer : this->offers) {
			if (offer.HasExpired(today)) lapsed.push_back(offer);
		}
		std::erase_if(this->offers, [today](const OfferT &offer) { return offer.HasExpired(today); });
		return lapsed;
	}

	/**
	 * Take every offer a company makes or receives out of the book: it ceases to exist or merges, and
	 * terms made with it no longer stand.
	 * @param company The company.
	 * @return The void offers, in the order of their numbers.
	 */
	std::vector<OfferT> TakeInvolving(CompanyID company)
	{
		std::vector<OfferT> taken;
		for (const OfferT &offer : this->offers) {
			if (offer.from == company || offer.to == company) taken.push_back(offer);
		}
		std::erase_if(this->offers, [company](const OfferT &offer) { return offer.from == company || offer.to == company; });
		return taken;
	}

	/**
	 * Check the protocol's invariants: numbers ascending and below the next number, distinct parties.
	 * @return A description of the first broken invariant, or std::nullopt.
	 */
	std::optional<std::string> FindInconsistency() const
	{
		uint32_t previous = 0;
		for (const OfferT &offer : this->offers) {
			if (offer.id <= previous || offer.id >= this->next_id) return fmt::format("offer {}: number out of order", offer.id);
			previous = offer.id;
			if (offer.from == offer.to || offer.from >= MAX_COMPANIES || offer.to >= MAX_COMPANIES) return fmt::format("offer {}: invalid parties", offer.id);
			if (offer.expires <= offer.made) return fmt::format("offer {}: expires before it was made", offer.id);
		}
		return std::nullopt;
	}
};

#endif /* OFFER_BOOK_H */
