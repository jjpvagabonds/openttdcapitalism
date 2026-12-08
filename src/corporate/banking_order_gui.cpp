/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file banking_order_gui.cpp The orders of the banks and of bonds in the order dialog
 * (corporate_order_gui.h): draw on and repay a bank, issue and redeem a bond.
 *
 * The range comes from GetBankActionRange() and GetBondTermsOnOffer(), the terms and consequences from
 * PreviewBankAction() and PreviewBondAction(), priced on the company's last valuation. The Crown Savings
 * Bank's loan is upstream's loan: its orders post upstream's loan commands (#CMD_INCREASE_LOAN,
 * #CMD_DECREASE_LOAN), whose rules the bank's quote applies, so this dialog and the finance window's
 * buttons are one and the same loan; the other banks' orders post #CMD_BANK_FACILITY, bonds #CMD_BOND.
 */

#include "../stdafx.h"
#include "bank_calc.h"
#include "bank_cmd.h"
#include "bank_func.h"
#include "banking_gui.h"
#include "corporate_order_gui.h"
#include "credit_calc.h"
#include "credit_func.h"
#include "debt_cmd.h"
#include "debt_func.h"

#include "../command_func.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../economy_type.h"
#include "../misc_cmd.h"
#include "../strings_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Format a grade with the score of its review, e.g. "BBB (score 612)".
 * @param grade The grade.
 * @param score The score.
 * @return The text.
 */
static std::string GetGradeScoreText(CreditGrade grade, int score)
{
	return GetString(STR_BANKING_GRADE_SCORE, GetCorporateGradeString(grade), score);
}

/**
 * Get the verdict of an allowed borrowing or repayment that changes the rating: a call it provokes, or a downgrade.
 * @param company The company.
 * @param grade_after The grade afterwards.
 * @param loan_called Whether a bank would call its loan.
 * @param quote The quote to fill in.
 * @return True when a warning was given.
 */
static bool GetRatingWarning(CompanyID company, CreditGrade grade_after, bool loan_called, CorporateOrderQuote &quote)
{
	if (loan_called) {
		/* Only a bank with covenants calls; Meridian Capital is the one. */
		Lender caller = Lender::MeridianCapital;
		for (Lender lender = Lender::CrownSavings; lender != Lender::End; lender = static_cast<Lender>(to_underlying(lender) + 1)) {
			if (GetBankFacilityTerms(company, lender, StockQueryBasis::LastValuation).covenants.applies) caller = lender;
		}
		quote.verdict = GetString(STR_BANKING_ORDER_VERDICT_CALL, GetLenderNameString(caller), GetCorporateGradeString(grade_after), GetLenderProfile(caller).call_notice_months);
		quote.verdict_colour = TC_ORANGE;
		return true;
	}
	if (IsValidCreditGrade(grade_after) && !IsCreditGradeAtLeast(grade_after, GetCompanyCreditGrade(company))) {
		quote.verdict = GetString(STR_BANKING_ORDER_VERDICT_DOWNGRADE, GetCorporateGradeString(grade_after), GetCorporatePercentString(GetCreditSpread(grade_after)));
		quote.verdict_colour = TC_ORANGE;
		return true;
	}
	return false;
}

/** A draw on or a repayment of a bank, placed by the local company. */
class BankCorporateOrder : public CorporateOrder {
	CompanyID company; ///< The company: the local company when the dialog opened.
	Lender lender; ///< The bank.
	BankAction action; ///< Draw or repay.

	/**
	 * Check whether this is the Crown Savings Bank, upstream's loan.
	 * @return True for the Crown.
	 */
	bool IsCrown() const { return GetLenderProfile(this->lender).basis == LenderLimitBasis::UpstreamMaxLoan; }

	/**
	 * Check whether this is a draw.
	 * @return True for a draw, false for a repayment.
	 */
	bool IsDraw() const { return this->action == BankAction::Draw; }

public:
	/**
	 * Create the order.
	 * @param company The company.
	 * @param lender The bank.
	 * @param action Draw or repay.
	 */
	BankCorporateOrder(CompanyID company, Lender lender, BankAction action) : company(company), lender(lender), action(action) {}

	std::string GetCaption() const override { return GetString(this->IsDraw() ? STR_BANKING_ORDER_DRAW_CAPTION : STR_BANKING_ORDER_REPAY_CAPTION, GetLenderNameString(this->lender)); }
	std::string GetConfirmLabel() const override { return GetString(this->IsDraw() ? STR_BANKING_ORDER_DRAW_CONFIRM : STR_BANKING_ORDER_REPAY_CONFIRM); }
	CorporateAmountKind GetAmountKind() const override { return CorporateAmountKind::Money; }
	std::string GetAmountLabel() const override { return GetString(STR_BANKING_ORDER_AMOUNT); }

	std::string GetDescription() const override
	{
		std::string text = GetString(this->IsDraw() ? STR_BANKING_ORDER_DRAW_DESCRIPTION : STR_BANKING_ORDER_REPAY_DESCRIPTION, GetLenderCharacter(this->lender));
		if (this->IsCrown()) text = GetString(STR_BANKING_JOIN, text, GetString(STR_BANKING_ORDER_CROWN_NOTE, LOAN_INTERVAL));
		return text;
	}

	CorporateOrderRange GetRange() const override
	{
		const BankRange range = GetBankActionRange(this->company, this->lender, this->action, StockQueryBasis::LastValuation);
		CorporateOrderRange result{range.min.base(), range.max.base()};
		/* The smallest amount is one step: the Crown's loan step, otherwise a pound. */
		result.step = std::max<int64_t>(range.min.base(), 1);
		if (range.IsEmpty()) result.refusal = GetBankRefusalReason(range.refusal, this->lender);
		return result;
	}

	CorporateOrderQuote Quote(int64_t amount, [[maybe_unused]] int invalidation) override
	{
		const BankPreview preview = PreviewBankAction(this->company, this->lender, this->action, Money{amount}, StockQueryBasis::LastValuation);
		const BankQuote &q = preview.quote;
		CorporateOrderQuote quote;
		quote.allowed = q.IsAllowed();
		const bool priced = quote.allowed || q.refusal == BankRefusal::NotEnoughCash;
		const std::string na = GetCorporateNotApplicableString();
		auto add = [&quote](StringID label, std::string value, TextColour colour = TC_WHITE) {
			quote.terms.push_back({GetString(label), std::move(value), colour});
		};
		auto money = [&](Money value) { return quote.allowed ? GetCorporateMoneyString(value) : na; };

		const CreditGrade grade = GetCompanyCreditGrade(this->company);
		const CreditRatingInfo rating = GetCreditRating(this->company, StockQueryBasis::LastValuation);
		const CompanyBalanceSheet sheet = GetCompanyBalanceSheet(this->company, StockQueryBasis::LastValuation);
		const BalanceSheetSummary summary = GetBalanceSheetSummary(sheet);
		if (this->IsDraw()) {
			add(STR_BANKING_TERM_AMOUNT_DRAWN, priced ? GetCorporateMoneyString(q.amount) : na);
			add(STR_BANKING_TERM_RATE, priced ? GetCorporatePercentString(q.rate) : na);
			add(STR_BANKING_TERM_OWED_AFTER, money(preview.drawn_after));
			add(STR_BANKING_TERM_AVAILABLE_AFTER, money(preview.available_after));
		} else {
			add(STR_BANKING_TERM_AMOUNT_REPAID, priced ? GetCorporateMoneyString(q.amount) : na);
			add(STR_BANKING_TERM_OVERDUE_PAID, priced ? GetCorporateMoneyString(q.arrears_paid) : na);
			add(STR_BANKING_TERM_INTEREST_SETTLED, priced ? GetCorporateMoneyString(q.interest) : na);
			add(STR_BANKING_TERM_CASH_PAID, priced ? GetCorporateMoneyString(-q.cash) : na);
			add(STR_BANKING_TERM_OWED_AFTER, money(preview.drawn_after));
		}
		add(STR_BANKING_TERM_TOTAL_DEBT, quote.allowed ? GetChangeText(GetCorporateMoneyString(summary.total_debt), GetCorporateMoneyString(preview.total_debt_after)) : na);
		add(STR_BANKING_TERM_MONTHLY_INTEREST, quote.allowed ? GetChangeText(GetCorporateMoneyString(GetCompanyMonthlyInterest(this->company)), GetCorporateMoneyString(preview.monthly_interest_after)) : na);
		const bool worse = quote.allowed && IsValidCreditGrade(preview.grade_after) && !IsCreditGradeAtLeast(preview.grade_after, grade);
		add(STR_BANKING_TERM_GRADE, quote.allowed ? GetChangeText(GetGradeScoreText(grade, rating.score), GetGradeScoreText(preview.grade_after, preview.score_after)) : na, worse ? TC_ORANGE : TC_WHITE);
		if (quote.allowed && (preview.arrears_after > 0 || summary.arrears > 0)) add(STR_BANKING_TERM_ARREARS, GetCorporateMoneyString(preview.arrears_after), preview.arrears_after > 0 ? TC_RED : TC_WHITE);
		/* The headroom every bank with covenants leaves afterwards: how far the company is from a call. */
		for (Lender bank = Lender::CrownSavings; bank != Lender::End; bank = static_cast<Lender>(to_underlying(bank) + 1)) {
			const BankCovenantStatus &c = preview.covenants_after[to_underlying(bank)];
			if (!quote.allowed || !c.applies) continue;
			const bool broken = c.grade_headroom < 0 || (c.max_leverage > 0 && c.debt_headroom <= 0);
			quote.terms.push_back({GetString(STR_BANKING_TERM_COVENANTS, GetLenderNameString(bank)),
					broken ? GetString(STR_BANKING_TERM_COVENANTS_BROKEN) : GetString(STR_BANKING_TERM_COVENANTS_VALUE, c.grade_headroom, c.debt_headroom), broken ? TC_RED : TC_WHITE});
		}

		quote.verdict_colour = TC_RED;
		if (q.refusal == BankRefusal::NotEnoughCash) {
			quote.verdict = GetString(STR_BANKING_ORDER_VERDICT_CASH, -q.cash);
			return quote;
		}
		if (!quote.allowed) {
			quote.verdict = GetString(STR_CORPORATE_ORDER_VERDICT_REFUSED, GetBankRefusalReason(q.refusal, this->lender));
			return quote;
		}
		quote.verdict_colour = TC_BLACK;
		if (GetRatingWarning(this->company, preview.grade_after, preview.loan_called, quote)) return quote;
		quote.verdict = GetString(this->IsDraw() ? STR_BANKING_ORDER_VERDICT_DRAW : STR_BANKING_ORDER_VERDICT_REPAY);
		return quote;
	}

	bool Post(int64_t amount) const override
	{
		if (this->IsCrown()) {
			/* The Crown's loan is upstream's loan: the finance window's commands, with the exact amount. */
			if (this->IsDraw()) return Command<CMD_INCREASE_LOAN>::Post(STR_ERROR_CAN_T_BORROW_ANY_MORE_MONEY, LoanCommand::Amount, Money{amount});
			return Command<CMD_DECREASE_LOAN>::Post(STR_ERROR_CAN_T_REPAY_LOAN, LoanCommand::Amount, Money{amount});
		}
		return Command<CMD_BANK_FACILITY>::Post(STR_ERROR_BANK_ACTION_FAILED, this->action, this->lender, Money{amount});
	}

	bool IsStillValid() const override
	{
		return this->company == _local_company && Company::IsValidID(this->company) && IsBankingEnabled();
	}
};

/** An issue or an early redemption of a bond, placed by the local company. */
class BondCorporateOrder : public CorporateOrder {
	CompanyID company; ///< The issuer: the local company when the dialog opened.
	BondAction action; ///< Issue or redeem.
	uint32_t subject; ///< The term in years (issue) or the bond (redemption).

	/**
	 * Check whether this is an issue.
	 * @return True for an issue, false for a redemption.
	 */
	bool IsIssue() const { return this->action == BondAction::Issue; }

	/**
	 * Get the offer of the order's term.
	 * @return The offer; its refusal says why there is none.
	 */
	BondTermOffer GetOffer() const
	{
		for (const BondTermOffer &offer : GetBondTermsOnOffer(this->company, StockQueryBasis::LastValuation)) {
			if (offer.term_years == this->subject) return offer;
		}
		BondTermOffer none;
		none.refusal = DebtRefusal::InvalidTerm;
		return none;
	}

	/**
	 * Get the bond the order redeems.
	 * @return The bond, if the company still owes it.
	 */
	std::optional<BondInfo> GetBond() const
	{
		for (const BondInfo &info : GetCompanyBonds(this->company)) {
			if (info.bond.id == this->subject) return info;
		}
		return std::nullopt;
	}

public:
	/**
	 * Create the order.
	 * @param company The issuer.
	 * @param action Issue or redeem.
	 * @param subject The term in years (issue) or the bond (redemption).
	 */
	BondCorporateOrder(CompanyID company, BondAction action, uint32_t subject) : company(company), action(action), subject(subject) {}

	std::string GetCaption() const override { return GetString(this->IsIssue() ? STR_BANKING_ORDER_ISSUE_CAPTION : STR_BANKING_ORDER_REDEEM_CAPTION, this->subject); }
	std::string GetConfirmLabel() const override { return GetString(this->IsIssue() ? STR_BANKING_ORDER_ISSUE_CONFIRM : STR_BANKING_ORDER_REDEEM_CONFIRM); }
	CorporateAmountKind GetAmountKind() const override { return this->IsIssue() ? CorporateAmountKind::Money : CorporateAmountKind::None; }
	std::string GetAmountLabel() const override { return GetString(STR_BANKING_ORDER_FACE_VALUE); }

	std::string GetDescription() const override
	{
		if (this->IsIssue()) return GetString(STR_BANKING_ORDER_ISSUE_DESCRIPTION, this->subject, GetCorporatePercentString(BOND_UNDERWRITING_FEE));
		const std::optional<BondInfo> bond = this->GetBond();
		return GetString(STR_BANKING_ORDER_REDEEM_DESCRIPTION, bond.has_value() ? GetCorporateDateString(bond->bond.maturity) : GetCorporateNotApplicableString());
	}

	CorporateOrderRange GetRange() const override
	{
		if (!this->IsIssue()) return {0, 0};
		const BondTermOffer offer = this->GetOffer();
		if (offer.refusal != DebtRefusal::None) {
			CorporateOrderRange none;
			none.refusal = GetDebtRefusalReason(offer.refusal);
			return none;
		}
		return {offer.min_face.base(), offer.max_face.base()};
	}

	CorporateOrderQuote Quote(int64_t amount, [[maybe_unused]] int invalidation) override
	{
		const BondPreview preview = PreviewBondAction(this->company, this->action, this->subject, Money{amount}, StockQueryBasis::LastValuation);
		const BondQuote &q = preview.quote;
		CorporateOrderQuote quote;
		quote.allowed = q.IsAllowed();
		const bool priced = quote.allowed || q.refusal == DebtRefusal::NotEnoughCash;
		const std::string na = GetCorporateNotApplicableString();
		auto add = [&quote](StringID label, std::string value, TextColour colour = TC_WHITE) {
			quote.terms.push_back({GetString(label), std::move(value), colour});
		};
		const CompanyBalanceSheet sheet = GetCompanyBalanceSheet(this->company, StockQueryBasis::LastValuation);
		const BalanceSheetSummary summary = GetBalanceSheetSummary(sheet);
		const CreditGrade grade = GetCompanyCreditGrade(this->company);
		const CreditRatingInfo rating = GetCreditRating(this->company, StockQueryBasis::LastValuation);

		if (this->IsIssue()) {
			add(STR_BANKING_ORDER_FACE_VALUE, priced ? GetCorporateMoneyString(q.face) : na);
			add(STR_BANKING_TERM_BASE_RATE, priced ? GetCorporatePercentString(q.coupon.base) : na);
			add(STR_BANKING_TERM_SPREAD, priced ? GetCorporatePercentString(q.coupon.spread) : na);
			add(STR_BANKING_TERM_TERM_PREMIUM, priced ? GetCorporatePercentString(q.coupon.term_premium) : na);
			add(STR_BANKING_TERM_COUPON, priced ? GetCorporatePercentString(q.coupon.total) : na);
			add(STR_BANKING_TERM_FEE, priced ? GetCorporateMoneyString(q.fee) : na);
			add(STR_BANKING_TERM_CASH_RECEIVED, priced ? GetCorporateMoneyString(q.cash) : na);
			add(STR_BANKING_TERM_FIRST_COUPON, priced ? GetString(STR_BANKING_DATED_AMOUNT, q.first_coupon_amount, GetCorporateDateString(q.first_coupon)) : na);
			add(STR_BANKING_TERM_MATURITY, priced ? GetString(STR_BANKING_DATED_AMOUNT, q.face, GetCorporateDateString(q.maturity)) : na);
		} else {
			add(STR_BANKING_ORDER_FACE_VALUE, priced ? GetCorporateMoneyString(q.face) : na);
			add(STR_BANKING_TERM_PREMIUM, priced ? GetCorporateMoneyString(q.premium) : na);
			add(STR_BANKING_TERM_ACCRUED, priced ? GetCorporateMoneyString(q.accrued) : na);
			add(STR_BANKING_TERM_OVERDUE_COUPONS, priced ? GetCorporateMoneyString(q.overdue) : na);
			add(STR_BANKING_TERM_PRICE, priced ? GetCorporateMoneyString(-q.cash) : na);
		}
		add(STR_BANKING_TERM_TOTAL_DEBT, quote.allowed ? GetChangeText(GetCorporateMoneyString(summary.total_debt), GetCorporateMoneyString(preview.total_debt_after)) : na);
		add(STR_BANKING_TERM_ANNUAL_INTEREST, quote.allowed ? GetChangeText(GetCorporateMoneyString(summary.annual_interest_cost), GetCorporateMoneyString(preview.annual_interest_after)) : na);
		const bool worse = quote.allowed && IsValidCreditGrade(preview.grade_after) && !IsCreditGradeAtLeast(preview.grade_after, grade);
		add(STR_BANKING_TERM_GRADE, quote.allowed ? GetChangeText(GetGradeScoreText(grade, rating.score), GetGradeScoreText(preview.grade_after, preview.score_after)) : na, worse ? TC_ORANGE : TC_WHITE);

		quote.verdict_colour = TC_RED;
		if (q.refusal == DebtRefusal::NotEnoughCash) {
			quote.verdict = GetString(STR_BANKING_ORDER_VERDICT_CASH, -q.cash);
			return quote;
		}
		if (!quote.allowed) {
			quote.verdict = GetString(STR_CORPORATE_ORDER_VERDICT_REFUSED, GetDebtRefusalReason(q.refusal));
			return quote;
		}
		quote.verdict_colour = TC_BLACK;
		if (GetRatingWarning(this->company, preview.grade_after, preview.loan_called, quote)) return quote;
		quote.verdict = this->IsIssue() ? GetString(STR_BANKING_ORDER_VERDICT_ISSUE, GetCorporateDateString(q.maturity), q.face) : GetString(STR_BANKING_ORDER_VERDICT_REDEEM);
		return quote;
	}

	bool Post(int64_t amount) const override
	{
		return Command<CMD_BOND>::Post(STR_ERROR_DEBT_ACTION_FAILED, this->action, this->subject, Money{this->IsIssue() ? amount : 0});
	}

	bool IsStillValid() const override
	{
		return this->company == _local_company && Company::IsValidID(this->company) && IsBankingEnabled() && (this->IsIssue() || this->GetBond().has_value());
	}
};

/**
 * Open the order dialog for a draw on or a repayment of a bank by the local company.
 * @param parent The window it is opened from; the dialog closes with it.
 * @param company The company; must be the local company.
 * @param lender The bank.
 * @param action Draw or repay.
 */
void ShowBankOrderWindow(Window *parent, CompanyID company, Lender lender, BankAction action)
{
	if (company != _local_company || !Company::IsValidID(company) || lender >= Lender::End || action >= BankAction::End) return;
	ShowCorporateOrderWindow(parent, std::make_unique<BankCorporateOrder>(company, lender, action));
}

/**
 * Open the order dialog for an issue or a redemption of a bond by the local company.
 * @param parent The window it is opened from; the dialog closes with it.
 * @param company The company; must be the local company.
 * @param action Issue or redeem.
 * @param subject The term in years (issue) or the bond (redemption).
 */
void ShowBondOrderWindow(Window *parent, CompanyID company, BondAction action, uint32_t subject)
{
	if (company != _local_company || !Company::IsValidID(company) || action >= BondAction::End) return;
	ShowCorporateOrderWindow(parent, std::make_unique<BondCorporateOrder>(company, action, subject));
}
