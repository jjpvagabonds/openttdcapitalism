/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file disclosure_calc.cpp Pure functions of disclosure (disclosure_calc.h). */

#include "../stdafx.h"
#include "disclosure_calc.h"

#include "../safeguards.h"

/**
 * Get how much of a company's affairs a viewer sees.
 * @param own Whether the viewer is the company itself.
 * @param stake The level of the viewer's stake in the company (StakeLevel::None for a spectator).
 * @return The level: the company itself, an insider from #DISCLOSURE_INSIDER_LEVEL, otherwise an outsider.
 */
DisclosureLevel GetDisclosureLevel(bool own, StakeLevel stake)
{
	if (own) return DisclosureLevel::Own;
	if (to_underlying(stake) >= to_underlying(DISCLOSURE_INSIDER_LEVEL) && stake < StakeLevel::End) return DisclosureLevel::Insider;
	return DisclosureLevel::Outsider;
}

/**
 * Get an amount of money as an outsider sees it: rounded to #DISCLOSURE_COARSE_DIGITS significant digits
 * (halves away from zero), amounts below #DISCLOSURE_EXACT_BELOW exactly. Monotone: a larger amount never
 * looks smaller; symmetric in the sign; rounding a coarse amount again changes nothing.
 * @param amount The amount.
 * @return The coarse amount.
 */
Money GetCoarseMoney(Money amount)
{
	const int64_t value = static_cast<int64_t>(amount);
	/* The most negative value has no positive counterpart; it saturates like Money does. */
	const int64_t magnitude = value == INT64_MIN ? INT64_MAX : std::abs(value);
	if (magnitude < DISCLOSURE_EXACT_BELOW) return amount;

	/* The unit of the last significant digit kept. */
	int64_t limit = 1;
	for (int i = 0; i < DISCLOSURE_COARSE_DIGITS; i++) limit *= 10;
	int64_t unit = 1;
	while (magnitude / unit >= limit) unit *= 10;

	const int64_t quotient = magnitude / unit;
	const int64_t remainder = magnitude % unit;
	int64_t rounded = quotient + (remainder * 2 >= unit ? 1 : 0);
	/* Saturate rather than overflow at the very top of the range. */
	rounded = rounded > INT64_MAX / unit ? INT64_MAX / unit * unit : rounded * unit;
	return Money{value < 0 ? -rounded : rounded};
}

/**
 * Get a share (a stake, a ratio) as an outsider sees it: to the nearest whole step of #DISCLOSURE_COARSE_SHARE_STEP,
 * halves away from zero.
 * @param share The share.
 * @return The coarse share.
 */
BasisPoints GetCoarseShare(BasisPoints share)
{
	const int64_t value = share.base();
	const int64_t magnitude = std::abs(value);
	const int64_t rounded = (magnitude + DISCLOSURE_COARSE_SHARE_STEP / 2) / DISCLOSURE_COARSE_SHARE_STEP * DISCLOSURE_COARSE_SHARE_STEP;
	return BasisPoints{static_cast<int32_t>(value < 0 ? -rounded : rounded)};
}
