/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file insolvency_calc.h Pure formulas of the insolvency ladder: the settlement of a restructuring, the waterfall of a liquidation, the court's rules. */

#ifndef INSOLVENCY_CALC_H
#define INSOLVENCY_CALC_H

#include "insolvency_type.h"
#include "bank_type.h"

std::vector<Money> PayInPriority(Money available, std::span<const InsolvencyClaimInput> claims);
Money GetTermLoanCapacity(Money annual_capacity, BasisPoints rate);
uint16_t GetTermLoanInstallments(Money principal, Money annual_capacity, BasisPoints rate);
Money GetRestructuringRevaluation(const RestructuringInputs &inputs, Money termed);
RestructuringPlan PlanRestructuring(const RestructuringInputs &inputs);

Money GetGoingConcernPrice(Money enterprise_value);
bool IsCompanyInDistress(bool in_arrears, Money due_soon, Money cash, Money crown_headroom);
CreditGrade GetProbationCeiling(uint clean_months);
uint GetProbationCleanMonths(uint months_since_settlement, uint months_since_arrears);
std::optional<uint> GetProbationCeilingMonthsToRise(uint clean_months);
Money GetDividendClawback(Money fortune, Money recent_dividends, Money equity);
Money GetProbationCrownLine(Money quarterly_costs);
Money GetCashReserve(Money quarterly_costs);
TimerGameEconomy::Date GetSettlementDate(TimerGameEconomy::Date today, MonthStartFunction month_start);
bool MayRestructureAgain(TimerGameEconomy::Date restructured, TimerGameEconomy::Date today, MonthStartFunction month_start);

#endif /* INSOLVENCY_CALC_H */
