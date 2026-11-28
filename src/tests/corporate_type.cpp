/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file corporate_type.cpp Tests of the fixed-point helpers of the corporate layer (corporate/corporate_type.h). */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../corporate/corporate_type.h"

#include "../safeguards.h"

static constexpr int64_t I64_MAX = std::numeric_limits<int64_t>::max(); ///< Largest int64_t.
static constexpr int64_t I64_MIN = std::numeric_limits<int64_t>::min(); ///< Smallest int64_t.
static constexpr Rounding ALL_ROUNDINGS[] = {Rounding::TowardZero, Rounding::Down, Rounding::Up, Rounding::Nearest}; ///< Every rounding mode.

/* The helpers are usable in constant expressions. */
static_assert(MulDivSaturating(7, 3, 2, Rounding::Nearest) == 11);
static_assert(ApplyBasisPoints(Money{20'000}, BasisPoints{250}, Rounding::TowardZero) == 500);
static_assert(ToBasisPoints(1, 4, Rounding::TowardZero) == BasisPoints{2'500});

/**
 * Straightforward MulDiv for operands whose product fits in 64 bits, as a reference.
 * @param value The value to scale.
 * @param numerator Numerator of the ratio.
 * @param denominator Denominator of the ratio; not zero.
 * @param rounding How to round.
 * @return The rounded quotient.
 */
static int64_t ReferenceMulDiv(int64_t value, int64_t numerator, int64_t denominator, Rounding rounding)
{
	const int64_t product = value * numerator;
	const int64_t quotient = product / denominator;
	const int64_t remainder = product % denominator;
	if (remainder == 0) return quotient;

	const bool negative = (product < 0) != (denominator < 0);
	const int64_t away_from_zero = negative ? quotient - 1 : quotient + 1;
	switch (rounding) {
		case Rounding::TowardZero: return quotient;
		case Rounding::Down: return negative ? away_from_zero : quotient;
		case Rounding::Up: return negative ? quotient : away_from_zero;
		case Rounding::Nearest: return 2 * std::abs(remainder) >= std::abs(denominator) ? away_from_zero : quotient;
	}
	NOT_REACHED();
}

TEST_CASE("MulDivSaturating - matches the reference on small operands", "[corporate]")
{
	int mismatches = 0;
	for (int64_t value = -60; value <= 60; value++) {
		for (int64_t numerator = -13; numerator <= 13; numerator++) {
			for (int64_t denominator = -9; denominator <= 9; denominator++) {
				if (denominator == 0) continue;
				for (Rounding rounding : ALL_ROUNDINGS) {
					if (MulDivSaturating(value, numerator, denominator, rounding) != ReferenceMulDiv(value, numerator, denominator, rounding)) mismatches++;
				}
			}
		}
	}
	CHECK(mismatches == 0);
}

TEST_CASE("MulDivSaturating - rounding modes", "[corporate]")
{
	/* 5 / 2 = 2.5, an exact half. */
	CHECK(MulDivSaturating(5, 1, 2, Rounding::TowardZero) == 2);
	CHECK(MulDivSaturating(5, 1, 2, Rounding::Down) == 2);
	CHECK(MulDivSaturating(5, 1, 2, Rounding::Up) == 3);
	CHECK(MulDivSaturating(5, 1, 2, Rounding::Nearest) == 3);

	/* -5 / 2 = -2.5; halves round away from zero. */
	CHECK(MulDivSaturating(-5, 1, 2, Rounding::TowardZero) == -2);
	CHECK(MulDivSaturating(-5, 1, 2, Rounding::Down) == -3);
	CHECK(MulDivSaturating(-5, 1, 2, Rounding::Up) == -2);
	CHECK(MulDivSaturating(-5, 1, 2, Rounding::Nearest) == -3);

	/* The sign may come from any operand. */
	CHECK(MulDivSaturating(5, -1, 2, Rounding::Down) == -3);
	CHECK(MulDivSaturating(5, 1, -2, Rounding::Down) == -3);
	CHECK(MulDivSaturating(-5, -1, -2, Rounding::Down) == -3);
	CHECK(MulDivSaturating(-5, -1, 2, Rounding::Down) == 2);

	/* Zero stays zero whatever the rounding. */
	for (Rounding rounding : ALL_ROUNDINGS) {
		CHECK(MulDivSaturating(0, I64_MAX, 3, rounding) == 0);
		CHECK(MulDivSaturating(I64_MIN, 0, -3, rounding) == 0);
	}
}

TEST_CASE("MulDivSaturating - exact beyond 64 bit intermediates", "[corporate]")
{
	/* 3e18 / 7 = 428571428571428571.43 */
	constexpr int64_t big = 1'000'000'000'000'000'000;
	CHECK(MulDivSaturating(big, 3, 7, Rounding::TowardZero) == 428'571'428'571'428'571);
	CHECK(MulDivSaturating(big, 3, 7, Rounding::Down) == 428'571'428'571'428'571);
	CHECK(MulDivSaturating(big, 3, 7, Rounding::Up) == 428'571'428'571'428'572);
	CHECK(MulDivSaturating(big, 3, 7, Rounding::Nearest) == 428'571'428'571'428'571);
	CHECK(MulDivSaturating(-big, 3, 7, Rounding::Down) == -428'571'428'571'428'572);
	CHECK(MulDivSaturating(-big, 3, 7, Rounding::Up) == -428'571'428'571'428'571);

	CHECK(MulDivSaturating(I64_MAX, I64_MAX, I64_MAX, Rounding::TowardZero) == I64_MAX);
	CHECK(MulDivSaturating(I64_MAX - 1, I64_MAX, I64_MAX, Rounding::TowardZero) == I64_MAX - 1);
	CHECK(MulDivSaturating(I64_MAX, 10'000, 10'000, Rounding::Up) == I64_MAX);
	CHECK(MulDivSaturating(I64_MIN, I64_MIN, I64_MIN, Rounding::TowardZero) == I64_MIN);
	CHECK(MulDivSaturating(I64_MAX, I64_MAX - 1, I64_MAX, Rounding::TowardZero) == I64_MAX - 1);
	CHECK(MulDivSaturating(I64_MAX, I64_MAX - 1, I64_MAX, Rounding::Up) == I64_MAX - 1);

	/* -2^62 * 4 / 2 = -2^63 is exactly representable. */
	CHECK(MulDivSaturating(-(int64_t{1} << 62), 4, 2, Rounding::TowardZero) == I64_MIN);
}

TEST_CASE("MulDivSaturating - saturates instead of overflowing", "[corporate]")
{
	CHECK(MulDivSaturating(I64_MAX, 2, 1, Rounding::TowardZero) == I64_MAX);
	CHECK(MulDivSaturating(I64_MIN, 2, 1, Rounding::TowardZero) == I64_MIN);
	CHECK(MulDivSaturating(I64_MAX, I64_MAX, 1, Rounding::TowardZero) == I64_MAX);
	CHECK(MulDivSaturating(I64_MAX, I64_MIN, 1, Rounding::TowardZero) == I64_MIN);
	CHECK(MulDivSaturating(int64_t{1} << 62, 4, 2, Rounding::TowardZero) == I64_MAX);

	/* Negating INT64_MIN does not fit either. */
	CHECK(MulDivSaturating(I64_MIN, -1, 1, Rounding::TowardZero) == I64_MAX);
	CHECK(MulDivSaturating(I64_MIN, 1, -1, Rounding::TowardZero) == I64_MAX);

	/* Rounding up at the limit saturates too. */
	CHECK(MulDivSaturating(I64_MAX, 3, 3, Rounding::Up) == I64_MAX);
	CHECK(MulDivSaturating(I64_MAX, 2, 1, Rounding::Nearest) == I64_MAX);
}

TEST_CASE("ApplyBasisPoints - fees and rates on money", "[corporate]")
{
	/* 1 % of 12345 = 123.45 */
	CHECK(ApplyBasisPoints(12'345, BasisPoints{100}, Rounding::TowardZero) == 123);
	CHECK(ApplyBasisPoints(12'345, BasisPoints{100}, Rounding::Up) == 124);
	CHECK(ApplyBasisPoints(12'345, BasisPoints{100}, Rounding::Nearest) == 123);
	CHECK(ApplyBasisPoints(-12'345, BasisPoints{100}, Rounding::Down) == -124);
	CHECK(ApplyBasisPoints(-12'345, BasisPoints{100}, Rounding::TowardZero) == -123);

	CHECK(ApplyBasisPoints(12'345, BASIS_POINTS_NONE, Rounding::Up) == 0);
	CHECK(ApplyBasisPoints(12'345, BASIS_POINTS_FULL, Rounding::Down) == 12'345);
	CHECK(ApplyBasisPoints(1'000, BasisPoints{15'000}, Rounding::Down) == 1'500);
	CHECK(ApplyBasisPoints(1'000, BasisPoints{-5'000}, Rounding::Down) == -500);

	/* Exact for the largest amounts, and saturating beyond. */
	CHECK(ApplyBasisPoints(Money::max(), BASIS_POINTS_FULL, Rounding::TowardZero) == Money::max());
	CHECK(ApplyBasisPoints(Money::max(), BasisPoints{20'000}, Rounding::TowardZero) == Money::max());
	CHECK(ApplyBasisPoints(Money::min(), BasisPoints{20'000}, Rounding::TowardZero) == Money::min());
}

TEST_CASE("ApplyBasisPoints - monotonic in the ratio", "[corporate]")
{
	constexpr Money amount = 987'654'321;
	Money previous = ApplyBasisPoints(amount, BASIS_POINTS_NONE, Rounding::Nearest);
	int decreases = 0;
	for (int32_t ratio = 1; ratio <= BASIS_POINTS_PER_UNIT; ratio++) {
		const Money current = ApplyBasisPoints(amount, BasisPoints{ratio}, Rounding::Nearest);
		if (current < previous) decreases++;
		previous = current;
	}
	CHECK(decreases == 0);
	CHECK(previous == amount);
}

TEST_CASE("ToBasisPoints - ratios of a whole", "[corporate]")
{
	CHECK(ToBasisPoints(1, 3, Rounding::TowardZero) == BasisPoints{3'333});
	CHECK(ToBasisPoints(1, 3, Rounding::Up) == BasisPoints{3'334});
	CHECK(ToBasisPoints(2, 3, Rounding::Nearest) == BasisPoints{6'667});
	CHECK(ToBasisPoints(-1, 4, Rounding::Nearest) == BasisPoints{-2'500});
	CHECK(ToBasisPoints(0, 5, Rounding::Up) == BASIS_POINTS_NONE);
	CHECK(ToBasisPoints(7, 7, Rounding::Down) == BASIS_POINTS_FULL);

	/* A 25 % stake in a company of 10000 shares. */
	const ShareCount held{2'500};
	const ShareCount total = ShareCount{10'000};
	CHECK(ToBasisPoints(held.base(), total.base(), Rounding::Down) == BasisPoints{2'500});

	/* The ratio saturates at the range of BasisPoints. */
	CHECK(ToBasisPoints(I64_MAX, 1, Rounding::Down) == BasisPoints{std::numeric_limits<int32_t>::max()});
	CHECK(ToBasisPoints(I64_MIN, 1, Rounding::Down) == BasisPoints{std::numeric_limits<int32_t>::min()});
}

TEST_CASE("ToBasisPoints and ApplyBasisPoints - rounding down never overshoots", "[corporate]")
{
	int overshoots = 0;
	for (int64_t whole = 1; whole <= 200; whole++) {
		for (int64_t part = 0; part <= whole; part++) {
			const BasisPoints ratio = ToBasisPoints(part, whole, Rounding::Down);
			if (ApplyBasisPoints(whole, ratio, Rounding::Down) > Money{part}) overshoots++;
		}
	}
	CHECK(overshoots == 0);
}

TEST_CASE("ShareCount - strong integer type", "[corporate]")
{
	ShareCount shares{10'000};
	shares += ShareCount{2'000};
	CHECK(shares == ShareCount{12'000});
	CHECK(shares - ShareCount{12'000} == ShareCount{0});
	CHECK(ShareCount{1} < ShareCount{2});
}
