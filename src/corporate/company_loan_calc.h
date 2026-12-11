/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file company_loan_calc.h Pure formulas of loans between companies: the rates allowed, and what a loan is worth to its lender. No game state is read. */

#ifndef COMPANY_LOAN_CALC_H
#define COMPANY_LOAN_CALC_H

#include "company_loan_balance.h"
#include "credit_calc.h"

bool IsCompanyLoanRateAllowed(BasisPoints rate, BasisPoints base_rate);
bool IsCompanyLoanTermAllowed(uint16_t term_months);
BasisPoints GetCompanyLoanRecovery(CreditGrade borrower_grade, int64_t borrower_leverage);
Money GetCompanyLoanValue(Money owed, BasisPoints recovery, Money collateral_recovery);
Money GetCompanyLoanCollateralRecovery(Money collateral_value, Money owed, bool keep_collateral);
Money GetCompanyLoanInterestOverTerm(Money principal, BasisPoints rate, uint16_t term_months);

#endif /* COMPANY_LOAN_CALC_H */
