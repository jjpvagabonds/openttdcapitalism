/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file banking_rating_gui.cpp The banking window's summary and its credit rating panel ("why am I
 * BBB?"): the grade and score of the last review, each component with its measure, its points and what
 * moves it, today's figures, and what earns the next grade, as GetCreditRating() states it.
 */

#include "../stdafx.h"
#include "bank_func.h"
#include "banking_gui.h"
#include "credit_calc.h"
#include "credit_func.h"

#include "../company_base.h"
#include "../strings_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Build the alert: where the company stands on the insolvency ladder, in one sentence with its date.
 * @param view The view; its status is filled in.
 */
static void BuildBankingAlert(BankingView &view)
{
	const InsolvencyStatus &s = view.status;
	view.alert.clear();
	view.alert_colour = TC_RED;
	if (!s.active) return;
	const std::string deadline = GetCorporateDateString(s.deadline);
	switch (s.rung) {
		case InsolvencyRung::Arrears:
			view.alert = GetString(s.next == InsolvencyRung::Liquidation ? STR_BANKING_ALERT_ARREARS_LIQUIDATE : STR_BANKING_ALERT_ARREARS_RESTRUCTURE, s.arrears, deadline);
			break;
		case InsolvencyRung::Restructuring:
			view.alert = GetString(STR_BANKING_ALERT_PROCEEDINGS, deadline);
			break;
		case InsolvencyRung::Probation:
			if (s.next == InsolvencyRung::Liquidation) {
				view.alert = GetString(STR_BANKING_ALERT_PROBATION_ARREARS, s.arrears, deadline);
			} else {
				view.alert = GetString(STR_BANKING_ALERT_PROBATION, GetCorporateDateString(s.restrictions_until));
				view.alert_colour = TC_ORANGE;
			}
			break;
		case InsolvencyRung::Liquidation:
			view.alert = GetString(STR_BANKING_ALERT_LIQUIDATION, s.sale_price, deadline);
			break;
		default:
			/* Distress without arrears is the company's own business: no creditor has announced anything. */
			if (s.in_distress && view.disclosure.IsFull()) {
				view.alert = GetString(STR_BANKING_ALERT_DISTRESS, s.due_soon, INSOLVENCY_DISTRESS_HORIZON_MONTHS);
				view.alert_colour = TC_ORANGE;
			}
			break;
	}
}

/**
 * Build the summary at the top of the banking window and the alert, and decide whether the distress tab shows.
 * @param view The view; the company and the viewer are filled in.
 */
void BuildBankingSummary(BankingView &view)
{
	view.banking = IsBankingEnabled();
	view.status = GetInsolvencyStatus(view.company);
	view.summary_left.clear();
	view.summary_right.clear();
	const CreditRatingInfo rating = GetCreditRating(view.company, StockQueryBasis::LastValuation);
	const CompanyBalanceSheet sheet = GetCompanyBalanceSheet(view.company, StockQueryBasis::LastValuation);
	const BalanceSheetSummary summary = GetBalanceSheetSummary(sheet);

	auto left = [&view](StringID label, std::string value, TextColour colour = TC_WHITE) { view.summary_left.push_back({GetString(label), std::move(value), colour}); };
	auto right = [&view](StringID label, std::string value, TextColour colour = TC_WHITE) { view.summary_right.push_back({GetString(label), std::move(value), colour}); };
	/* An outsider sees the grade (public) without its score, the figures rounded (disclosure_func.h); arrears are announced, so exact. */
	const CompanyDisclosure &d = view.disclosure;
	auto figure = [&d](Money amount) { return GetCorporateFigureString(d, amount); };
	const std::string grade = d.IsFull() ? GetString(STR_BANKING_GRADE_SCORE, GetCorporateGradeString(rating.grade), rating.score) : GetCorporateGradeString(rating.grade);
	left(STR_BANKING_SUMMARY_RATING, rating.rated ? grade : GetString(STR_BANKING_NOT_RATED), rating.rated ? GetCorporateGradeColour(rating.grade) : TC_WHITE);
	left(STR_BANKING_SUMMARY_TOTAL_DEBT, figure(summary.total_debt));
	left(STR_BANKING_SUMMARY_INTEREST, figure(summary.annual_interest_cost));
	right(STR_BANKING_SUMMARY_CASH, figure(sheet.cash), sheet.cash < 0 ? TC_RED : TC_WHITE);
	right(STR_BANKING_SUMMARY_CAPACITY, figure(GetCompanyBorrowingCapacity(view.company, StockQueryBasis::LastValuation)));
	if (summary.arrears > 0 || view.status.arrears > 0) {
		right(STR_BANKING_SUMMARY_OVERDUE, GetCorporateMoneyString(std::max(summary.arrears, view.status.arrears)), TC_RED);
	} else {
		right(STR_BANKING_SUMMARY_DUE_SOON, figure(view.status.due_soon), view.status.in_distress && d.IsFull() ? TC_ORANGE : TC_WHITE);
	}

	BuildBankingAlert(view);
	const InsolvencyStatus &s = view.status;
	/* The ladder's rungs are announced; distress without them is the company's own business. */
	const bool distress_known = s.rung != InsolvencyRung::Solvent || s.restructured_debt > 0 || (s.in_distress && d.IsFull());
	view.distress = s.active && distress_known;
}

/**
 * Build the paragraph on the next review: the scores that move the grade, today's score, and the cash
 * or the repayment that would earn the better grade now.
 * @param panel The panel to add to.
 * @param rating The rating.
 * @param status Where the company stands with the court.
 */
static void AddNextGradeText(CorporatePanel &panel, const CreditRatingInfo &rating, const InsolvencyStatus &status)
{
	if (rating.in_arrears) {
		panel.AddText(GetString(rating.in_default ? STR_BANKING_RATING_DEFAULT : STR_BANKING_RATING_ARREARS, GetCorporateGradeString(CREDIT_ARREARS_GRADE), CREDIT_DEFAULT_GRACE_MONTHS), TC_RED);
		return;
	}
	const bool best = rating.grade == CreditGrade::AAA;
	const CreditGrade better = best ? rating.grade : static_cast<CreditGrade>(to_underlying(rating.grade) - 1);
	const CreditGrade worse = static_cast<CreditGrade>(std::min<uint8_t>(to_underlying(rating.grade) + 1, to_underlying(CreditGrade::C)));
	if (best) {
		panel.AddText(GetString(STR_BANKING_RATING_NEXT_BEST, GetCorporateDateString(rating.next_review), rating.downgrade_score, GetCorporateGradeString(worse), rating.now.score));
	} else {
		panel.AddText(GetString(STR_BANKING_RATING_NEXT, GetCorporateDateString(rating.next_review), rating.upgrade_score, GetCorporateGradeString(better), rating.downgrade_score, GetCorporateGradeString(worse), rating.now.score));
		if (rating.cash_for_upgrade.has_value() && rating.repayment_for_upgrade.has_value()) {
			panel.AddText(GetString(STR_BANKING_RATING_EARN_BOTH, *rating.cash_for_upgrade, *rating.repayment_for_upgrade, GetCorporateGradeString(better)));
		} else if (rating.cash_for_upgrade.has_value()) {
			panel.AddText(GetString(STR_BANKING_RATING_EARN_CASH, *rating.cash_for_upgrade, GetCorporateGradeString(better)));
		} else if (rating.repayment_for_upgrade.has_value()) {
			panel.AddText(GetString(STR_BANKING_RATING_EARN_REPAYMENT, *rating.repayment_for_upgrade, GetCorporateGradeString(better)));
		} else {
			panel.AddText(GetString(STR_BANKING_RATING_EARN_NONE, GetCorporateGradeString(better)));
		}
	}
	if (status.grade_ceiling != CreditGrade::End) panel.AddText(GetString(STR_BANKING_RATING_CEILING, GetCorporateGradeString(status.grade_ceiling)), TC_ORANGE);
}

/**
 * Build the credit rating panel.
 * @param view The view; the summary is built.
 */
void BuildCreditRatingPanel(BankingView &view)
{
	CorporatePanel &panel = view.rating;
	panel.blocks.clear();
	const CreditRatingInfo rating = GetCreditRating(view.company, StockQueryBasis::LastValuation);
	if (!rating.rated) {
		panel.AddText(GetString(STR_BANKING_RATING_NEUTRAL, GetCorporateGradeString(rating.grade)));
		return;
	}
	if (!view.disclosure.IsFull()) {
		/* The grade, its date and what it does are public; the score and its components are the company's and its insiders'. */
		panel.AddText(GetString(STR_BANKING_RATING_HEADER_PUBLIC, GetCorporateGradeString(rating.grade), GetCorporateDateString(rating.reviewed)), GetCorporateGradeColour(rating.grade));
		panel.AddText(GetString(STR_BANKING_RATING_EFFECT, GetCorporateGradeString(rating.grade), GetCorporatePercentString(rating.spread), GetCorporateChangeString(rating.valuation_adjustment)));
		panel.AddText(GetString(STR_BANKING_PRIVATE_NOTE, view.company, GetStockStakeThreshold(StakeLevel::Insider).base() / BASIS_POINTS_PER_PERCENT), TC_BLACK, FS_SMALL);
		return;
	}
	panel.AddText(GetString(STR_BANKING_RATING_HEADER, GetCorporateGradeString(rating.grade), rating.score, CREDIT_SCORE_MAX, GetCorporateDateString(rating.reviewed)), GetCorporateGradeColour(rating.grade));

	CorporateTable table;
	table.headers = {GetString(STR_BANKING_RATING_COLUMN_COMPONENT), GetString(STR_BANKING_RATING_COLUMN_MEASURE), GetString(STR_BANKING_RATING_COLUMN_POINTS),
			GetString(STR_BANKING_RATING_COLUMN_TODAY), GetString(STR_BANKING_RATING_COLUMN_POINTS_TODAY)};
	BasisPoints seasoning = BASIS_POINTS_FULL;
	for (size_t i = 0; i < CREDIT_COMPONENT_COUNT; i++) {
		const CreditComponentScore &review = rating.review[i];
		CreditComponentScore at_review = rating.now.components[i];
		at_review.value = review.value;
		at_review.measure = review.measure;
		const CreditComponentScore &now = rating.now.components[i];
		/* A component too young to measure carries no seasoning: the note is about those that are measured. */
		if (now.measure != CreditMeasure::Unknown) seasoning = std::min(seasoning, now.seasoning);
		table.AddRow({
			{GetString(GetCreditComponentNameString(review.component)), TC_GOLD},
			{GetCreditComponentMeasureString(at_review)},
			{GetString(STR_BANKING_POINTS, review.points, review.max_points)},
			{GetCreditComponentMeasureString(now)},
			{GetString(STR_BANKING_POINTS, now.points, now.max_points), now.points < review.points ? TC_ORANGE : TC_WHITE},
		});
	}
	table.AddRow({{GetString(STR_BANKING_RATING_SCORE), TC_GOLD}, {}, {GetString(STR_BANKING_POINTS, rating.score, CREDIT_SCORE_MAX)}, {},
			{GetString(STR_BANKING_POINTS, rating.now.score, CREDIT_SCORE_MAX), rating.now.score < rating.score ? TC_ORANGE : TC_WHITE}}, true);
	panel.AddTable(std::move(table));

	AddNextGradeText(panel, rating, view.status);
	panel.AddText(GetString(STR_BANKING_RATING_EFFECT, GetCorporateGradeString(rating.grade), GetCorporatePercentString(rating.spread), GetCorporateChangeString(rating.valuation_adjustment)));
	if (seasoning < BASIS_POINTS_FULL) panel.AddText(GetString(STR_BANKING_RATING_SEASONING, GetCorporatePercentString(seasoning)), TC_BLACK, FS_SMALL);
	for (size_t i = 0; i < CREDIT_COMPONENT_COUNT; i++) {
		const CreditComponent component = static_cast<CreditComponent>(i);
		panel.AddText(GetString(STR_BANKING_RATING_LEVER, GetCreditComponentNameString(component), GetCreditComponentLeverString(component)), TC_BLACK, FS_SMALL);
	}
}
