/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file company_loan_balance.h Tunables of loans between companies and of the security behind them. */

#ifndef COMPANY_LOAN_BALANCE_H
#define COMPANY_LOAN_BALANCE_H

#include "company_loan_type.h"

/** Smallest loan between companies, in pounds. */
static constexpr int64_t COMPANY_LOAN_MIN_PRINCIPAL = 10'000;

/** Shortest term of a loan between companies, in months. */
static constexpr uint16_t COMPANY_LOAN_MIN_TERM_MONTHS = 6;

/** Longest term of a loan between companies, in months (ten years). */
static constexpr uint16_t COMPANY_LOAN_MAX_TERM_MONTHS = 120;

/**
 * Most a loan between companies may charge above the base rate (20 %): a usurious rate would move
 * money between companies as "interest".
 */
static constexpr BasisPoints COMPANY_LOAN_MAX_MARGIN{2'000};

/**
 * Days an offer or a request stands before it lapses: six weeks, longer than any month, so a company
 * that answers once a month (an AI's finance director at its monthly review) always sees it.
 */
static constexpr int32_t COMPANY_LOAN_OFFER_DAYS = 45;

/** Days before an offer or a request lapses at which its addressee is reminded of it (display only): a fortnight. */
static constexpr int32_t COMPANY_LOAN_REMINDER_DAYS = 14;
/** Most open offers and requests a company may have made at once. */
static constexpr size_t COMPANY_LOAN_MAX_OPEN_OFFERS = 8;

/** The terms the order dialog offers for a loan between companies, in months: within the allowed span, from half a year to ten years. */
inline constexpr std::array<uint16_t, 7> COMPANY_LOAN_USUAL_TERMS{6, 12, 24, 36, 60, 84, 120};
/** The margins over the base rate the order dialog offers for a loan between companies: from the base rate (the floor) to the cap. */
inline constexpr std::array<BasisPoints, 12> COMPANY_LOAN_USUAL_MARGINS{
	BasisPoints{0}, BasisPoints{100}, BasisPoints{200}, BasisPoints{300}, BasisPoints{400}, BasisPoints{500},
	BasisPoints{600}, BasisPoints{800}, BasisPoints{1'000}, BasisPoints{1'200}, BasisPoints{1'500}, BasisPoints{2'000},
};
/** Months a loan between companies must be in arrears before its lender seizes the collateral: the grace period of the arrears. */
static constexpr uint8_t COMPANY_LOAN_SEIZURE_MONTHS = 3;

/** Most assets a company may have pledged at once (to banks and companies). */
static constexpr size_t DEBT_MAX_LIENS_PER_COMPANY = 16;

/**
 * What a loan to another company is worth to its lender, by the borrower's grade: a share of what is
 * owed (AAA to BBB in full, D a quarter). A secured loan is worth at least what its collateral would
 * fetch in a forced sale, up to what is owed. A loan to a shaky borrower is not worth its face value,
 * so lending cannot dress up a balance sheet.
 */
inline constexpr std::array<BasisPoints, CREDIT_GRADE_COUNT> COMPANY_LOAN_RECOVERY{
	BASIS_POINTS_FULL, BASIS_POINTS_FULL, BASIS_POINTS_FULL, BASIS_POINTS_FULL, BasisPoints{9'500},
	BasisPoints{8'500}, BasisPoints{7'000}, BasisPoints{5'500}, BasisPoints{4'000}, BasisPoints{2'500},
};

/**
 * Check the consistency of the tunables of loans between companies, at compile time.
 * @return True when the limits make sense and the recovery never rises as the grade falls.
 */
constexpr bool IsCompanyLoanBalanceValid()
{
	for (uint16_t term : COMPANY_LOAN_USUAL_TERMS) {
		if (term < COMPANY_LOAN_MIN_TERM_MONTHS || term > COMPANY_LOAN_MAX_TERM_MONTHS) return false;
	}
	for (BasisPoints margin : COMPANY_LOAN_USUAL_MARGINS) {
		if (margin < BASIS_POINTS_NONE || margin > COMPANY_LOAN_MAX_MARGIN) return false;
	}
	for (size_t i = 0; i < CREDIT_GRADE_COUNT; i++) {
		if (COMPANY_LOAN_RECOVERY[i] < BASIS_POINTS_NONE || COMPANY_LOAN_RECOVERY[i] > BASIS_POINTS_FULL) return false;
		if (i > 0 && COMPANY_LOAN_RECOVERY[i] > COMPANY_LOAN_RECOVERY[i - 1]) return false;
	}
	return COMPANY_LOAN_MIN_PRINCIPAL > 0 && COMPANY_LOAN_MIN_TERM_MONTHS > 0 && COMPANY_LOAN_MIN_TERM_MONTHS <= COMPANY_LOAN_MAX_TERM_MONTHS &&
			COMPANY_LOAN_MAX_MARGIN > BASIS_POINTS_NONE && COMPANY_LOAN_OFFER_DAYS > 0 && COMPANY_LOAN_MAX_OPEN_OFFERS > 0 &&
			COMPANY_LOAN_SEIZURE_MONTHS > 0 && DEBT_MAX_LIENS_PER_COMPANY > 0 && COMPANY_LOAN_REMINDER_DAYS > 0 && COMPANY_LOAN_REMINDER_DAYS < COMPANY_LOAN_OFFER_DAYS;
}
static_assert(IsCompanyLoanBalanceValid(), "inconsistent balance of loans between companies");

#endif /* COMPANY_LOAN_BALANCE_H */
