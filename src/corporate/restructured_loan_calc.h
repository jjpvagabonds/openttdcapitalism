/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file restructured_loan_calc.h Pure formulas of restructured loans: the schedule and sharing a payment among creditors. */

#ifndef RESTRUCTURED_LOAN_CALC_H
#define RESTRUCTURED_LOAN_CALC_H

#include "restructured_loan_type.h"

std::vector<Money> DistributeProRata(Money amount, std::span<const Money> owed);
uint GetRestructuredPaymentsLeft(TimerGameEconomy::Date today, TimerGameEconomy::Date maturity);
Money GetRestructuredInstallment(Money principal, uint payments_left);

#endif /* RESTRUCTURED_LOAN_CALC_H */
