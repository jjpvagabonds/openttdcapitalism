/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file insolvency_order_gui.cpp The orders before the court in the order dialog (corporate_order_gui.h):
 * file for restructuring, confirmed against the court's preview (PreviewRestructuring(), which a filing
 * settles exactly), and repay the restructured loan early (GetRestructuredRepaymentRange(),
 * PreviewRestructuredRepayment()). Both post #CMD_INSOLVENCY.
 */

#include "../stdafx.h"
#include "bank_func.h"
#include "credit_func.h"
#include "banking_gui.h"
#include "corporate_order_gui.h"
#include "debt_func.h"
#include "insolvency_cmd.h"
#include "insolvency_func.h"

#include "../command_func.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../strings_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/** A filing for restructuring by the local company, confirmed against the court's preview. */
class FilingCorporateOrder : public CorporateOrder {
	CompanyID company; ///< The company: the local company when the dialog opened.
	std::optional<CorporateOrderQuote> last{}; ///< The last quote; the preview walks the vehicles, so a mere day keeps it.

public:
	/**
	 * Create the order.
	 * @param company The company.
	 */
	explicit FilingCorporateOrder(CompanyID company) : company(company) {}

	std::string GetCaption() const override { return GetString(STR_BANKING_ORDER_FILE_CAPTION); }
	std::string GetDescription() const override { return GetString(STR_BANKING_ORDER_FILE_DESCRIPTION, INSOLVENCY_PROBATION_MONTHS / 12); }
	std::string GetConfirmLabel() const override { return GetString(STR_BANKING_ORDER_FILE_CONFIRM); }
	CorporateAmountKind GetAmountKind() const override { return CorporateAmountKind::None; }
	CorporateOrderRange GetRange() const override { return {0, 0}; }

	CorporateOrderQuote Quote([[maybe_unused]] int64_t amount, int invalidation) override
	{
		if (invalidation == CI_DAY && this->last.has_value()) return *this->last;
		const RestructuringPreview preview = PreviewRestructuring(this->company);
		const RestructuringPlan &plan = preview.plan;
		CorporateOrderQuote quote;
		quote.allowed = preview.refusal == InsolvencyRefusal::None;
		auto add = [&quote](StringID label, std::string value, TextColour colour = TC_WHITE) {
			quote.terms.push_back({GetString(label), std::move(value), colour});
		};
		const BasisPoints control = GetStockStakeThreshold(StakeLevel::Control);
		add(STR_BANKING_TERM_OWED_CREDITORS, GetCorporateMoneyString(plan.owed));
		add(STR_BANKING_TERM_SWEPT, GetCorporateMoneyString(plan.swept));
		add(STR_BANKING_TERM_TERMED, GetString(STR_BANKING_LOAN_VALUE, plan.termed, GetCorporatePercentString(preview.rate)));
		if (plan.installments > 0) {
			add(STR_BANKING_TERM_INSTALLMENTS, GetString(STR_BANKING_INSTALLMENTS_VALUE, plan.installments, plan.first_installment, GetCorporateDateString(preview.first_payment), GetCorporateDateString(preview.maturity)));
		}
		add(STR_BANKING_TERM_CONVERTED, GetString(STR_BANKING_SHARES_VALUE, plan.converted, plan.new_shares.base()));
		add(STR_BANKING_TERM_WRITTEN_OFF, GetCorporateMoneyString(plan.written_off), plan.written_off > 0 ? TC_ORANGE : TC_WHITE);
		const bool loses_control = plan.founder_stake_before > control && plan.founder_stake_after <= control;
		add(STR_BANKING_TERM_FOUNDER_SHARE, GetChangeText(GetCorporatePercentString(plan.founder_stake_before), GetCorporatePercentString(plan.founder_stake_after)), loses_control ? TC_ORANGE : TC_WHITE);
		add(STR_BANKING_TERM_EQUITY, GetChangeText(GetCorporateMoneyString(plan.equity_before), GetCorporateMoneyString(plan.equity_after)));
		std::string controller;
		if (plan.founder_stake_after > control) {
			controller = GetString(STR_BANKING_CONTROL_FOUNDER);
		} else if (Company::IsValidID(preview.controller_after)) {
			controller = GetString(STR_BANKING_CONTROL_COMPANY, preview.controller_after);
		} else {
			controller = GetString(STR_BANKING_CONTROL_NOBODY);
		}
		add(STR_BANKING_TERM_CONTROL, controller, loses_control ? TC_ORANGE : TC_WHITE);
		if (preview.clawback > 0) add(STR_BANKING_TERM_CLAWBACK, GetCorporateMoneyString(preview.clawback), TC_ORANGE);
		add(STR_BANKING_TERM_PROBATION, GetCorporateDateString(preview.probation_until));

		if (!quote.allowed) {
			quote.verdict = GetString(STR_CORPORATE_ORDER_VERDICT_REFUSED, GetInsolvencyRefusalReason(preview.refusal));
			quote.verdict_colour = TC_RED;
		} else if (loses_control) {
			quote.verdict = GetString(STR_BANKING_ORDER_VERDICT_FILE_CONTROL, GetCorporatePercentString(plan.founder_stake_after));
			quote.verdict_colour = TC_ORANGE;
		} else {
			quote.verdict = GetString(STR_BANKING_ORDER_VERDICT_FILE, GetCorporateDateString(preview.probation_until));
			quote.verdict_colour = TC_ORANGE;
		}
		this->last = quote;
		return quote;
	}

	bool Post([[maybe_unused]] int64_t amount) const override
	{
		return Command<CMD_INSOLVENCY>::Post(STR_ERROR_INSOLVENCY_ACTION_FAILED, InsolvencyAction::File, 0, Money{0});
	}

	bool IsStillValid() const override
	{
		return this->company == _local_company && Company::IsValidID(this->company) && IsInsolvencyLadderActive();
	}
};

/** An early repayment of a restructured loan by the local company. */
class RestructuredRepaymentCorporateOrder : public CorporateOrder {
	CompanyID company; ///< The debtor: the local company when the dialog opened.
	uint32_t loan; ///< The loan.

public:
	/**
	 * Create the order.
	 * @param company The debtor.
	 * @param loan The loan.
	 */
	RestructuredRepaymentCorporateOrder(CompanyID company, uint32_t loan) : company(company), loan(loan) {}

	std::string GetCaption() const override { return GetString(STR_BANKING_ORDER_REPAY_RESTRUCTURED_CAPTION); }
	std::string GetDescription() const override { return GetString(STR_BANKING_ORDER_REPAY_RESTRUCTURED_DESCRIPTION); }
	std::string GetConfirmLabel() const override { return GetString(STR_BANKING_ORDER_REPAY_CONFIRM); }
	CorporateAmountKind GetAmountKind() const override { return CorporateAmountKind::Money; }
	std::string GetAmountLabel() const override { return GetString(STR_BANKING_ORDER_AMOUNT); }

	CorporateOrderRange GetRange() const override
	{
		const RestructuredRepaymentRange range = GetRestructuredRepaymentRange(this->company, this->loan);
		CorporateOrderRange result{range.min.base(), range.max.base()};
		if (range.IsEmpty()) result.refusal = GetDebtRefusalReason(range.refusal);
		return result;
	}

	CorporateOrderQuote Quote(int64_t amount, [[maybe_unused]] int invalidation) override
	{
		const RestructuredRepaymentPreview preview = PreviewRestructuredRepayment(this->company, this->loan, Money{amount});
		const RestructuredLoanQuote &q = preview.quote;
		CorporateOrderQuote quote;
		quote.allowed = q.IsAllowed();
		const std::string na = GetCorporateNotApplicableString();
		auto add = [&quote](StringID label, std::string value, TextColour colour = TC_WHITE) {
			quote.terms.push_back({GetString(label), std::move(value), colour});
		};
		Money installment = 0;
		for (const RestructuredLoanInfo &info : GetRestructuredLoans(this->company)) {
			if (info.loan.id == this->loan) installment = info.next_installment;
		}
		const BalanceSheetSummary summary = GetBalanceSheetSummary(GetCompanyBalanceSheet(this->company, StockQueryBasis::LastValuation));
		const bool priced = quote.allowed || q.refusal == DebtRefusal::NotEnoughCash;
		add(STR_BANKING_TERM_AMOUNT_REPAID, priced ? GetCorporateMoneyString(q.amount) : na);
		add(STR_BANKING_TERM_OWED_NOW, priced ? GetCorporateMoneyString(q.owed) : na);
		add(STR_BANKING_TERM_OWED_AFTER, quote.allowed ? GetCorporateMoneyString(preview.owed_after) : na);
		add(STR_BANKING_TERM_NEXT_INSTALLMENT, quote.allowed ? GetChangeText(GetCorporateMoneyString(installment), GetCorporateMoneyString(preview.next_installment_after)) : na);
		add(STR_BANKING_TERM_TOTAL_DEBT, quote.allowed ? GetChangeText(GetCorporateMoneyString(summary.total_debt), GetCorporateMoneyString(preview.total_debt_after)) : na);
		if (quote.allowed && preview.arrears_after > 0) add(STR_BANKING_TERM_ARREARS, GetCorporateMoneyString(preview.arrears_after), TC_RED);

		quote.verdict_colour = TC_RED;
		if (q.refusal == DebtRefusal::NotEnoughCash) {
			quote.verdict = GetString(STR_BANKING_ORDER_VERDICT_CASH, -q.cash);
		} else if (!quote.allowed) {
			quote.verdict = GetString(STR_CORPORATE_ORDER_VERDICT_REFUSED, GetDebtRefusalReason(q.refusal));
		} else {
			quote.verdict = GetString(STR_BANKING_ORDER_VERDICT_REPAY);
			quote.verdict_colour = TC_BLACK;
		}
		return quote;
	}

	bool Post(int64_t amount) const override
	{
		return Command<CMD_INSOLVENCY>::Post(STR_ERROR_INSOLVENCY_ACTION_FAILED, InsolvencyAction::RepayRestructured, this->loan, Money{amount});
	}

	bool IsStillValid() const override
	{
		return this->company == _local_company && Company::IsValidID(this->company) && IsInsolvencyLadderActive();
	}
};

/**
 * Open the order dialog for an action of the local company before the court.
 * @param parent The window it is opened from; the dialog closes with it.
 * @param company The company; must be the local company.
 * @param action File, or repay a restructured loan.
 * @param subject The restructured loan (repayment).
 */
void ShowInsolvencyOrderWindow(Window *parent, CompanyID company, InsolvencyAction action, uint32_t subject)
{
	if (company != _local_company || !Company::IsValidID(company)) return;
	switch (action) {
		case InsolvencyAction::File: ShowCorporateOrderWindow(parent, std::make_unique<FilingCorporateOrder>(company)); break;
		case InsolvencyAction::RepayRestructured: ShowCorporateOrderWindow(parent, std::make_unique<RestructuredRepaymentCorporateOrder>(company, subject)); break;
		default: break;
	}
}
