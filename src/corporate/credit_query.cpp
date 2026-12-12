/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file credit_query.cpp Queries of credit: the balance sheet and the rating with its breakdown (see credit_func.h). */

#include "../stdafx.h"
#include "bank_base.h"

#include "../company_base.h"
#include "../timer/timer_game_economy.h"

#include "../strings_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/** Economy months per quarter: ratings are reviewed on the first day of months 0, 3, 6 and 9. */
static constexpr uint8_t CREDIT_MONTHS_PER_QUARTER = 3;
/** Quarters per year, for the track record's quarters of accounts in years. */
static constexpr int64_t CREDIT_QUARTERS_PER_YEAR = 4;

/**
 * Get a company's balance sheet: what it owns, what it owes to whom at which rate and what is
 * overdue, what it earned and paid in interest.
 * @param company The company.
 * @param basis Whether to walk the vehicles now or take their value at the last valuation.
 * @return The balance sheet; empty for a company that does not exist.
 */
CompanyBalanceSheet GetCompanyBalanceSheet(CompanyID company, StockQueryBasis basis)
{
	if (!Company::IsValidID(company)) return {};
	return _credit_market.GetBalanceSheet(company, GatherCompanyAccounts(company, basis));
}

/**
 * Get the totals of a balance sheet.
 * @param sheet The balance sheet.
 * @return Assets, debts, net assets, asset value, earnings, interest and leverage.
 */
BalanceSheetSummary GetBalanceSheetSummary(const CompanyBalanceSheet &sheet)
{
	const CreditEarnings earnings = GetCreditEarnings(sheet);
	BalanceSheetSummary summary;
	summary.total_assets = GetTotalAssets(sheet);
	summary.total_debt = GetTotalDebt(sheet);
	summary.net_debt = GetNetDebt(sheet);
	summary.net_assets = GetNetAssets(sheet);
	summary.asset_value = GetAssetValue(sheet);
	summary.arrears = GetTotalArrears(sheet);
	summary.ebit = earnings.ebit;
	summary.profit = earnings.profit;
	summary.interest_paid = earnings.interest_paid;
	summary.annual_interest_cost = GetAnnualInterestCost(sheet);
	summary.leverage = GetLeverage(sheet);
	return summary;
}

/**
 * Get a company's credit rating with everything that explains it: the last review's components
 * (which gave the grade), today's assessment (where the next review is heading), the scores at which
 * the next review moves the grade, the cash or repayment that would earn the better grade, the
 * spread and the share valuation the grade brings, and the arrears.
 * @param company The company.
 * @param basis Whether to walk the vehicles now or take their value at the last valuation (for today's assessment).
 * @return The rating; CreditRatingInfo::rated is false (and the grade neutral) while banking is off.
 */
CreditRatingInfo GetCreditRating(CompanyID company, StockQueryBasis basis)
{
	CreditRatingInfo info;
	if (CheckBankActor(company) != BankRefusal::None) return info;

	const CreditRecord &record = _credit_market.Get(company).record;
	info.rated = true;
	info.grade = record.grade;
	info.score = record.score;
	for (size_t i = 0; i < CREDIT_COMPONENT_COUNT; i++) {
		CreditComponentScore &component = info.review[i];
		component.component = static_cast<CreditComponent>(i);
		component.value = record.values[i];
		component.points = record.points[i];
		component.measure = record.measures[i];
		component.max_points = GetCreditComponentRules(component.component).max_points;
		component.fraction = ToBasisPoints(component.points, component.max_points, Rounding::Down);
	}
	info.reviewed = record.reviewed;
	info.months_to_review = static_cast<uint8_t>(CREDIT_MONTHS_PER_QUARTER - TimerGameEconomy::month % CREDIT_MONTHS_PER_QUARTER);
	info.next_review = GetBankMonthStart(info.months_to_review);
	info.upgrade_score = GetCreditUpgradeScore(record.grade);
	info.downgrade_score = GetCreditDowngradeScore(record.grade);
	info.spread = GetCreditSpread(record.grade);
	info.valuation_adjustment = GetCreditValuationAdjustment(record.grade);

	const CreditAssessmentInputs inputs = _credit_market.GetAssessmentInputs(company, GatherCompanyAccounts(company, basis), GetCreditContext());
	info.now = AssessCredit(inputs);
	info.cash_for_upgrade = GetCashForCreditUpgrade(inputs, record.grade);
	info.repayment_for_upgrade = GetRepaymentForCreditUpgrade(inputs, record.grade);

	info.arrears = GetCompanyArrears(company);
	info.in_arrears = info.arrears > 0;
	info.in_default = record.grade == CreditGrade::D;
	info.arrears_since = record.arrears_since;
	info.arrears_months = record.arrears_months;
	info.months_since_arrears = record.months_since_arrears;
	return info;
}

/**
 * Get a company's credit grade.
 * @param company The company.
 * @return The grade of its last review; #CREDIT_NEUTRAL_GRADE while banking is off.
 */
CreditGrade GetCompanyCreditGrade(CompanyID company)
{
	if (CheckBankActor(company) != BankRefusal::None) return CREDIT_NEUTRAL_GRADE;
	return _credit_market.Get(company).record.grade;
}

/**
 * Get the insolvency court order a company is under (insolvency_court.h), which the banks keep with
 * its credit record: every system refuses what the order forbids.
 * @param company The company.
 * @return The restriction; none while banking is off or for a company that does not exist.
 */
CourtRestriction GetCompanyCourtRestriction(CompanyID company)
{
	if (CheckBankActor(company) != BankRefusal::None) return CourtRestriction::None;
	return _credit_market.Get(company).record.court;
}

/**
 * Get the adjustment of a company's earnings multiple on the stock exchange for its credit grade:
 * the extension point the stock valuation left for the rating (ValuationInputs::credit_adjustment).
 * @param company The company.
 * @return The adjustment; 0 while banking is off.
 */
BasisPoints GetCompanyCreditValuationAdjustment(CompanyID company)
{
	if (CheckBankActor(company) != BankRefusal::None) return BASIS_POINTS_NONE;
	return GetCreditValuationAdjustment(_credit_market.Get(company).record.grade);
}

/**
 * Get the name of a component of the credit score, for a window.
 * @param component The component.
 * @return The name.
 */
StringID GetCreditComponentNameString(CreditComponent component)
{
	switch (component) {
		case CreditComponent::Leverage: return STR_CREDIT_COMPONENT_LEVERAGE;
		case CreditComponent::InterestCover: return STR_CREDIT_COMPONENT_INTEREST_COVER;
		case CreditComponent::ProfitTrend: return STR_CREDIT_COMPONENT_PROFIT_TREND;
		case CreditComponent::Liquidity: return STR_CREDIT_COMPONENT_LIQUIDITY;
		case CreditComponent::TrackRecord: return STR_CREDIT_COMPONENT_TRACK_RECORD;
		default: return STR_CORPORATE_NOT_APPLICABLE;
	}
}

/**
 * Get what moves a component of the credit score, as a sentence for a window.
 * @param component The component.
 * @return The sentence.
 */
StringID GetCreditComponentLeverString(CreditComponent component)
{
	switch (component) {
		case CreditComponent::Leverage: return STR_CREDIT_LEVER_LEVERAGE;
		case CreditComponent::InterestCover: return STR_CREDIT_LEVER_INTEREST_COVER;
		case CreditComponent::ProfitTrend: return STR_CREDIT_LEVER_PROFIT_TREND;
		case CreditComponent::Liquidity: return STR_CREDIT_LEVER_LIQUIDITY;
		case CreditComponent::TrackRecord: return STR_CREDIT_LEVER_TRACK_RECORD;
		default: return STR_CORPORATE_NOT_APPLICABLE;
	}
}

/**
 * Get the measure of a component of the credit score in words, in its own unit: leverage as a share of
 * the asset value, interest cover as a multiple, the profit trend as a change, liquidity in months of
 * costs, the track record in years of accounts; or why it was not measured.
 * @param score The component.
 * @return The text, e.g. "42.50%", "3.1x", "+12.00%", "4.5 months", "3.25 years".
 */
std::string GetCreditComponentMeasureString(const CreditComponentScore &score)
{
	if (score.measure == CreditMeasure::NotNeeded) return GetString(STR_CREDIT_MEASURE_NOT_NEEDED);
	if (score.measure == CreditMeasure::Unknown) return GetString(STR_CREDIT_MEASURE_UNKNOWN);
	/* Measures are basis points of their unit (credit_balance.h). */
	const int64_t value = std::clamp<int64_t>(score.value, -CREDIT_LEVERAGE_UNBACKED * 10, CREDIT_LEVERAGE_UNBACKED * 10);
	switch (score.component) {
		case CreditComponent::Leverage:
			if (value >= CREDIT_LEVERAGE_UNBACKED) return GetString(STR_CREDIT_MEASURE_UNBACKED);
			return GetString(STR_CORPORATE_PERCENT, value, 2);
		case CreditComponent::InterestCover: return GetString(STR_CORPORATE_MULTIPLE, value / (BASIS_POINTS_PER_UNIT / 10), 1);
		case CreditComponent::ProfitTrend: return GetString(value < 0 ? STR_CORPORATE_CHANGE_DOWN : STR_CORPORATE_CHANGE_UP, std::abs(value), 2);
		case CreditComponent::Liquidity: return GetString(STR_CREDIT_MEASURE_MONTHS, value / (BASIS_POINTS_PER_UNIT / 10), 1);
		case CreditComponent::TrackRecord: return GetString(STR_CREDIT_MEASURE_YEARS, value / CREDIT_QUARTERS_PER_YEAR / (BASIS_POINTS_PER_UNIT / 100), 2);
		default: return {};
	}
}
