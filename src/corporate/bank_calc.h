/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file bank_calc.h Pure formulas of the banks: rates, limits, interest and covenants. No game state is read. */

#ifndef BANK_CALC_H
#define BANK_CALC_H

#include "bank_balance.h"
#include "credit_calc.h"

/**
 * Check whether a value is a real bank.
 * @param lender The value.
 * @return True for the three banks.
 */
constexpr bool IsValidLender(Lender lender)
{
	return to_underlying(lender) < LENDER_COUNT;
}

/**
 * Get the profile of a bank.
 * @param lender The bank; must be valid.
 * @return How it lends.
 */
constexpr const LenderProfile &GetLenderProfile(Lender lender)
{
	assert(IsValidLender(lender));
	return _lender_profiles[to_underlying(lender)];
}

/**
 * Check whether a bank takes pledges: it lends more against pledged assets. The one test every system
 * and window asks (M2 engineering review: seven copies of it read the profile).
 * @param lender The bank.
 * @return True for a valid bank with a lending value for pledges.
 */
constexpr bool TakesPledges(Lender lender)
{
	return IsValidLender(lender) && GetLenderProfile(lender).collateral_advance > BASIS_POINTS_NONE;
}

BankRate GetLenderRate(const LenderProfile &profile, BasisPoints base_rate, CreditGrade grade, uint8_t interest_setting);
BasisPoints GetAppetiteFactor(BasisPoints appetite, BasisPoints sensitivity);
BasisPoints GetLenderGradeFactor(const LenderProfile &profile, CreditGrade grade);
Money GetLenderCeiling(const LenderProfile &profile, Money asset_value, BasisPoints appetite, CreditGrade grade);
Money GetCollateralLendingValue(const LenderProfile &profile, Money value);
Money GetLenderSecuredExtension(const LenderProfile &profile, Money asset_value, BasisPoints appetite, CreditGrade grade, Money collateral);
Money GetMonthInterest(Money balance_days, BasisPoints rate, uint days_in_month);
Money GetMonthlyInterest(Money principal, BasisPoints rate);
BankCovenantStatus GetLenderCovenantStatus(const LenderProfile &profile, CreditGrade grade, int64_t leverage, Money net_debt, Money asset_value);

#endif /* BANK_CALC_H */
