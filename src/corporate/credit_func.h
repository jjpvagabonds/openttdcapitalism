/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file credit_func.h Queries of credit: the balance sheet and the credit rating, with everything
 * that explains them ("why am I BBB?").
 *
 * While banking is off every company has the neutral rating #CREDIT_NEUTRAL_GRADE, which leaves the
 * stock valuation unchanged; the balance sheet still lists upstream's loan.
 */

#ifndef CREDIT_FUNC_H
#define CREDIT_FUNC_H

#include "credit_type.h"
#include "stock_func.h"

/** The grade every company has while banking is off: no adjustment of its share valuation. */
static constexpr CreditGrade CREDIT_NEUTRAL_GRADE = CreditGrade::BBB;

/** The totals of a balance sheet, computed by the credit rules (credit_calc.h). */
struct BalanceSheetSummary {
	Money total_assets = 0; ///< Vehicles, shareholdings and positive cash.
	Money total_debt = 0; ///< Every debt.
	Money net_debt = 0; ///< Total debt less cash; zero or more.
	Money net_assets = 0; ///< Assets less debts: the stock exchange's book value.
	Money asset_value = 0; ///< What lenders count: vehicles, shareholdings and years of earnings before interest.
	Money arrears = 0; ///< The overdue part of the debt.
	Money ebit = 0; ///< Earnings before interest of the trailing year.
	Money profit = 0; ///< Profit after interest of the trailing year.
	Money interest_paid = 0; ///< Interest paid in the trailing year.
	Money annual_interest_cost = 0; ///< What the debt costs a year at this month's rates.
	int64_t leverage = 0; ///< Net debt / asset value, basis points.
};

/** A company's credit rating with everything a breakdown shows. */
struct CreditRatingInfo {
	bool rated = false; ///< Whether banking rates companies (it is on); otherwise the grade is #CREDIT_NEUTRAL_GRADE and nothing else is filled in.
	CreditGrade grade = CREDIT_NEUTRAL_GRADE; ///< The grade.
	int score = 0; ///< The score of the last review.
	std::array<CreditComponentScore, CREDIT_COMPONENT_COUNT> review{}; ///< Each component at the last review: measure, points, weight and fraction (the grade came from these).
	CreditAssessment now{}; ///< The assessment as it would be today, with the measures' states and seasoning: where the next review is heading.
	TimerGameEconomy::Date reviewed{}; ///< Date of the last review.
	uint8_t months_to_review = 0; ///< Months until the next quarterly review.
	TimerGameEconomy::Date next_review{}; ///< The day of the next quarterly review.
	int upgrade_score = 0; ///< Score the next review needs for a better grade (above #CREDIT_SCORE_MAX for AAA).
	int downgrade_score = 0; ///< Score below which the next review lowers the grade.
	std::optional<Money> cash_for_upgrade; ///< New cash (profit, issue, injection) that would earn the better grade now; none when no amount would.
	std::optional<Money> repayment_for_upgrade; ///< Debt repaid from cash that would earn it now; none when no repayment would.
	BasisPoints spread{0}; ///< The rating spread of the grade.
	BasisPoints valuation_adjustment{0}; ///< What the grade does to the stock exchange's earnings multiple.
	bool in_arrears = false; ///< Whether the company is in arrears.
	bool in_default = false; ///< Whether the arrears outlasted the grace period (grade D).
	Money arrears = 0; ///< What is overdue.
	TimerGameEconomy::Date arrears_since{}; ///< When the arrears began.
	uint8_t arrears_months = 0; ///< Whole months they have lasted.
	uint8_t months_since_arrears = UINT8_MAX; ///< Months since the company was last in arrears (#UINT8_MAX for never).
};

CompanyBalanceSheet GetCompanyBalanceSheet(CompanyID company, StockQueryBasis basis);
BalanceSheetSummary GetBalanceSheetSummary(const CompanyBalanceSheet &sheet);
CreditRatingInfo GetCreditRating(CompanyID company, StockQueryBasis basis);
CreditGrade GetCompanyCreditGrade(CompanyID company);
BasisPoints GetCompanyCreditValuationAdjustment(CompanyID company);
CourtRestriction GetCompanyCourtRestriction(CompanyID company);
StringID GetCreditComponentNameString(CreditComponent component);
StringID GetCreditComponentLeverString(CreditComponent component);
std::string GetCreditComponentMeasureString(const CreditComponentScore &score);

#endif /* CREDIT_FUNC_H */
