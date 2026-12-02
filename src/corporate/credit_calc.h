/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file credit_calc.h Pure formulas of credit: the balance sheet's totals, the credit score and its
 * components, the grade with its hysteresis, and what would move it. No game state is read.
 */

#ifndef CREDIT_CALC_H
#define CREDIT_CALC_H

#include "credit_balance.h"

/**
 * Check whether a value is a real grade.
 * @param grade The value.
 * @return True for AAA to D.
 */
constexpr bool IsValidCreditGrade(CreditGrade grade)
{
	return to_underlying(grade) < CREDIT_GRADE_COUNT;
}

/**
 * Check whether a grade is at least as good as another.
 * @param grade The grade.
 * @param minimum The grade to compare with.
 * @return True when \a grade is \a minimum or better.
 */
constexpr bool IsCreditGradeAtLeast(CreditGrade grade, CreditGrade minimum)
{
	return to_underlying(grade) <= to_underlying(minimum);
}

/**
 * Get the worse of two grades.
 * @param a A grade.
 * @param b Another grade.
 * @return The worse one.
 */
constexpr CreditGrade GetWorseCreditGrade(CreditGrade a, CreditGrade b)
{
	return to_underlying(a) >= to_underlying(b) ? a : b;
}

/**
 * Get the rules of a component.
 * @param component The component; must be valid.
 * @return Its weight and scale.
 */
constexpr const CreditComponentRules &GetCreditComponentRules(CreditComponent component)
{
	assert(to_underlying(component) < CREDIT_COMPONENT_COUNT);
	return _credit_component_rules[to_underlying(component)];
}

/* The balance sheet. */

Money GetTotalDebt(const CompanyBalanceSheet &sheet);
Money GetTotalArrears(const CompanyBalanceSheet &sheet);
Money GetNetDebt(const CompanyBalanceSheet &sheet);
Money GetNetAssets(const CompanyBalanceSheet &sheet);
Money GetTotalAssets(const CompanyBalanceSheet &sheet);
CreditEarnings GetCreditEarnings(const CompanyBalanceSheet &sheet);
Money GetAssetValue(const CompanyBalanceSheet &sheet);
Money GetAnnualInterestCost(const CompanyBalanceSheet &sheet);
Money GetMonthlyCosts(const CompanyBalanceSheet &sheet);
int64_t GetLeverage(const CompanyBalanceSheet &sheet);
int64_t GetLeverageOf(Money net_debt, Money asset_value);
Money GetCrownOverdraftArrears(const CompanyAccounts &accounts);
Money GetMaterialArrearsThreshold(const CompanyAccounts &accounts);
CompanyAccounts CombineMergerAccounts(const CompanyAccounts &acquirer, const CompanyAccounts &target, Money payout, Money cancelled_holdings);

/* The rating. */

std::string_view GetCreditGradeName(CreditGrade grade);
std::string_view GetCreditComponentName(CreditComponent component);
BasisPoints GetCreditComponentFraction(int64_t value, const CreditComponentRules &rules);
CreditAssessment AssessCredit(const CreditAssessmentInputs &inputs);
CreditGrade GetCreditGradeForScore(int score);
CreditGrade ReviewCreditGrade(CreditGrade current, int score, CreditReviewKind kind);
CreditGrade CapCreditGradeForArrears(CreditGrade grade, bool in_arrears, uint8_t arrears_months);
CreditGrade CapCreditGradeForCourt(CreditGrade grade, CreditGrade ceiling);
int GetCreditUpgradeScore(CreditGrade grade);
int GetCreditDowngradeScore(CreditGrade grade);
BasisPoints GetCreditSpread(CreditGrade grade);
BasisPoints GetCreditValuationAdjustment(CreditGrade grade);
std::optional<Money> GetCashForCreditUpgrade(const CreditAssessmentInputs &inputs, CreditGrade grade);
std::optional<Money> GetRepaymentForCreditUpgrade(const CreditAssessmentInputs &inputs, CreditGrade grade);

#endif /* CREDIT_CALC_H */
