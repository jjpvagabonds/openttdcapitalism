/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file bank_calc.cpp Pure formulas of the banks: rates, limits, interest and covenants. */

#include "../stdafx.h"
#include "bank_calc.h"

#include "../safeguards.h"

/**
 * Get a bank's rate for a company: the base rate, the bank's margin and (for the banks that price
 * by rating) the spread of the company's grade, but never below the bank's lowest rate.
 * @param profile The bank.
 * @param base_rate The central bank's base rate.
 * @param grade The company's grade.
 * @param interest_setting Upstream's loan interest setting in percent, from which the Crown Savings Bank's margin follows.
 * @return The rate and its parts.
 */
BankRate GetLenderRate(const LenderProfile &profile, BasisPoints base_rate, CreditGrade grade, uint8_t interest_setting)
{
	BankRate rate;
	rate.base = base_rate;
	rate.margin = profile.margin_from_setting ? BasisPoints{interest_setting * BASIS_POINTS_PER_PERCENT - CROWN_REFERENCE_BASE_RATE.base()} : profile.margin;
	rate.spread = profile.rating_spread ? GetCreditSpread(grade) : BASIS_POINTS_NONE;
	const BasisPoints sum = rate.base + rate.margin + rate.spread;
	rate.floor = std::max(profile.min_rate - sum, BASIS_POINTS_NONE);
	rate.total = sum + rate.floor;
	return rate;
}

/**
 * Get how the credit appetite scales a bank's limit.
 * @param appetite The credit appetite (10'000 = normal).
 * @param sensitivity How strongly the bank follows it (10'000: one to one).
 * @return The factor: 100 % at normal appetite, moving by sensitivity times the appetite's distance from normal; never negative.
 */
BasisPoints GetAppetiteFactor(BasisPoints appetite, BasisPoints sensitivity)
{
	const int64_t move = MulDivSaturating(static_cast<int64_t>(appetite.base()) - BASIS_POINTS_PER_UNIT, sensitivity.base(), BASIS_POINTS_PER_UNIT, Rounding::Down);
	return BasisPoints{static_cast<int32_t>(std::clamp<int64_t>(BASIS_POINTS_PER_UNIT + move, 0, std::numeric_limits<int32_t>::max()))};
}

/**
 * Get the share of its limit a bank lends at a grade.
 * @param profile The bank.
 * @param grade The grade.
 * @return The share; zero where the bank does not lend, and for an invalid grade.
 */
BasisPoints GetLenderGradeFactor(const LenderProfile &profile, CreditGrade grade)
{
	return IsValidCreditGrade(grade) ? profile.grade_factor[to_underlying(grade)] : BASIS_POINTS_NONE;
}

/**
 * Get the most total debt an asset-based bank accepts: the asset value times the bank's advance, the
 * appetite factor and the grade factor, each rounded down (against the borrower).
 * @param profile The bank; its basis must be LenderLimitBasis::AssetValue.
 * @param asset_value The company's asset value.
 * @param appetite The credit appetite.
 * @param grade The company's grade.
 * @return The ceiling; zero or more.
 */
Money GetLenderCeiling(const LenderProfile &profile, Money asset_value, BasisPoints appetite, CreditGrade grade)
{
	Money ceiling = ApplyBasisPoints(std::max<Money>(asset_value, 0), profile.advance, Rounding::Down);
	ceiling = ApplyBasisPoints(ceiling, GetAppetiteFactor(appetite, profile.appetite_sensitivity), Rounding::Down);
	return ApplyBasisPoints(ceiling, GetLenderGradeFactor(profile, grade), Rounding::Down);
}

/**
 * Get the lending value of an asset pledged to a bank: the share of its value the bank lends against.
 * @param profile The bank.
 * @param value What the asset is worth now.
 * @return The lending value, rounded down (against the borrower); zero at a bank that takes no pledges.
 */
Money GetCollateralLendingValue(const LenderProfile &profile, Money value)
{
	return ApplyBasisPoints(std::max<Money>(value, 0), profile.collateral_advance, Rounding::Down);
}

/**
 * Get what pledged collateral adds to an asset-based bank's ceiling: its lending value, but at most
 * the bank's secured share of the asset value beyond its unsecured advance (Meridian: from 60 % up to
 * 80 % of the asset value), scaled by the appetite and the grade as the ceiling is. Collateral can
 * thus lift the ceiling only so far, and only as far as it is worth.
 * @param profile The bank.
 * @param asset_value The company's asset value.
 * @param appetite The credit appetite.
 * @param grade The company's grade.
 * @param collateral Lending value of the assets pledged to the bank (GetCollateralLendingValue()).
 * @return The extension; zero without collateral or at a bank that takes no pledges.
 */
Money GetLenderSecuredExtension(const LenderProfile &profile, Money asset_value, BasisPoints appetite, CreditGrade grade, Money collateral)
{
	if (profile.secured_advance <= profile.advance || collateral <= 0) return 0;
	Money cap = ApplyBasisPoints(std::max<Money>(asset_value, 0), profile.secured_advance - profile.advance, Rounding::Down);
	cap = ApplyBasisPoints(cap, GetAppetiteFactor(appetite, profile.appetite_sensitivity), Rounding::Down);
	cap = ApplyBasisPoints(cap, GetLenderGradeFactor(profile, grade), Rounding::Down);
	return std::min(cap, collateral);
}

/**
 * Get the interest of a month from the daily balances: the average balance times a twelfth of the
 * yearly rate. Rounded up, against the borrower.
 * @param balance_days Sum of the balance at the start of every day of the month.
 * @param rate The rate per year.
 * @param days_in_month Days of the month; no interest for zero.
 * @return The interest.
 */
Money GetMonthInterest(Money balance_days, BasisPoints rate, uint days_in_month)
{
	if (balance_days <= 0 || rate <= 0 || days_in_month == 0) return 0;
	const int64_t divisor = BANK_MONTHS_PER_YEAR * BASIS_POINTS_PER_UNIT * static_cast<int64_t>(days_in_month);
	return MulDivSaturating(static_cast<int64_t>(balance_days), rate.base(), divisor, Rounding::Up);
}

/**
 * Get the interest of a month on a steady balance.
 * @param principal The balance.
 * @param rate The rate per year.
 * @return A twelfth of a year's interest, rounded up.
 */
Money GetMonthlyInterest(Money principal, BasisPoints rate)
{
	if (principal <= 0 || rate <= 0) return 0;
	return MulDivSaturating(static_cast<int64_t>(principal), rate.base(), BANK_MONTHS_PER_YEAR * BASIS_POINTS_PER_UNIT, Rounding::Up);
}

/**
 * Check a company against a bank's covenants.
 * @param profile The bank.
 * @param grade The company's grade.
 * @param leverage Its leverage (net debt / asset value, basis points).
 * @param net_debt Its net debt.
 * @param asset_value Its asset value.
 * @return The covenants, the headroom to each and whether one is broken.
 */
BankCovenantStatus GetLenderCovenantStatus(const LenderProfile &profile, CreditGrade grade, int64_t leverage, Money net_debt, Money asset_value)
{
	BankCovenantStatus status;
	status.applies = profile.covenant_min_grade != CreditGrade::End || profile.covenant_max_leverage != 0;
	if (!status.applies) return status;

	status.min_grade = profile.covenant_min_grade;
	status.max_leverage = profile.covenant_max_leverage;
	status.leverage = leverage;
	if (profile.covenant_min_grade != CreditGrade::End) {
		status.grade_headroom = static_cast<int>(to_underlying(profile.covenant_min_grade)) - static_cast<int>(to_underlying(grade));
		if (status.grade_headroom < 0) status.breached = true;
	}
	if (profile.covenant_max_leverage != 0) {
		const Money allowed = MulDivSaturating(static_cast<int64_t>(std::max<Money>(asset_value, 0)), profile.covenant_max_leverage, BASIS_POINTS_PER_UNIT, Rounding::Down);
		status.debt_headroom = std::max<Money>(allowed - net_debt, 0);
		if (leverage > profile.covenant_max_leverage) status.breached = true;
	}
	return status;
}
