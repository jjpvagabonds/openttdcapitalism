/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file bond_balance.h Tunables of bonds (GAME_PLAN.md §5.3 and §11).
 *
 * Bonds are cheap and long but rigid: the coupon is the base rate, the rating spread and a term
 * premium (5 years +0.5 %, 10 years +1 %, 20 years +1.5 %), well below the Union Commercial Bank's
 * base + 2 % + spread, fixed for the whole term, and the whole principal falls due on one date,
 * whatever the credit market is like then.
 */

#ifndef BOND_BALANCE_H
#define BOND_BALANCE_H

#include "bond_type.h"

/** Number of terms bonds are issued for. */
static constexpr size_t BOND_TERM_COUNT = 3;

/** The terms on offer, in years. */
inline constexpr std::array<uint8_t, BOND_TERM_COUNT> BOND_TERMS_YEARS{5, 10, 20};

/** What each term adds to the coupon, per year (plan: +0.5 % per step), in #BOND_TERMS_YEARS order. */
inline constexpr std::array<BasisPoints, BOND_TERM_COUNT> BOND_TERM_PREMIUMS{BasisPoints{50}, BasisPoints{100}, BasisPoints{150}};

/** The lowest grade at which a company may issue bonds (plan: BB or better). */
static constexpr CreditGrade BOND_MIN_GRADE = CreditGrade::BB;

/** Leverage cap: the total debt after an issue may be at most this share of the asset value (50 %). */
static constexpr BasisPoints BOND_MAX_LEVERAGE{5'000};

/** Smallest face value of an issue, in pounds: the public does not buy small bonds. */
static constexpr int64_t BOND_MIN_FACE = 50'000;

/** Underwriting fee of an issue: a share of the face value (2 %), paid out of the proceeds. */
static constexpr BasisPoints BOND_UNDERWRITING_FEE{200};

/** Smallest premium of an early redemption: a share of the face value (1 %). */
static constexpr BasisPoints BOND_REDEMPTION_PREMIUM_MIN{100};

/**
 * Premium of an early redemption per year (or part of one) left to maturity: 0.5 %, about what a
 * fall of the coupon by half a percentage point saves the issuer, so refinancing pays only when rates
 * have fallen by more than that and the fee.
 */
static constexpr BasisPoints BOND_REDEMPTION_PREMIUM_PER_YEAR{50};

/** Most bonds a company may have outstanding at once. */
static constexpr size_t BOND_MAX_OUTSTANDING = 6;

/** Months between coupons: twice a year. */
static constexpr uint BOND_COUPON_MONTHS = 6;

/** Coupons per year. */
static constexpr int64_t BOND_COUPONS_PER_YEAR = 2;

/** Months in a year, for the maturity date. */
static constexpr uint BOND_MONTHS_PER_YEAR = 12;

/** Days in a year, for the years left to maturity in the redemption premium. */
static constexpr int64_t BOND_DAYS_PER_YEAR = 365;

/** What overdue bond payments cost on top of the coupon, per year (2 %): a default is not a free loan. */
static constexpr BasisPoints BOND_DEFAULT_INTEREST_MARGIN{200};

/**
 * Check the consistency of the bond tunables, at compile time.
 * @return True when the terms grow, their premiums do not fall, and the fees and caps make sense.
 */
constexpr bool IsBondBalanceValid()
{
	for (size_t i = 0; i < BOND_TERM_COUNT; i++) {
		if (BOND_TERMS_YEARS[i] == 0 || BOND_TERM_PREMIUMS[i] < BASIS_POINTS_NONE) return false;
		if (i > 0 && (BOND_TERMS_YEARS[i] <= BOND_TERMS_YEARS[i - 1] || BOND_TERM_PREMIUMS[i] < BOND_TERM_PREMIUMS[i - 1])) return false;
		/* The maturity falls on a coupon date. */
		if ((BOND_TERMS_YEARS[i] * BOND_MONTHS_PER_YEAR) % BOND_COUPON_MONTHS != 0) return false;
	}
	return BOND_MAX_LEVERAGE > BASIS_POINTS_NONE && BOND_MAX_LEVERAGE <= BASIS_POINTS_FULL && BOND_MIN_FACE > 0 &&
			BOND_UNDERWRITING_FEE >= BASIS_POINTS_NONE && BOND_UNDERWRITING_FEE < BASIS_POINTS_FULL &&
			BOND_REDEMPTION_PREMIUM_MIN >= BASIS_POINTS_NONE && BOND_REDEMPTION_PREMIUM_PER_YEAR >= BASIS_POINTS_NONE &&
			BOND_MAX_OUTSTANDING > 0 && BOND_COUPON_MONTHS * BOND_COUPONS_PER_YEAR == BOND_MONTHS_PER_YEAR;
}
static_assert(IsBondBalanceValid(), "inconsistent bond balance");

/**
 * Months before a bond's maturity at which its issuer is warned (advice to the local player) that its
 * cash does not cover the principal: a year ahead, time to refinance, and again within the distress
 * horizon of the insolvency ladder.
 */
inline constexpr std::array<int, 2> BOND_MATURITY_WARNING_MONTHS{12, 3};

#endif /* BOND_BALANCE_H */
