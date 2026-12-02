/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file company_loan_calc.cpp Pure formulas of loans between companies. */

#include "../stdafx.h"
#include "company_loan_calc.h"

#include "../safeguards.h"

/**
 * Check whether a loan between companies may carry a rate: at least the central bank's base rate (a
 * cheaper loan would be a gift of interest, moving value out of a lender its owner merely controls)
 * and at most #COMPANY_LOAN_MAX_MARGIN above it (a usurious rate would move money as "interest").
 * @param rate The loan's rate per year.
 * @param base_rate The base rate now.
 * @return True when the rate is allowed.
 */
bool IsCompanyLoanRateAllowed(BasisPoints rate, BasisPoints base_rate)
{
	return rate >= base_rate && rate.base() <= base_rate.base() + COMPANY_LOAN_MAX_MARGIN.base();
}

/**
 * Check whether a loan between companies may run for a term.
 * @param term_months The term in months.
 * @return True from #COMPANY_LOAN_MIN_TERM_MONTHS to #COMPANY_LOAN_MAX_TERM_MONTHS.
 */
bool IsCompanyLoanTermAllowed(uint16_t term_months)
{
	return term_months >= COMPANY_LOAN_MIN_TERM_MONTHS && term_months <= COMPANY_LOAN_MAX_TERM_MONTHS;
}

/**
 * Get what a loan to another company is worth to its lender: what is owed times the recovery of the
 * borrower's grade (#COMPANY_LOAN_RECOVERY), or what the collateral would fetch in a forced sale if
 * that is more, never more than what is owed.
 * @param owed What the borrower owes.
 * @param borrower_grade The borrower's grade.
 * @param collateral_recovery What the pledged assets would fetch in a forced sale (an auction's reserve); zero when unsecured.
 * @return The value, rounded down.
 */
Money GetCompanyLoanValue(Money owed, CreditGrade borrower_grade, Money collateral_recovery)
{
	if (owed <= 0) return 0;
	const BasisPoints recovery = COMPANY_LOAN_RECOVERY[IsValidCreditGrade(borrower_grade) ? to_underlying(borrower_grade) : to_underlying(CreditGrade::D)];
	const Money unsecured = ApplyBasisPoints(owed, recovery, Rounding::Down);
	return std::max(unsecured, std::min(owed, std::max<Money>(collateral_recovery, 0)));
}
