/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_type.h Shared strong types and integer fixed-point helpers of the corporate layer.
 *
 * Game logic of the corporate layer never uses floating point. Ratios are expressed in
 * #BasisPoints (1/10000) and every multiplication that may leave the 64 bit range goes through
 * #MulDivSaturating, which works on an exact 128 bit intermediate and saturates the result.
 */

#ifndef CORPORATE_TYPE_H
#define CORPORATE_TYPE_H

#include "../core/strong_typedef_type.hpp"
#include "../economy_type.h"

/** A ratio in basis points: 1 basis point is 1/10000, so 10000 basis points are 100 %. */
using BasisPoints = StrongType::Typedef<int32_t, struct BasisPointsTag, StrongType::Compare, StrongType::Integer>;

/** Number of basis points that make up a ratio of one (100 %). */
static constexpr int32_t BASIS_POINTS_PER_UNIT = 10'000;
/** Number of basis points that make up one percent. */
static constexpr int32_t BASIS_POINTS_PER_PERCENT = 100;

static constexpr BasisPoints BASIS_POINTS_NONE{0}; ///< A ratio of 0 %.
static constexpr BasisPoints BASIS_POINTS_FULL{BASIS_POINTS_PER_UNIT}; ///< A ratio of 100 %.

/** A number of shares of a company. Signed, so that differences between holdings are natural. */
using ShareCount = StrongType::Typedef<int64_t, struct ShareCountTag, StrongType::Compare, StrongType::Integer>;

/** How the result of an integer division is rounded. */
enum class Rounding : uint8_t {
	TowardZero, ///< Truncate, as the built-in integer division does.
	Down,       ///< Round towards negative infinity (floor).
	Up,         ///< Round towards positive infinity (ceiling).
	Nearest,    ///< Round to the nearest integer; exact halves are rounded away from zero.
};

/** Implementation details of the fixed-point helpers; not to be used directly. */
namespace CorporateMathDetail {
	/** Number of bits in half of a 64 bit word. */
	static constexpr int HALF_WORD_BITS = 32;
	/** Mask selecting the lower half of a 64 bit word. */
	static constexpr uint64_t LOW_HALF_MASK = (uint64_t{1} << HALF_WORD_BITS) - 1;
	/** Number of bits in a 64 bit word. */
	static constexpr int WORD_BITS = 64;

	/** An unsigned 128 bit number as two 64 bit halves. */
	struct UInt128 {
		uint64_t high; ///< Upper 64 bits.
		uint64_t low; ///< Lower 64 bits.
	};

	/** Result of dividing a #UInt128 by a 64 bit number. */
	struct DivisionResult {
		uint64_t quotient; ///< Quotient of the division.
		uint64_t remainder; ///< Remainder of the division.
	};

	/**
	 * Magnitude of a signed 64 bit number, without overflow for INT64_MIN.
	 * @param value The number.
	 * @return The absolute value of \a value as an unsigned number.
	 */
	constexpr uint64_t Magnitude(int64_t value)
	{
		return value < 0 ? uint64_t{0} - static_cast<uint64_t>(value) : static_cast<uint64_t>(value);
	}

	/**
	 * Exact product of two unsigned 64 bit numbers.
	 * @param a First factor.
	 * @param b Second factor.
	 * @return The 128 bit product.
	 */
	constexpr UInt128 Multiply(uint64_t a, uint64_t b)
	{
		const uint64_t a_low = a & LOW_HALF_MASK;
		const uint64_t a_high = a >> HALF_WORD_BITS;
		const uint64_t b_low = b & LOW_HALF_MASK;
		const uint64_t b_high = b >> HALF_WORD_BITS;

		const uint64_t low_low = a_low * b_low;
		const uint64_t low_high = a_low * b_high;
		const uint64_t high_low = a_high * b_low;
		const uint64_t high_high = a_high * b_high;

		/* Sum of the middle column, including the carry out of the lowest column; cannot overflow. */
		const uint64_t middle = (low_low >> HALF_WORD_BITS) + (low_high & LOW_HALF_MASK) + (high_low & LOW_HALF_MASK);

		return {
			high_high + (low_high >> HALF_WORD_BITS) + (high_low >> HALF_WORD_BITS) + (middle >> HALF_WORD_BITS),
			(low_low & LOW_HALF_MASK) | (middle << HALF_WORD_BITS),
		};
	}

	/**
	 * Divide a 128 bit number by a 64 bit number whose quotient fits in 64 bits.
	 * @param dividend The number to divide; its upper half must be smaller than \a divisor.
	 * @param divisor The number to divide by; must not be zero.
	 * @return Quotient and remainder.
	 */
	constexpr DivisionResult Divide(UInt128 dividend, uint64_t divisor)
	{
		/* Restoring long division over the bits of the lower half. The running remainder is always
		 * smaller than the divisor, so after a shift it needs at most 65 bits; the 65th bit is
		 * kept in 'carry'. */
		uint64_t quotient = 0;
		uint64_t remainder = dividend.high;
		for (int bit = WORD_BITS - 1; bit >= 0; bit--) {
			const bool carry = (remainder >> (WORD_BITS - 1)) != 0;
			remainder = (remainder << 1) | ((dividend.low >> bit) & 1);
			quotient <<= 1;
			if (carry || remainder >= divisor) {
				remainder -= divisor;
				quotient |= 1;
			}
		}
		return {quotient, remainder};
	}

	/**
	 * Convert a signed magnitude into an int64_t, saturating at the limits of the type.
	 * @param negative Whether the result is negative.
	 * @param magnitude Absolute value of the result.
	 * @return The saturated result.
	 */
	constexpr int64_t SaturateToInt64(bool negative, uint64_t magnitude)
	{
		constexpr uint64_t max_positive = static_cast<uint64_t>(std::numeric_limits<int64_t>::max());
		if (!negative) return magnitude > max_positive ? std::numeric_limits<int64_t>::max() : static_cast<int64_t>(magnitude);
		if (magnitude > max_positive) return std::numeric_limits<int64_t>::min();
		return -static_cast<int64_t>(magnitude);
	}
}

/**
 * Compute value * numerator / denominator exactly, with a 128 bit intermediate.
 *
 * The result is rounded as requested and saturates at the limits of int64_t instead of
 * overflowing, so it is safe for any input. Saturation is the same behaviour as #Money has.
 * @param value The value to scale.
 * @param numerator Numerator of the ratio.
 * @param denominator Denominator of the ratio; must not be zero.
 * @param rounding How to round a result that is not an integer.
 * @return The scaled value.
 */
constexpr int64_t MulDivSaturating(int64_t value, int64_t numerator, int64_t denominator, Rounding rounding)
{
	using namespace CorporateMathDetail;
	assert(denominator != 0);

	const UInt128 product = Multiply(Magnitude(value), Magnitude(numerator));
	if (product.high == 0 && product.low == 0) return 0;

	const bool negative = (value < 0) != (numerator < 0) != (denominator < 0);
	const uint64_t divisor = Magnitude(denominator);

	/* The quotient does not fit in 64 bits; it certainly does not fit in an int64_t. */
	if (product.high >= divisor) return SaturateToInt64(negative, std::numeric_limits<uint64_t>::max());

	DivisionResult division = Divide(product, divisor);

	bool round_magnitude_up = false;
	switch (rounding) {
		case Rounding::TowardZero: round_magnitude_up = false; break;
		case Rounding::Down: round_magnitude_up = negative && division.remainder != 0; break;
		case Rounding::Up: round_magnitude_up = !negative && division.remainder != 0; break;
		/* Twice the remainder is at least the divisor; written so that it cannot overflow. */
		case Rounding::Nearest: round_magnitude_up = division.remainder >= divisor - division.remainder; break;
	}
	if (round_magnitude_up) {
		if (division.quotient == std::numeric_limits<uint64_t>::max()) return SaturateToInt64(negative, division.quotient);
		division.quotient++;
	}

	return SaturateToInt64(negative, division.quotient);
}

/**
 * Apply a ratio in basis points to an amount of money, e.g. a fee or an interest rate.
 * @param amount The amount of money.
 * @param ratio The ratio to apply; may be negative or larger than 100 %.
 * @param rounding How to round a result that is not a whole amount.
 * @return \a amount * \a ratio / 10000, saturated to the range of #Money.
 */
constexpr Money ApplyBasisPoints(Money amount, BasisPoints ratio, Rounding rounding)
{
	/* Money::base() is not constexpr; the conversion operator is. */
	return MulDivSaturating(static_cast<int64_t>(amount), ratio.base(), BASIS_POINTS_PER_UNIT, rounding);
}

/**
 * Map a full-range random number uniformly onto [0, limit), the way RandomRange() does.
 * Pure formulas receive their random numbers as parameters and scale them with this.
 * @param random A full-range 32 bit random number.
 * @param limit The number of possible results.
 * @return A number in [0, \a limit).
 */
constexpr uint32_t ScaleRandomNumber(uint32_t random, uint32_t limit)
{
	return static_cast<uint32_t>((static_cast<uint64_t>(random) * limit) >> std::numeric_limits<uint32_t>::digits);
}

/**
 * Express a part of a whole as a ratio in basis points, e.g. the share of a company held by someone.
 * @param part The part.
 * @param whole The whole; must not be zero.
 * @param rounding How to round a result that is not a whole number of basis points.
 * @return \a part / \a whole in basis points, saturated to the range of #BasisPoints.
 */
constexpr BasisPoints ToBasisPoints(int64_t part, int64_t whole, Rounding rounding)
{
	const int64_t ratio = MulDivSaturating(part, BASIS_POINTS_PER_UNIT, whole, rounding);
	return BasisPoints{static_cast<int32_t>(std::clamp<int64_t>(ratio, std::numeric_limits<int32_t>::min(), std::numeric_limits<int32_t>::max()))};
}

/**
 * What an insolvency court order restricts a company to (insolvency_func.h). The banks keep it with
 * the credit record; every system refuses the actions it forbids. The numeric values are saved: append only.
 */
enum class CourtRestriction : uint8_t {
	None, ///< No court order.
	Probation, ///< Restructured: no dividends, buybacks, mergers or new unsecured borrowing until the probation ends.
	Proceedings, ///< In restructuring proceedings or in liquidation: the court decides; the company itself does nothing on the capital markets.

	End, ///< End marker.
};

#endif /* CORPORATE_TYPE_H */
