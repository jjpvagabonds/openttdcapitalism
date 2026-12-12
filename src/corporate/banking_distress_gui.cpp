/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file banking_distress_gui.cpp The banking window's distress panel: where the company stands on the
 * insolvency ladder and what happens next and when (GetInsolvencyStatus()), what is overdue to whom and
 * what curing costs (GetCompanyDebtClaims()), the restructuring the court would make
 * (PreviewRestructuring(): who gets what, the founder's share, the new loan), the probation's
 * restrictions and when each ends, and the restructured loan (GetRestructuredLoans()).
 */

#include "../stdafx.h"
#include "bank_func.h"
#include "banking_gui.h"
#include "credit_calc.h"
#include "credit_func.h"
#include "debt_func.h"

#include "../company_base.h"
#include "../strings_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Name a creditor of a debt for a window: the bank, the bondholders of a bond, a lending company.
 * @param creditor The creditor.
 * @param debt The debt it is owed.
 * @return The name.
 */
std::string GetCreditorName(const Creditor &creditor, const DebtRef &debt)
{
	std::string name;
	switch (creditor.kind) {
		case CreditorKind::Bank: name = GetString(GetLenderNameString(creditor.lender)); break;
		case CreditorKind::Company:
			if (!Company::IsValidID(creditor.company)) {
				name = GetString(STR_BANKING_CREDITOR_FORMER);
			} else if (debt.kind == DebtKind::CompanyLoan) {
				name = GetString(STR_BANKING_CREDITOR_COMPANY_LOAN, creditor.company, debt.id);
			} else {
				name = GetString(STR_COMPANY_NAME, creditor.company);
			}
			break;
		default: name = debt.kind == DebtKind::Bond ? GetString(STR_BANKING_CREDITOR_BONDHOLDERS, debt.id) : GetString(STR_BANKING_CREDITOR_PUBLIC); break;
	}
	if (debt.kind == DebtKind::Restructured) name = GetString(STR_BANKING_CREDITOR_RESTRUCTURED, name);
	return name;
}

/**
 * Add the sentence of where the company stands and what happens next.
 * @param panel The panel.
 * @param s The status.
 */
static void AddDistressStatus(CorporatePanel &panel, const InsolvencyStatus &s)
{
	const std::string deadline = GetCorporateDateString(s.deadline);
	switch (s.rung) {
		case InsolvencyRung::Arrears:
			panel.AddText(GetString(s.next == InsolvencyRung::Liquidation ? STR_BANKING_DISTRESS_ARREARS_LIQUIDATE : STR_BANKING_DISTRESS_ARREARS_RESTRUCTURE, s.arrears, s.arrears_months, deadline), TC_RED);
			break;
		case InsolvencyRung::Restructuring:
			panel.AddText(GetString(s.voluntary ? STR_BANKING_DISTRESS_FILED : STR_BANKING_DISTRESS_PROCEEDINGS, deadline), TC_RED);
			break;
		case InsolvencyRung::Probation:
			if (s.next == InsolvencyRung::Liquidation) {
				panel.AddText(GetString(STR_BANKING_DISTRESS_PROBATION_ARREARS, s.arrears, deadline), TC_RED);
			} else {
				panel.AddText(GetString(STR_BANKING_DISTRESS_PROBATION, GetCorporateDateString(s.restrictions_until)), TC_ORANGE);
			}
			break;
		case InsolvencyRung::Liquidation:
			if (s.phase == LiquidationPhase::Sale) {
				panel.AddText(GetString(STR_BANKING_DISTRESS_LIQUIDATION_SALE, s.sale_price, deadline), TC_RED);
			} else {
				panel.AddText(GetString(STR_BANKING_DISTRESS_LIQUIDATION_AUCTIONS, deadline), TC_RED);
			}
			break;
		default:
			if (s.in_distress) panel.AddText(GetString(STR_BANKING_DISTRESS_DUE, s.due_soon, INSOLVENCY_DISTRESS_HORIZON_MONTHS), TC_ORANGE);
			if (s.restructured_debt > 0) panel.AddText(GetString(STR_BANKING_DISTRESS_RESTRUCTURED_DEBT, s.restructured_debt));
			break;
	}
}

/**
 * Add what is overdue to whom, and what curing costs.
 * @param panel The panel.
 * @param view The view.
 */
static void AddArrears(CorporatePanel &panel, const BankingView &view)
{
	const InsolvencyStatus &s = view.status;
	if (s.arrears <= 0) return;
	CorporateTable table;
	table.headers = {GetString(STR_BANKING_DISTRESS_COLUMN_CREDITOR), GetString(STR_BANKING_DISTRESS_COLUMN_OVERDUE)};
	for (const DebtClaim &claim : GetCompanyDebtClaims(view.company)) {
		if (claim.overdue > 0) table.AddRow({{GetCreditorName(claim.creditor, claim.debt), TC_GOLD}, {GetCorporateMoneyString(claim.overdue), TC_RED}});
	}
	const Money overdraft = GetCompanyOverdraftArrears(view.company);
	if (overdraft > 0) table.AddRow({{GetString(STR_BANKING_CREDITOR_OVERDRAFT), TC_GOLD}, {GetCorporateMoneyString(overdraft), TC_RED}});
	table.AddRow({{GetString(STR_BANKING_DISTRESS_TO_CURE), TC_GOLD}, {GetCorporateMoneyString(s.arrears), TC_RED}}, true);
	panel.AddTable(std::move(table));

	const CompanyBalanceSheet sheet = GetCompanyBalanceSheet(view.company, StockQueryBasis::LastValuation);
	const BankFacilityTerms crown = GetBankFacilityTerms(view.company, Lender::CrownSavings, StockQueryBasis::LastValuation);
	panel.AddText(GetString(STR_BANKING_DISTRESS_CURE, s.arrears, sheet.cash, crown.available));
}

/**
 * Add the restructuring the court would make: every claim's fate, the founder's share, the new loan.
 * @param panel The panel.
 * @param view The view; its preview is filled in.
 */
static void AddRestructuringPreview(CorporatePanel &panel, const BankingView &view)
{
	const RestructuringPreview &p = view.preview;
	const RestructuringPlan &plan = p.plan;
	const bool proceedings = view.status.rung == InsolvencyRung::Restructuring;
	panel.AddText(proceedings ? GetString(STR_BANKING_PREVIEW_SETTLEMENT, GetCorporateDateString(p.settlement)) : GetString(STR_BANKING_PREVIEW_FILING), TC_WHITE);

	const std::string na = GetCorporateNotApplicableString();
	auto money = [&na](Money m) { return m != 0 ? GetCorporateShortMoneyString(m) : na; };
	CorporateTable table;
	table.headers = {GetString(STR_BANKING_DISTRESS_COLUMN_CREDITOR), GetString(STR_BANKING_PREVIEW_COLUMN_OWED), GetString(STR_BANKING_PREVIEW_COLUMN_CASH), GetString(STR_BANKING_PREVIEW_COLUMN_TERMED),
			GetString(STR_BANKING_PREVIEW_COLUMN_SHARES), GetString(STR_BANKING_PREVIEW_COLUMN_LOST)};
	for (const RestructuringClaimPreview &claim : p.claims) {
		const RestructuringClaimOutcome &o = claim.outcome;
		table.AddRow({{GetCreditorName(claim.creditor, claim.debt), TC_GOLD}, {money(o.owed)}, {money(o.swept)}, {money(o.termed)},
				{o.shares > 0 ? GetString(STR_BANKING_PREVIEW_SHARES, GetCorporateShortMoneyString(o.converted), o.shares.base()) : na}, {money(o.written_off), o.written_off > 0 ? TC_ORANGE : TC_WHITE}});
	}
	table.AddRow({{GetString(STR_BANKING_PREVIEW_TOTAL), TC_GOLD}, {money(plan.owed)}, {money(plan.swept)}, {money(plan.termed)},
			{plan.new_shares > 0 ? GetString(STR_BANKING_PREVIEW_SHARES, GetCorporateShortMoneyString(plan.converted), plan.new_shares.base()) : na}, {money(plan.written_off), plan.written_off > 0 ? TC_ORANGE : TC_WHITE}}, true);
	panel.AddTable(std::move(table));

	CorporateFigures figures;
	auto add = [&figures](StringID label, std::string value, TextColour colour = TC_WHITE) { figures.push_back({GetString(label), std::move(value), colour}); };
	const BasisPoints control = GetStockStakeThreshold(StakeLevel::Control);
	const bool loses_control = plan.founder_stake_before > control && plan.founder_stake_after <= control;
	add(STR_BANKING_TERM_FOUNDER_SHARE, GetChangeText(GetCorporatePercentString(plan.founder_stake_before), GetCorporatePercentString(plan.founder_stake_after)), loses_control ? TC_ORANGE : TC_WHITE);
	add(STR_BANKING_TERM_EQUITY, GetChangeText(GetCorporateMoneyString(plan.equity_before), GetCorporateMoneyString(plan.equity_after)));
	std::string controller;
	if (plan.founder_stake_after > control) {
		controller = GetString(STR_BANKING_CONTROL_FOUNDER);
	} else if (Company::IsValidID(p.controller_after)) {
		controller = GetString(STR_BANKING_CONTROL_COMPANY, p.controller_after);
	} else {
		controller = GetString(STR_BANKING_CONTROL_NOBODY);
	}
	add(STR_BANKING_TERM_CONTROL, controller, loses_control ? TC_ORANGE : TC_WHITE);
	add(STR_BANKING_TERM_TERMED, plan.termed > 0 ? GetString(STR_BANKING_LOAN_VALUE, plan.termed, GetCorporatePercentString(p.rate)) : na);
	if (plan.installments > 0) {
		add(STR_BANKING_TERM_INSTALLMENTS, GetString(STR_BANKING_INSTALLMENTS_VALUE, plan.installments, plan.first_installment, GetCorporateDateString(p.first_payment), GetCorporateDateString(p.maturity)));
	}
	add(STR_BANKING_PREVIEW_NEW_SHARES, plan.new_shares > 0 ? GetString(STR_BANKING_PREVIEW_NEW_SHARES_VALUE, plan.new_shares.base(), GetCorporatePercentString(plan.creditor_stake)) : na);
	if (p.clawback > 0) add(STR_BANKING_TERM_CLAWBACK, GetCorporateMoneyString(p.clawback), TC_ORANGE);
	if (p.collateral_proceeds > 0) add(STR_BANKING_PREVIEW_COLLATERAL, GetCorporateMoneyString(p.collateral_proceeds));
	add(STR_BANKING_TERM_PROBATION, GetCorporateDateString(p.probation_until));
	panel.AddFigures(std::move(figures));
}

/**
 * Add the probation's restrictions, each with when it ends, and the rating's ceiling and when it rises.
 * @param panel The panel.
 * @param s The status.
 */
static void AddProbation(CorporatePanel &panel, const InsolvencyStatus &s)
{
	CorporateTable table;
	table.headers = {GetString(STR_BANKING_PROBATION_COLUMN_RESTRICTION), GetString(STR_BANKING_PROBATION_COLUMN_UNTIL)};
	const std::string until = GetCorporateDateString(s.restrictions_until);
	auto row = [&](StringID label, bool barred) { table.AddRow({{GetString(label), TC_GOLD}, {barred ? until : GetString(STR_BANKING_PROBATION_LIFTED), barred ? TC_ORANGE : TC_WHITE}}); };
	row(STR_BANKING_PROBATION_DIVIDENDS, s.dividends_barred);
	row(STR_BANKING_PROBATION_BUYBACKS, s.buybacks_barred);
	row(STR_BANKING_PROBATION_MERGERS, s.mergers_barred);
	row(STR_BANKING_PROBATION_BORROWING, s.borrowing_barred);
	if (IsValidCreditGrade(s.grade_ceiling)) {
		const std::string ceiling = IsValidCreditGrade(s.next_grade_ceiling) ?
				GetString(STR_BANKING_PROBATION_CEILING_RISES, GetCorporateGradeString(s.grade_ceiling), GetCorporateGradeString(s.next_grade_ceiling), GetCorporateDateString(s.grade_ceiling_rises)) :
				GetString(STR_BANKING_PROBATION_CEILING, GetCorporateGradeString(s.grade_ceiling), until);
		table.AddRow({{GetString(STR_BANKING_PROBATION_RATING), TC_GOLD}, {ceiling, TC_ORANGE}});
	}
	panel.AddTable(std::move(table));
}

/**
 * Add the restructured loans the company owes.
 * @param panel The panel.
 * @param view The view; its restructured loan is filled in.
 */
static void AddRestructuredLoans(CorporatePanel &panel, BankingView &view)
{
	CorporateTable table;
	table.headers = {GetString(STR_BANKING_RESTRUCTURED_COLUMN_LOAN), GetString(STR_BANKING_RESTRUCTURED_COLUMN_OWED), GetString(STR_BANKING_RESTRUCTURED_COLUMN_RATE),
			GetString(STR_BANKING_RESTRUCTURED_COLUMN_NEXT), GetString(STR_BANKING_RESTRUCTURED_COLUMN_MATURITY), GetString(STR_BANKING_RESTRUCTURED_COLUMN_OVERDUE)};
	for (const RestructuredLoanInfo &info : GetRestructuredLoans(view.company)) {
		if (info.loan.debtor != view.company) continue;
		const Money overdue = info.loan.GetArrears();
		table.AddRow({{GetString(STR_BANKING_RESTRUCTURED_ID, info.loan.id), TC_GOLD}, {GetCorporateMoneyString(info.owed)}, {GetCorporatePercentString(info.loan.rate)},
				{GetString(STR_BANKING_DATED_AMOUNT, info.next_installment, GetCorporateDateString(info.next_payment))}, {GetCorporateDateString(info.loan.maturity)},
				{overdue > 0 ? GetCorporateMoneyString(overdue) : GetCorporateNotApplicableString(), overdue > 0 ? TC_RED : TC_WHITE}});
		if (view.restructured_loan == 0) view.restructured_loan = info.loan.id;
	}
	if (table.rows.empty()) return;
	panel.AddText(GetString(STR_BANKING_RESTRUCTURED_HEADING), TC_WHITE);
	panel.AddTable(std::move(table));
}

/**
 * Build the distress panel and the state of its buttons.
 * @param view The view; the summary is built.
 * @param with_preview Whether to ask the court for its restructuring preview again (it walks the vehicles: not for a mere day).
 */
void BuildDistressPanel(BankingView &view, bool with_preview)
{
	CorporatePanel &panel = view.distress_panel;
	panel.blocks.clear();
	view.restructured_loan = 0;
	view.file_refusal.clear();
	view.repay_refusal.clear();
	const InsolvencyStatus &s = view.status;
	if (!view.distress) {
		view.has_preview = false;
		return;
	}

	AddDistressStatus(panel, s);
	if (!view.disclosure.IsFull()) {
		/* The rung and its deadline are announced; the creditors' claims and the court's plan are the company's and its insiders' business. */
		view.has_preview = false;
		view.file_refusal = GetString(STR_BANKING_ONLY_OWNER, view.company);
		panel.AddText(GetString(STR_BANKING_PRIVATE_NOTE, view.company, GetStockStakeThreshold(StakeLevel::Insider).base() / BASIS_POINTS_PER_PERCENT), TC_BLACK, FS_SMALL);
		return;
	}
	AddArrears(panel, view);

	/* What the court would do: in proceedings its settlement, before them a filing (in arrears, or in distress). */
	const bool show_preview = s.rung == InsolvencyRung::Restructuring || ((s.rung == InsolvencyRung::Arrears || s.rung == InsolvencyRung::Solvent) && s.may_restructure);
	if (show_preview && (with_preview || !view.has_preview)) {
		view.preview = PreviewRestructuring(view.company);
		view.has_preview = true;
	}
	if (!show_preview) view.has_preview = false;
	if (view.has_preview && !view.preview.claims.empty()) AddRestructuringPreview(panel, view);

	if (s.rung == InsolvencyRung::Solvent || s.rung == InsolvencyRung::Arrears) {
		view.file_refusal = s.file_refusal == InsolvencyRefusal::None ? std::string{} : GetInsolvencyRefusalReason(s.file_refusal);
		panel.AddText(view.file_refusal.empty() ? GetString(STR_BANKING_DISTRESS_FILE_OK) : GetString(STR_BANKING_DISTRESS_FILE_REFUSED, view.file_refusal), view.file_refusal.empty() ? TC_BLACK : TC_ORANGE);
	} else {
		view.file_refusal = GetInsolvencyRefusalReason(s.file_refusal == InsolvencyRefusal::None ? InsolvencyRefusal::InProceedings : s.file_refusal);
	}
	if (s.rung == InsolvencyRung::Probation) AddProbation(panel, s);
	AddRestructuredLoans(panel, view);
	if (view.restructured_loan != 0) {
		const RestructuredRepaymentRange range = GetRestructuredRepaymentRange(view.company, view.restructured_loan);
		if (range.IsEmpty()) view.repay_refusal = GetDebtRefusalReason(range.refusal);
	}
	if (!s.may_restructure && s.restructure_again != TimerGameEconomy::Date{} && s.rung != InsolvencyRung::Liquidation) {
		panel.AddText(GetString(STR_BANKING_DISTRESS_RESTRUCTURE_AGAIN, GetCorporateDateString(s.restructure_again)), TC_BLACK, FS_SMALL);
	}
}
