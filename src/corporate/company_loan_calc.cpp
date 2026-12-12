/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file company_loan_calc.cpp Pure formulas of loans between companies. */

#include "../stdafx.h"
#include "auction_calc.h"
#include "bank_calc.h"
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
 * Get the share of an unsecured claim a lender counts on recovering from a borrower: what the
 * borrower's grade promises (#COMPANY_LOAN_RECOVERY), but never more than its assets cover of its
 * total debt. A grade is a judgement of years of accounts (a newcomer is BB by assumption); the
 * leverage is what the borrower owns against everything it owes now, so a loan to a company that
 * spent it, or that owes more than it owns, is not worth its face value whatever the grade says.
 * @param borrower_grade The borrower's grade.
 * @param borrower_leverage The borrower's leverage at its last review (net debt against asset value, basis points; 0 without net debt).
 * @return The recovery; the grade's, or the asset value over the net debt when that is less.
 */
BasisPoints GetCompanyLoanRecovery(CreditGrade borrower_grade, int64_t borrower_leverage)
{
	const BasisPoints by_grade = COMPANY_LOAN_RECOVERY[IsValidCreditGrade(borrower_grade) ? to_underlying(borrower_grade) : to_underlying(CreditGrade::D)];
	if (borrower_leverage <= BASIS_POINTS_PER_UNIT) return by_grade;
	const int64_t by_assets = MulDivSaturating(BASIS_POINTS_PER_UNIT, BASIS_POINTS_PER_UNIT, borrower_leverage, Rounding::Down);
	return std::min(by_grade, BasisPoints{static_cast<int32_t>(by_assets)});
}

/**
 * Get what a loan to another company is worth to its lender: what is owed times the recovery
 * (GetCompanyLoanRecovery()), or what the collateral would fetch in a forced sale if that is more,
 * never more than what is owed.
 * @param owed What the borrower owes.
 * @param recovery The share of an unsecured claim the lender counts on recovering.
 * @param collateral_recovery What the pledged assets would fetch in a forced sale (an auction's reserve); zero when unsecured.
 * @return The value, rounded down.
 */
Money GetCompanyLoanValue(Money owed, BasisPoints recovery, Money collateral_recovery)
{
	if (owed <= 0) return 0;
	const Money unsecured = ApplyBasisPoints(owed, std::clamp(recovery, BASIS_POINTS_NONE, BASIS_POINTS_FULL), Rounding::Down);
	return std::max(unsecured, std::min(owed, std::max<Money>(collateral_recovery, 0)));
}

/**
 * Get what the collateral of a loan brings its lender on a default, at least: a lender that keeps the
 * collateral takes shares worth what is owed (all of them when they are worth less); otherwise they are
 * auctioned, and the reserve (their value less the public's discount) is the least a sale brings. Never
 * more than what is owed: the rest of the proceeds goes back to the borrower.
 * @param collateral_value What the pledged shares are worth now.
 * @param owed What is owed on the loan.
 * @param keep_collateral Whether the lender keeps the collateral instead of auctioning it.
 * @return The recovery; zero without collateral.
 */
Money GetCompanyLoanCollateralRecovery(Money collateral_value, Money owed, bool keep_collateral)
{
	if (collateral_value <= 0 || owed <= 0) return 0;
	const Money recovered = keep_collateral ? collateral_value : GetAuctionReserve(collateral_value);
	return std::min(recovered, owed);
}

/**
 * Get the interest a loan between companies costs over its whole term: the principal is due at maturity,
 * so every month charges the same interest on it (unless repaid early).
 * @param principal The principal.
 * @param rate The rate per year.
 * @param term_months The term.
 * @return The interest over the term.
 */
Money GetCompanyLoanInterestOverTerm(Money principal, BasisPoints rate, uint16_t term_months)
{
	if (principal <= 0 || rate <= 0) return 0;
	return MulDivSaturating(static_cast<int64_t>(GetMonthlyInterest(principal, rate)), term_months, 1, Rounding::Up);
}
