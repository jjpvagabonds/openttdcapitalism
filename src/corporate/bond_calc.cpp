/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file bond_calc.cpp Pure formulas of bonds. Every amount the issuer pays is rounded up, every amount it receives down: against the issuer. */

#include "../stdafx.h"
#include "bond_calc.h"

#include "../safeguards.h"

/** Months in a year, for the monthly interest on overdue amounts. */
static constexpr int64_t BOND_INTEREST_MONTHS_PER_YEAR = 12;

/**
 * Find a term among those on offer.
 * @param term_years The term in years.
 * @return Its index in #BOND_TERMS_YEARS, or std::nullopt when bonds are not issued for that term.
 */
std::optional<size_t> GetBondTermIndex(uint8_t term_years)
{
	for (size_t i = 0; i < BOND_TERM_COUNT; i++) {
		if (BOND_TERMS_YEARS[i] == term_years) return i;
	}
	return std::nullopt;
}

/**
 * Get the coupon a company would pay on a new bond: the base rate, the spread of its grade and the
 * term's premium. Fixed for the bond's whole life once issued.
 * @param base_rate The central bank's base rate.
 * @param grade The company's credit grade.
 * @param term_years The term; must be on offer.
 * @return The coupon and its parts.
 */
BondCouponBuildUp GetBondCoupon(BasisPoints base_rate, CreditGrade grade, uint8_t term_years)
{
	BondCouponBuildUp coupon;
	coupon.base = base_rate;
	coupon.spread = GetCreditSpread(grade);
	const std::optional<size_t> term = GetBondTermIndex(term_years);
	coupon.term_premium = term.has_value() ? BOND_TERM_PREMIUMS[*term] : BOND_TERM_PREMIUMS.back();
	coupon.total = coupon.base + coupon.spread + coupon.term_premium;
	return coupon;
}

/**
 * Get the underwriting fee of an issue.
 * @param face The face value.
 * @return The fee, rounded up.
 */
Money GetBondUnderwritingFee(Money face)
{
	return ApplyBasisPoints(std::max<Money>(face, 0), BOND_UNDERWRITING_FEE, Rounding::Up);
}

/**
 * Get the coupon a bond has accrued: the period's coupon (half a year's interest) in proportion to the
 * days of the period that have passed. Periods run from the first of a month to the first of the
 * month six months later, so they last 181 to 184 days; every full period pays the same coupon
 * whatever its length (leap years included), and a short first period, or a redemption within a
 * period, pays its share by days.
 * @param face The face value.
 * @param coupon The coupon per year.
 * @param accrued_days Days of the period that have passed (clamped to the period).
 * @param period_days Days of the whole period; positive.
 * @return The accrued coupon, rounded up; zero for no days.
 */
Money GetBondAccruedCoupon(Money face, BasisPoints coupon, int64_t accrued_days, int64_t period_days)
{
	if (face <= 0 || coupon <= 0 || period_days <= 0 || accrued_days <= 0) return 0;
	const int64_t days = std::min(accrued_days, period_days);
	/* face * coupon * days / (2 * 10'000 * period_days); MulDivSaturating keeps the product exact. */
	return MulDivSaturating(static_cast<int64_t>(face), static_cast<int64_t>(coupon.base()) * days, BASIS_POINTS_PER_UNIT * BOND_COUPONS_PER_YEAR * period_days, Rounding::Up);
}

/**
 * Get the premium of an early redemption: #BOND_REDEMPTION_PREMIUM_PER_YEAR for every year or part of
 * a year left to maturity, at least #BOND_REDEMPTION_PREMIUM_MIN. Counted in months (a maturity is the
 * first of a month), so that a leap day, or a calendar of 360-day years, never adds or drops a year.
 * @param face The face value redeemed.
 * @param months_to_maturity Months until the maturity date, a month begun counting as a whole one (GetBondMonthsToMaturity()).
 * @return The premium, rounded up; zero at or after maturity.
 */
Money GetBondRedemptionPremium(Money face, int64_t months_to_maturity)
{
	if (face <= 0 || months_to_maturity <= 0) return 0;
	const int64_t years = (months_to_maturity + BOND_MONTHS_PER_YEAR - 1) / BOND_MONTHS_PER_YEAR;
	const int64_t rate = std::max<int64_t>(BOND_REDEMPTION_PREMIUM_MIN.base(), BOND_REDEMPTION_PREMIUM_PER_YEAR.base() * years);
	return MulDivSaturating(static_cast<int64_t>(face), rate, BASIS_POINTS_PER_UNIT, Rounding::Up);
}

/**
 * Count the months from a day to a maturity (the first of a month): a month begun counts as a whole one.
 * @param today The day.
 * @param maturity The maturity, the first of a month.
 * @return The months; zero at or after maturity.
 */
int64_t GetBondMonthsToMaturity(TimerGameEconomy::Date today, TimerGameEconomy::Date maturity)
{
	if (today >= maturity) return 0;
	const TimerGameEconomy::YearMonthDay from = TimerGameEconomy::ConvertDateToYMD(today);
	const TimerGameEconomy::YearMonthDay to = TimerGameEconomy::ConvertDateToYMD(maturity);
	/* The maturity is on the first: a day later in the starting month still leaves that month begun. */
	return static_cast<int64_t>(to.year.base() - from.year.base()) * BOND_MONTHS_PER_YEAR + to.month - from.month;
}

/**
 * Get the largest face value a company may issue: its total debt afterwards may be at most
 * #BOND_MAX_LEVERAGE of its asset value. Cash is not in the asset value, so the proceeds of one issue
 * do not make room for the next.
 * @param total_debt The total debt now, every creditor's.
 * @param asset_value The asset value.
 * @return The largest face value; zero when the cap is reached.
 */
Money GetBondMaxFace(Money total_debt, Money asset_value)
{
	const Money cap = ApplyBasisPoints(std::max<Money>(asset_value, 0), BOND_MAX_LEVERAGE, Rounding::Down);
	return std::max<Money>(cap - std::max<Money>(total_debt, 0), 0);
}

/**
 * Get a month's interest on overdue bond payments: the coupon plus #BOND_DEFAULT_INTEREST_MARGIN, per year.
 * @param overdue What is overdue.
 * @param coupon The bond's coupon.
 * @return The interest of a month, rounded up.
 */
Money GetBondOverdueInterest(Money overdue, BasisPoints coupon)
{
	if (overdue <= 0) return 0;
	const int64_t rate = static_cast<int64_t>(coupon.base()) + BOND_DEFAULT_INTEREST_MARGIN.base();
	return MulDivSaturating(static_cast<int64_t>(overdue), rate, BASIS_POINTS_PER_UNIT * BOND_INTEREST_MONTHS_PER_YEAR, Rounding::Up);
}
