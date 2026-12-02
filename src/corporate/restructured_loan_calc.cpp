/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file restructured_loan_calc.cpp Pure formulas of restructured loans. */

#include "../stdafx.h"
#include "restructured_loan_calc.h"

#include "../safeguards.h"

/** Months in a year, for counting the installments left. */
static constexpr int32_t RESTRUCTURED_MONTHS_PER_YEAR = 12;

/**
 * Share an amount among several claims in proportion to what each is owed, as a court and a debtor
 * short of cash do: every claim gets its share rounded down, and the pennies left over go one each to
 * the claims in their order. No claim gets more than it is owed, and the shares add up to the amount
 * (or to everything owed, when the amount covers it).
 * @param amount What there is to share; negative counts as nothing.
 * @param owed What each claim is owed; negative counts as nothing.
 * @return What each claim gets, in the order of \a owed.
 */
std::vector<Money> DistributeProRata(Money amount, std::span<const Money> owed)
{
	std::vector<Money> paid(owed.size(), Money{0});
	Money total = 0;
	for (const Money &claim : owed) total += std::max<Money>(claim, 0);
	if (amount <= 0 || total <= 0) return paid;
	if (amount >= total) {
		for (size_t i = 0; i < owed.size(); i++) paid[i] = std::max<Money>(owed[i], 0);
		return paid;
	}

	Money left = amount;
	for (size_t i = 0; i < owed.size(); i++) {
		if (owed[i] <= 0) continue;
		paid[i] = MulDivSaturating(static_cast<int64_t>(owed[i]), static_cast<int64_t>(amount), static_cast<int64_t>(total), Rounding::Down);
		left -= paid[i];
	}
	/* The rounding left less than one penny per claim: hand it out in order. */
	for (size_t i = 0; i < owed.size() && left > 0; i++) {
		if (paid[i] >= owed[i]) continue;
		paid[i] += 1;
		left -= 1;
	}
	return paid;
}

/**
 * Count the installments of a restructured loan still to come, today's included: one on the first of
 * every month from today until the maturity. After the maturity everything is due at once.
 * @param today The day of the installment (the first of a month).
 * @param maturity The day of the last installment.
 * @return The number of installments; at least one.
 */
uint GetRestructuredPaymentsLeft(TimerGameEconomy::Date today, TimerGameEconomy::Date maturity)
{
	if (today >= maturity) return 1;
	const TimerGameEconomy::YearMonthDay from = TimerGameEconomy::ConvertDateToYMD(today);
	const TimerGameEconomy::YearMonthDay to = TimerGameEconomy::ConvertDateToYMD(maturity);
	const int32_t months = (to.year.base() - from.year.base()) * RESTRUCTURED_MONTHS_PER_YEAR + to.month - from.month;
	return static_cast<uint>(std::max<int32_t>(months + 1, 1));
}

/**
 * Get the principal an installment repays: the principal not yet overdue spread evenly over the
 * installments left, rounded up, so the last installment clears the loan.
 * @param principal The principal not yet overdue.
 * @param payments_left The installments left, this one included.
 * @return The principal of this installment.
 */
Money GetRestructuredInstallment(Money principal, uint payments_left)
{
	if (principal <= 0) return 0;
	if (payments_left <= 1) return principal;
	return MulDivSaturating(static_cast<int64_t>(principal), 1, static_cast<int64_t>(payments_left), Rounding::Up);
}

/**
 * Spread the principal of a restructured loan over the years its installments fall due in: monthly
 * installments from a first month on, each the principal left over the installments left (rounded up,
 * GetRestructuredInstallment()), so the last one clears the loan. For the maturity ladder.
 * @param principal The principal not yet overdue.
 * @param first_year The year of the first installment.
 * @param first_month Its month (0 = January).
 * @param payments The installments left.
 * @return The principal per year, from the first year on; years without principal are left out.
 */
std::vector<RestructuredYearDue> GetRestructuredPrincipalByYear(Money principal, TimerGameEconomy::Year first_year, uint8_t first_month, uint payments)
{
	std::vector<RestructuredYearDue> years;
	Money left = principal;
	for (uint i = 0; i < payments && left > 0; i++) {
		const Money installment = GetRestructuredInstallment(left, payments - i);
		left -= installment;
		const TimerGameEconomy::Year year{first_year.base() + static_cast<int32_t>((first_month + i) / RESTRUCTURED_MONTHS_PER_YEAR)};
		if (years.empty() || years.back().year != year) years.push_back({year, 0});
		years.back().principal += installment;
	}
	return years;
}
