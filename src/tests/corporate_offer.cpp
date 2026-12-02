/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_offer.cpp Tests of the offer protocol on its own, with a payload of its own (any
 * system may reuse it): who may answer and withdraw, expiry, numbers never reused, lapse and void.
 */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../corporate/offer_book.h"

#include "../safeguards.h"

/** The terms of a made-up system that reuses the protocol (a treaty, say). */
struct TestTreaty {
	int years = 0; ///< Its length.

	/**
	 * Compare two treaties.
	 * @param other The treaty to compare with.
	 * @return True when equal.
	 */
	bool operator==(const TestTreaty &other) const = default;
};

TEST_CASE("Offer protocol - make, answer, withdraw, lapse and void", "[corporate]")
{
	OfferBook<TestTreaty> book;
	const CompanyID a{0};
	const CompanyID b{1};
	const CompanyID c{2};
	const TimerGameEconomy::Date today{100};
	const TimerGameEconomy::Date expires{130};

	const uint32_t first = book.Make(a, b, {5}, today, expires);
	const uint32_t second = book.Make(a, c, {7}, today, expires);
	const uint32_t third = book.Make(c, a, {9}, today, TimerGameEconomy::Date{110});
	CHECK(first == 1);
	CHECK(second == 2);
	CHECK(third == 3);
	CHECK(book.CountMadeBy(a) == 2);
	CHECK(book.Find(second)->payload.years == 7);
	CHECK_FALSE(book.FindInconsistency().has_value());

	/* Only the addressee answers, only before the offer lapses. */
	CHECK(book.CheckAnswer(first, b, today) == OfferRefusal::None);
	CHECK(book.CheckAnswer(first, a, today) == OfferRefusal::NotAddressee);
	CHECK(book.CheckAnswer(first, c, today) == OfferRefusal::NotAddressee);
	CHECK(book.CheckAnswer(first, b, expires) == OfferRefusal::Expired);
	CHECK(book.CheckAnswer(first, b, TimerGameEconomy::Date{129}) == OfferRefusal::None);
	CHECK(book.CheckAnswer(99, b, today) == OfferRefusal::Unknown);
	/* Only the proposer withdraws. */
	CHECK(book.CheckWithdraw(first, a) == OfferRefusal::None);
	CHECK(book.CheckWithdraw(first, b) == OfferRefusal::NotProposer);

	/* Answering takes the offer out of the book; it cannot be answered twice. */
	const Offer<TestTreaty> taken = book.Take(first);
	CHECK(taken.payload.years == 5);
	CHECK(book.CheckAnswer(first, b, today) == OfferRefusal::Unknown);

	/* Lapse: only the offers whose day has come. */
	const std::vector<Offer<TestTreaty>> lapsed = book.TakeLapsed(TimerGameEconomy::Date{110});
	REQUIRE(lapsed.size() == 1);
	CHECK(lapsed[0].id == third);
	CHECK(book.offers.size() == 1);

	/* A party ceasing to exist voids its offers, made and received. */
	book.Make(b, c, {1}, today, expires);
	const std::vector<Offer<TestTreaty>> void_offers = book.TakeInvolving(c);
	CHECK(void_offers.size() == 2);
	CHECK(book.offers.empty());

	/* Numbers are never reused, also after offers ended. */
	CHECK(book.Make(a, b, {3}, today, expires) == 5);
	CHECK_FALSE(book.FindInconsistency().has_value());

	/* A damaged book is reported. */
	book.offers.push_back({4, a, a, today, expires, {}});
	CHECK(book.FindInconsistency().has_value());
}
