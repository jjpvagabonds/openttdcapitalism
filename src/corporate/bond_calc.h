/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file bond_calc.h Pure formulas of bonds: the coupon, the fee, accrued coupons, the redemption premium and the leverage cap. No game state is read. */

#ifndef BOND_CALC_H
#define BOND_CALC_H

#include "bond_balance.h"
#include "credit_calc.h"

std::optional<size_t> GetBondTermIndex(uint8_t term_years);
BondCouponBuildUp GetBondCoupon(BasisPoints base_rate, CreditGrade grade, uint8_t term_years);
Money GetBondUnderwritingFee(Money face);
Money GetBondAccruedCoupon(Money face, BasisPoints coupon, int64_t accrued_days, int64_t period_days);
Money GetBondRedemptionPremium(Money face, int64_t months_to_maturity);
int64_t GetBondMonthsToMaturity(TimerGameEconomy::Date today, TimerGameEconomy::Date maturity);
Money GetBondMaxFace(Money total_debt, Money asset_value);
Money GetBondOverdueInterest(Money overdue, BasisPoints coupon);

#endif /* BOND_CALC_H */
