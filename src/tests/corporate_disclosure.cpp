/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_disclosure.cpp Tests of disclosure (corporate/disclosure_calc.h): who is an insider, and
 * how coarse an outsider's figures are (two significant digits, monotone, symmetric, idempotent).
 */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../corporate/disclosure_func.h"
#include "../core/random_func.hpp"

#include "../safeguards.h"

TEST_CASE("Disclosure - the company itself and insiders see everything", "[corporate]")
{
	CHECK(GetDisclosureLevel(true, StakeLevel::None) == DisclosureLevel::Own);
	CHECK(GetDisclosureLevel(false, StakeLevel::None) == DisclosureLevel::Outsider);
	CHECK(GetDisclosureLevel(false, StakeLevel::Disclosure) == DisclosureLevel::Outsider);
	CHECK(GetDisclosureLevel(false, StakeLevel::Insider) == DisclosureLevel::Insider);
	CHECK(GetDisclosureLevel(false, StakeLevel::Tender) == DisclosureLevel::Insider);
	CHECK(GetDisclosureLevel(false, StakeLevel::Control) == DisclosureLevel::Insider);

	CompanyDisclosure outsider;
	CHECK_FALSE(outsider.IsFull());
	CHECK(outsider.Figure(Money{1'234'567}) == Money{1'200'000});
	CHECK(outsider.Share(BasisPoints{1'234}) == BasisPoints{1'200});
	CompanyDisclosure insider{DisclosureLevel::Insider};
	CHECK(insider.IsFull());
	CHECK_FALSE(insider.IsOwn());
	CHECK(insider.Figure(Money{1'234'567}) == Money{1'234'567});
	CHECK(insider.Share(BasisPoints{1'234}) == BasisPoints{1'234});
}

TEST_CASE("Disclosure - an outsider's figures have two significant digits", "[corporate]")
{
	/* Small amounts hide nothing worth hiding. */
	CHECK(GetCoarseMoney(Money{0}) == Money{0});
	CHECK(GetCoarseMoney(Money{99}) == Money{99});
	CHECK(GetCoarseMoney(Money{-99}) == Money{-99});
	/* Boundaries of the rounding: halves away from zero. */
	CHECK(GetCoarseMoney(Money{100}) == Money{100});
	CHECK(GetCoarseMoney(Money{104}) == Money{100});
	CHECK(GetCoarseMoney(Money{105}) == Money{110});
	CHECK(GetCoarseMoney(Money{-105}) == Money{-110});
	CHECK(GetCoarseMoney(Money{994}) == Money{990});
	CHECK(GetCoarseMoney(Money{995}) == Money{1'000});
	CHECK(GetCoarseMoney(Money{99'499}) == Money{99'000});
	CHECK(GetCoarseMoney(Money{99'500}) == Money{100'000});
	CHECK(GetCoarseMoney(Money{1'234'567}) == Money{1'200'000});
	CHECK(GetCoarseMoney(Money{-1'250'000}) == Money{-1'300'000});
	/* The extremes saturate instead of overflowing. */
	CHECK(GetCoarseMoney(Money{INT64_MAX}) > Money{0});
	CHECK(GetCoarseMoney(Money{INT64_MIN}) < Money{0});

	CHECK(GetCoarseShare(BasisPoints{0}) == BasisPoints{0});
	CHECK(GetCoarseShare(BasisPoints{49}) == BasisPoints{0});
	CHECK(GetCoarseShare(BasisPoints{50}) == BasisPoints{100});
	CHECK(GetCoarseShare(BasisPoints{-50}) == BasisPoints{-100});
	CHECK(GetCoarseShare(BasisPoints{4'999}) == BasisPoints{5'000});
}

TEST_CASE("Disclosure - coarse figures are monotone, symmetric and stable", "[corporate]")
{
	Randomizer random;
	random.SetSeed(20261208);
	for (int i = 0; i < 20'000; i++) {
		/* Amounts across every magnitude, from pounds to billions. */
		const int64_t a = static_cast<int64_t>(random.Next(1'000'000'000)) >> random.Next(30);
		const int64_t b = a + static_cast<int64_t>(random.Next(1'000'000));
		const Money coarse_a = GetCoarseMoney(Money{a});
		const Money coarse_b = GetCoarseMoney(Money{b});
		CHECK(coarse_a <= coarse_b);
		CHECK(GetCoarseMoney(Money{-a}) == -coarse_a);
		CHECK(GetCoarseMoney(coarse_a) == coarse_a);
		/* Within half a unit of the second significant digit: at most 5 % off. */
		CHECK(std::abs(static_cast<int64_t>(coarse_a) - a) * 20 <= std::max<int64_t>(a, 1));
	}
}
