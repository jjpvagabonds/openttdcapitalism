/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file insolvency_func.h Queries of the insolvency ladder, for the GUI, the finance directors and the
 * other systems.
 *
 * Where a company stands (GetInsolvencyStatus()): its rung, the deadline of the current step, what
 * happens then, what it must pay to get off, whether it may file, the restrictions in force and when
 * they end. What a restructuring would do (PreviewRestructuring()): every claim's fate, the founder's
 * share before and after, who ends up with control, the new loan and its schedule. For outsiders: the
 * companies for sale (GetCompaniesForSale()); their assets at auction are the debt market's
 * (GetAuctions()). QuoteInsolvencyAction() runs exactly the checks of #CMD_INSOLVENCY.
 *
 * While banking is off (or the corporate layer) there is no ladder: upstream's bankruptcy works as in
 * stock OpenTTD, every company is "solvent" here and every action is refused.
 */

#ifndef INSOLVENCY_FUNC_H
#define INSOLVENCY_FUNC_H

#include "insolvency_type.h"
#include "restructured_loan_type.h"
#include "stock_func.h"

bool IsInsolvencyLadderActive();

/** Where a company stands on the insolvency ladder. */
struct InsolvencyStatus {
	bool active = false; ///< Whether the ladder exists (banking is on); nothing else is filled in otherwise.
	InsolvencyRung rung = InsolvencyRung::Solvent; ///< The rung.
	InsolvencyStage stage = InsolvencyStage::None; ///< The court's stage.
	LiquidationPhase phase = LiquidationPhase::Sale; ///< The phase of a liquidation.
	bool voluntary = false; ///< Whether the company filed itself (restructuring).
	Money arrears = 0; ///< What is overdue, to every creditor: paying it gets the company off the arrears rung.
	uint8_t arrears_months = 0; ///< Whole months the arrears have lasted.
	TimerGameEconomy::Date deadline{}; ///< When the current step ends: the default (arrears), the settlement, the end of the probation, the end of a liquidation's phase.
	uint8_t months_to_deadline = 0; ///< Months from now to the deadline.
	InsolvencyRung next = InsolvencyRung::Solvent; ///< What happens at the deadline if nothing changes.
	bool may_restructure = false; ///< Whether a restructuring is possible (once per decade).
	TimerGameEconomy::Date restructure_again{}; ///< When a restructuring becomes possible again; zero when it is now.
	InsolvencyRefusal file_refusal = InsolvencyRefusal::None; ///< Why the company may not file now; InsolvencyRefusal::None when it may.
	Money due_soon = 0; ///< What falls due within #INSOLVENCY_DISTRESS_HORIZON_MONTHS.
	bool in_distress = false; ///< In arrears, or owing more within #INSOLVENCY_DISTRESS_HORIZON_MONTHS than its cash and the Crown Savings Bank's headroom cover.
	CourtRestriction court = CourtRestriction::None; ///< The court order in force.
	bool dividends_barred = false; ///< No dividends (arrears, probation, proceedings).
	bool buybacks_barred = false; ///< No buybacks (probation, proceedings).
	bool mergers_barred = false; ///< No mergers or purchases of companies (probation, proceedings, arrears).
	bool borrowing_barred = false; ///< No new unsecured borrowing (probation: the Crown's working line only; proceedings: nothing).
	bool trading_suspended = false; ///< Its shares are not traded (proceedings).
	CreditGrade grade_ceiling = CreditGrade::End; ///< The best grade the court allows; CreditGrade::End for none.
	CreditGrade next_grade_ceiling = CreditGrade::End; ///< Probation: the better ceiling a clean record earns next; CreditGrade::End when none is left.
	TimerGameEconomy::Date grade_ceiling_rises{}; ///< Probation: when the ceiling rises to #next_grade_ceiling if the record stays clean.
	TimerGameEconomy::Date restrictions_until{}; ///< When the court's restrictions end (the probation's end); zero while they last until the court decides.
	Money sale_price = 0; ///< Liquidation: what a buyer pays for the whole company.
	Money clawed_back = 0; ///< What the court took back from the founder's fortune.
	Money restructured_debt = 0; ///< What the company owes on restructured loans.
};

InsolvencyStatus GetInsolvencyStatus(CompanyID company, StockQueryBasis basis = StockQueryBasis::LastValuation);

/** One claim of a restructuring preview, with the creditor named. */
struct RestructuringClaimPreview {
	DebtRef debt{}; ///< The debt.
	Creditor creditor{}; ///< Who is owed.
	DebtSeniority seniority = DebtSeniority::Senior; ///< Its rank.
	RestructuringClaimOutcome outcome{}; ///< What the settlement does to it.
};

/** What a restructuring would do, for a filing's preview and for a company in proceedings. */
struct RestructuringPreview {
	InsolvencyRefusal refusal = InsolvencyRefusal::None; ///< Why the company may not file now (when not in proceedings).
	TimerGameEconomy::Date settlement{}; ///< The day of the settlement.
	std::vector<RestructuringClaimPreview> claims{}; ///< Every claim and its fate.
	RestructuringPlan plan{}; ///< The totals, the shares and the stakes.
	Money clawback = 0; ///< What the court would take back from the founder's fortune.
	Money collateral_proceeds = 0; ///< What the collateral still pledged is expected to bring at its auctions' reserve.
	BasisPoints rate{0}; ///< The restructured loan's rate after the holiday.
	TimerGameEconomy::Date first_payment{}; ///< The first installment.
	TimerGameEconomy::Date maturity{}; ///< The last installment.
	TimerGameEconomy::Date probation_until{}; ///< The end of the probation.
	std::vector<std::pair<CompanyID, BasisPoints>> stakes_after{}; ///< Every company's stake afterwards that changes or is a creditor's.
	CompanyID controller_after = CompanyID::Invalid(); ///< A company that would hold more than half afterwards, if any.
};

RestructuringPreview PreviewRestructuring(CompanyID company);

/** A company in liquidation, as a possible buyer sees it. */
struct CompanyForSale {
	CompanyID company = CompanyID::Invalid(); ///< The company.
	Money price = 0; ///< What a buyer pays (to the estate).
	TimerGameEconomy::Date until{}; ///< The end of the sale.
	bool asked = false; ///< Whether the viewer has been asked (upstream's sale asks the companies in turn): only then may it buy.
	StringID refusal = INVALID_STRING_ID; ///< Why the viewer may not buy now, if it may not; INVALID_STRING_ID when it may.
};

std::vector<CompanyForSale> GetCompaniesForSale(CompanyID viewer);

/** What a buyer of a company in liquidation pays and takes over, for the buyer's window. */
struct CompanySaleTerms {
	Money price = 0; ///< What a buyer pays: fixed when the liquidation opened.
	TimerGameEconomy::Date until{}; ///< The end of the sale.
	GoingConcernValue value{}; ///< What its business is worth now, part by part.
	Money price_now = 0; ///< What the court would ask for it now (the value less the discount of a forced sale).
	uint vehicles = 0; ///< How many vehicles it runs.
	Money cash = 0; ///< Its cash: it stays with the estate.
	Money debts = 0; ///< Its debts: the price pays them, the buyer takes none.
	CreditGrade grade = CreditGrade::End; ///< Its credit grade.
};

CompanySaleTerms GetCompanySaleTerms(CompanyID company);

/** A restructured loan, for its debtor's and its creditors' windows. */
struct RestructuredLoanInfo {
	RestructuredLoan loan{}; ///< The loan.
	Money owed = 0; ///< What is owed on it.
	Money owed_to_viewer = 0; ///< The viewer's shares of it.
	TimerGameEconomy::Date next_payment{}; ///< The next installment.
	Money next_installment = 0; ///< What the next installment will be (overdue amounts included).
};

std::vector<RestructuredLoanInfo> GetRestructuredLoans(CompanyID company);

/** The amounts an early repayment of a restructured loan accepts now; empty (min > max) when none is possible. */
struct RestructuredRepaymentRange {
	Money min = 1; ///< Smallest accepted amount.
	Money max = 0; ///< Largest accepted amount: what is owed, or the cash.
	DebtRefusal refusal = DebtRefusal::None; ///< Why no amount is possible; DebtRefusal::None while the range is not empty.

	/**
	 * Check whether no amount is possible.
	 * @return True when the range is empty.
	 */
	constexpr bool IsEmpty() const { return this->min > this->max; }
};

/** What an early repayment of a restructured loan would leave behind. */
struct RestructuredRepaymentPreview {
	RestructuredLoanQuote quote{}; ///< The terms; nothing below is filled in for a refused repayment.
	Money owed_after = 0; ///< What is owed on the loan afterwards.
	Money next_installment_after = 0; ///< The next installment afterwards (overdue amounts included).
	Money total_debt_after = 0; ///< The company's total debt afterwards.
	Money arrears_after = 0; ///< The company's arrears afterwards.
};

RestructuredRepaymentRange GetRestructuredRepaymentRange(CompanyID company, uint32_t loan);
RestructuredRepaymentPreview PreviewRestructuredRepayment(CompanyID company, uint32_t loan, Money amount);

/** The terms of an action before the court as #CMD_INSOLVENCY would execute it now. */
struct InsolvencyActionQuote {
	InsolvencyRefusal refusal = InsolvencyRefusal::None; ///< Why it is refused; InsolvencyRefusal::Repayment for a refused repayment.
	RestructuredLoanQuote repayment{}; ///< A repayment's quote.

	/**
	 * Check whether the action is allowed.
	 * @return True when nothing refuses it.
	 */
	constexpr bool IsAllowed() const { return this->refusal == InsolvencyRefusal::None; }
};

InsolvencyActionQuote QuoteInsolvencyAction(CompanyID company, InsolvencyAction action, uint32_t subject, Money amount);

StringID GetInsolvencyRefusalMessage(InsolvencyRefusal refusal);
std::string GetInsolvencyRefusalReason(InsolvencyRefusal refusal);
std::string_view GetInsolvencyRefusalName(InsolvencyRefusal refusal);
std::string_view GetInsolvencyRungName(InsolvencyRung rung);

/* For the other systems of the corporate layer. */
bool IsCompanyInLiquidation(CompanyID company);
void RecordFounderDividend(CompanyID company, Money amount);
StringID GetCompanyPurchaseRefusal(CompanyID buyer);
Money GetCompanyPurchasePrice(CompanyID company, CompanyID buyer);
StringID GetGiveMoneyRefusal(CompanyID company, Money amount);
void AdviseInsolvencyArrears(CompanyID company);
void SellHoldingsBeforeDefault(CompanyID company);

#endif /* INSOLVENCY_FUNC_H */
