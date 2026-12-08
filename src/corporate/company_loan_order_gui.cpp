/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file company_loan_order_gui.cpp The orders of loans between companies in the order dialog
 * (corporate_order_gui.h): offer a company a loan or ask one for a loan (the principal, and as options the
 * counterparty, the rate within the allowed band, the term, the security and what happens to it on a
 * default), accept an offer addressed to the company, repay a loan early.
 *
 * The limits come from GetCompanyLoanTermsOnOffer() and GetCompanyLoanRepaymentRange(), the terms from
 * QuoteCompanyLoanAction() and PreviewCompanyLoanAction(), what the loan means from EvaluateCompanyLoan().
 */

#include "../stdafx.h"
#include "bank_func.h"
#include "company_loan_balance.h"
#include "corporate_order_gui.h"
#include "credit_calc.h"
#include "credit_func.h"
#include "debt_cmd.h"
#include "deal_gui.h"

#include "../command_func.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../strings_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/** The options of an offer or a request, in the order of its dropdowns. */
enum CompanyLoanOption : uint8_t {
	CLO_COUNTERPARTY, ///< The other company.
	CLO_RATE, ///< The rate: the base rate plus a margin.
	CLO_TERM, ///< The term.
	CLO_SECURITY, ///< The shares the borrower pledges, or none.
	CLO_KEEP, ///< On a default: auction the shares, or the lender keeps shares worth what is owed.
};

/** An offer of a loan to a company, or a request for one, placed by the local company. The amount is the principal. */
class CompanyLoanProposalOrder : public CorporateOrder {
	CompanyID company; ///< The proposer: the local company when the dialog opened.
	CompanyLoanAction action; ///< Offer (the proposer lends) or request (it borrows).
	CompanyID counterparty; ///< The other company.
	int rate_choice = 2; ///< The margin over the base rate, an index into #COMPANY_LOAN_USUAL_MARGINS.
	int term_choice = 2; ///< The term, an index into the usual terms.
	int security_choice = 0; ///< The security: 0 for none, else 1 + an index into the choices.
	bool keep = false; ///< Whether the lender keeps the collateral on a default.

	/**
	 * Check whether the proposer lends.
	 * @return True for an offer.
	 */
	bool IsOffer() const { return this->action == CompanyLoanAction::Offer; }

	/**
	 * Get the companies the proposer may deal with: every other company.
	 * @return The companies, in company order.
	 */
	std::vector<CompanyID> GetCounterparties() const
	{
		std::vector<CompanyID> list;
		for (const Company *c : Company::Iterate()) {
			if (c->index != this->company) list.push_back(c->index);
		}
		return list;
	}

	/**
	 * Get the limits of the loan with the counterparty chosen.
	 * @return The limits.
	 */
	CompanyLoanTermsOnOffer GetTermsOnOffer() const { return GetCompanyLoanTermsOnOffer(this->company, this->action, this->counterparty); }

	/**
	 * Make the terms of a principal with the choices made.
	 * @param offer The limits.
	 * @param principal The principal.
	 * @return The terms.
	 */
	CompanyLoanTerms MakeTerms(const CompanyLoanTermsOnOffer &offer, Money principal) const
	{
		CompanyLoanTerms terms;
		terms.principal = principal;
		terms.rate = offer.base_rate + COMPANY_LOAN_USUAL_MARGINS[std::clamp<int>(this->rate_choice, 0, static_cast<int>(COMPANY_LOAN_USUAL_MARGINS.size()) - 1)];
		terms.term_months = offer.terms.empty() ? 0 : offer.terms[std::clamp<int>(this->term_choice, 0, static_cast<int>(offer.terms.size()) - 1)];
		const int security = this->security_choice - 1;
		if (security >= 0 && security < static_cast<int>(offer.security.size())) {
			const LoanSecurityChoice &choice = offer.security[security];
			terms.security = {AssetKind::Shares, choice.issuer, choice.shares.base()};
			terms.keep_collateral = this->keep;
		}
		return terms;
	}

public:
	/**
	 * Create the order.
	 * @param company The proposer.
	 * @param action Offer or request.
	 * @param counterparty The other company; invalid for the first one.
	 */
	CompanyLoanProposalOrder(CompanyID company, CompanyLoanAction action, CompanyID counterparty) : company(company), action(action), counterparty(counterparty)
	{
		const std::vector<CompanyID> others = this->GetCounterparties();
		if (std::ranges::find(others, this->counterparty) == others.end()) this->counterparty = others.empty() ? CompanyID::Invalid() : others.front();
	}

	std::string GetCaption() const override { return GetString(this->IsOffer() ? STR_COMPANY_LOAN_ORDER_OFFER_CAPTION : STR_COMPANY_LOAN_ORDER_REQUEST_CAPTION); }
	std::string GetConfirmLabel() const override { return GetString(this->IsOffer() ? STR_COMPANY_LOAN_ORDER_OFFER_CONFIRM : STR_COMPANY_LOAN_ORDER_REQUEST_CONFIRM); }
	CorporateAmountKind GetAmountKind() const override { return CorporateAmountKind::Money; }
	std::string GetAmountLabel() const override { return GetString(STR_COMPANY_LOAN_ORDER_PRINCIPAL); }

	std::string GetDescription() const override
	{
		return GetString(this->IsOffer() ? STR_COMPANY_LOAN_ORDER_OFFER_DESCRIPTION : STR_COMPANY_LOAN_ORDER_REQUEST_DESCRIPTION, COMPANY_LOAN_OFFER_DAYS);
	}

	CorporateOrderRange GetRange() const override
	{
		const CompanyLoanTermsOnOffer offer = this->GetTermsOnOffer();
		CorporateOrderRange range{offer.min_principal.base(), offer.max_principal.base()};
		if (offer.refusal != DebtRefusal::None) {
			range = {1, 0};
			range.refusal = GetDebtRefusalReason(offer.refusal);
		} else if (range.IsEmpty()) {
			range.refusal = GetDebtRefusalReason(this->IsOffer() ? DebtRefusal::NotEnoughCash : DebtRefusal::BelowMinimum);
		}
		return range;
	}

	int64_t GetDefaultAmount(const CorporateOrderRange &range) const override
	{
		/* The smallest loan: the player names the sum; the middle of the range would lend half its cash. */
		return range.min;
	}

	std::vector<CorporateOrderOption> GetOptions() const override
	{
		std::vector<CorporateOrderOption> options(5);
		const CompanyLoanTermsOnOffer offer = this->GetTermsOnOffer();

		CorporateOrderOption &with = options[CLO_COUNTERPARTY];
		with.label = GetString(this->IsOffer() ? STR_COMPANY_LOAN_ORDER_BORROWER : STR_COMPANY_LOAN_ORDER_LENDER);
		with.tooltip = GetString(STR_COMPANY_LOAN_ORDER_COUNTERPARTY_TOOLTIP);
		const std::vector<CompanyID> others = this->GetCounterparties();
		for (size_t i = 0; i < others.size(); i++) {
			with.choices.push_back(GetString(STR_COMPANY_LOAN_ORDER_COUNTERPARTY_CHOICE, others[i], GetCorporateGradeString(GetCompanyCreditGrade(others[i]))));
			if (others[i] == this->counterparty) with.selected = static_cast<int>(i);
		}
		if (with.choices.empty()) with.choices.push_back(GetString(STR_COMPANY_LOANS_NO_OTHER_COMPANY));

		CorporateOrderOption &rate = options[CLO_RATE];
		rate.label = GetString(STR_COMPANY_LOAN_ORDER_RATE);
		rate.tooltip = GetString(STR_COMPANY_LOAN_ORDER_RATE_TOOLTIP, GetCorporatePercentString(offer.base_rate), GetCorporatePercentString(offer.max_rate));
		for (BasisPoints margin : COMPANY_LOAN_USUAL_MARGINS) rate.choices.push_back(GetString(STR_COMPANY_LOAN_ORDER_RATE_CHOICE, GetCorporatePercentString(offer.base_rate + margin), GetCorporateChangeString(margin)));
		rate.selected = this->rate_choice;

		CorporateOrderOption &term = options[CLO_TERM];
		term.label = GetString(STR_COMPANY_LOAN_ORDER_TERM);
		term.tooltip = GetString(STR_COMPANY_LOAN_ORDER_TERM_TOOLTIP);
		for (uint16_t months : offer.terms) term.choices.push_back(GetCorporateMonthsString(months));
		if (term.choices.empty()) term.choices.push_back(GetCorporateNotApplicableString());
		term.selected = this->term_choice;

		CorporateOrderOption &security = options[CLO_SECURITY];
		security.label = GetString(STR_COMPANY_LOAN_ORDER_SECURITY);
		security.tooltip = GetString(this->IsOffer() ? STR_COMPANY_LOAN_ORDER_SECURITY_OFFER_TOOLTIP : STR_COMPANY_LOAN_ORDER_SECURITY_REQUEST_TOOLTIP);
		security.choices.push_back(GetString(STR_COMPANY_LOAN_ORDER_SECURITY_NONE));
		for (const LoanSecurityChoice &choice : offer.security) {
			security.choices.push_back(GetString(STR_COMPANY_LOAN_ORDER_SECURITY_CHOICE, choice.shares.base(), GetCorporateCompanyName(choice.issuer), choice.value, GetCorporatePercentString(choice.stake)));
		}
		security.selected = std::min<int>(this->security_choice, static_cast<int>(security.choices.size()) - 1);

		CorporateOrderOption &keep = options[CLO_KEEP];
		keep.label = GetString(STR_COMPANY_LOAN_ORDER_DEFAULT);
		keep.tooltip = GetString(STR_COMPANY_LOAN_ORDER_DEFAULT_TOOLTIP);
		keep.choices = {GetString(STR_COMPANY_LOAN_ORDER_DEFAULT_AUCTION), GetString(STR_COMPANY_LOAN_ORDER_DEFAULT_KEEP)};
		keep.selected = this->keep ? 1 : 0;
		return options;
	}

	void SelectOption(size_t option, int choice) override
	{
		switch (option) {
			case CLO_COUNTERPARTY: {
				const std::vector<CompanyID> others = this->GetCounterparties();
				if (choice >= 0 && choice < static_cast<int>(others.size())) this->counterparty = others[choice];
				/* Another borrower holds other shares. */
				if (this->IsOffer()) this->security_choice = 0;
				break;
			}
			case CLO_RATE: this->rate_choice = choice; break;
			case CLO_TERM: this->term_choice = choice; break;
			case CLO_SECURITY: this->security_choice = choice; break;
			case CLO_KEEP: this->keep = choice == 1; break;
			default: break;
		}
	}

	CorporateOrderQuote Quote(int64_t amount, [[maybe_unused]] int invalidation) override
	{
		const CompanyLoanTermsOnOffer offer = this->GetTermsOnOffer();
		const CompanyLoanTerms terms = this->MakeTerms(offer, Money{amount});
		const CompanyLoanQuote q = QuoteCompanyLoanAction(this->company, this->action, this->counterparty, 0, terms, StockQueryBasis::LastValuation);
		CorporateOrderQuote quote;
		quote.allowed = q.IsAllowed();
		const std::string na = GetCorporateNotApplicableString();
		auto add = [&quote](StringID label, std::string value, TextColour colour = TC_WHITE) { quote.terms.push_back({GetString(label), std::move(value), colour}); };
		const CompanyID lender = this->IsOffer() ? this->company : this->counterparty;
		const CompanyID borrower = this->IsOffer() ? this->counterparty : this->company;
		add(STR_COMPANY_LOAN_TERM_RATE, GetString(STR_COMPANY_LOAN_TERM_RATE_VALUE, GetCorporatePercentString(terms.rate), GetCorporatePercentString(offer.base_rate)));
		add(STR_COMPANY_LOAN_TERM_MATURITY, q.maturity > 0 ? GetString(STR_BANKING_DATED_AMOUNT, terms.principal, GetCorporateDateString(q.maturity)) : na);
		if (Company::IsValidID(this->counterparty) && offer.refusal == DebtRefusal::None) AddCompanyLoanEvaluation(quote.terms, this->company, lender, borrower, terms);
		add(STR_COMPANY_LOAN_TERM_LAPSES, offer.refusal == DebtRefusal::None ? GetCorporateDateString(offer.expires) : na);

		if (!quote.allowed) {
			quote.verdict = GetString(STR_CORPORATE_ORDER_VERDICT_REFUSED, GetDebtRefusalReason(q.refusal));
			quote.verdict_colour = TC_RED;
			return quote;
		}
		quote.verdict = GetString(this->IsOffer() ? STR_COMPANY_LOAN_ORDER_VERDICT_OFFER : STR_COMPANY_LOAN_ORDER_VERDICT_REQUEST, this->counterparty, GetCorporateDateString(offer.expires));
		return quote;
	}

	bool Post(int64_t amount) const override
	{
		const CompanyLoanTerms terms = this->MakeTerms(this->GetTermsOnOffer(), Money{amount});
		return Command<CMD_COMPANY_LOAN>::Post(STR_ERROR_DEBT_ACTION_FAILED, this->action, this->counterparty, uint32_t{0}, terms.principal, terms.rate, terms.term_months,
				terms.security.IsValid() ? terms.security.issuer : CompanyID::Invalid(), ShareCount{terms.security.quantity}, terms.keep_collateral);
	}

	bool IsStillValid() const override
	{
		return this->company == _local_company && Company::IsValidID(this->company) && Company::IsValidID(this->counterparty);
	}
};

/** An acceptance of an offer or a request addressed to the local company. */
class CompanyLoanAcceptOrder : public CorporateOrder {
	CompanyID company; ///< The addressee: the local company when the dialog opened.
	uint32_t offer; ///< The offer.

	/**
	 * Find the offer as the addressee sees it.
	 * @return The offer, if it is still open.
	 */
	std::optional<LoanOfferInfo> GetOffer() const
	{
		for (const LoanOfferInfo &info : GetLoanOffers(this->company)) {
			if (info.id == this->offer && info.to == this->company) return info;
		}
		return std::nullopt;
	}

public:
	/**
	 * Create the order.
	 * @param company The addressee.
	 * @param offer The offer.
	 */
	CompanyLoanAcceptOrder(CompanyID company, uint32_t offer) : company(company), offer(offer) {}

	std::string GetCaption() const override { return GetString(STR_COMPANY_LOAN_ORDER_ACCEPT_CAPTION); }
	std::string GetConfirmLabel() const override { return GetString(STR_COMPANY_LOAN_ORDER_ACCEPT_CONFIRM); }
	CorporateAmountKind GetAmountKind() const override { return CorporateAmountKind::None; }
	CorporateOrderRange GetRange() const override { return {0, 0}; }

	std::string GetDescription() const override
	{
		const std::optional<LoanOfferInfo> info = this->GetOffer();
		if (!info.has_value()) return {};
		const CompanyLoanTerms &t = info->proposal.terms;
		return GetString(info->proposal.by_lender ? STR_COMPANY_LOANS_DETAIL_OFFERED : STR_COMPANY_LOANS_DETAIL_REQUESTED, GetCorporateCompanyName(info->from), t.principal,
				GetCorporatePercentString(t.rate), GetCorporateMonthsString(t.term_months), GetCorporateDateString(info->expires));
	}

	CorporateOrderQuote Quote([[maybe_unused]] int64_t amount, [[maybe_unused]] int invalidation) override
	{
		CorporateOrderQuote quote;
		const std::optional<LoanOfferInfo> info = this->GetOffer();
		if (!info.has_value()) {
			quote.verdict = GetString(STR_CORPORATE_ORDER_VERDICT_REFUSED, GetDebtRefusalReason(DebtRefusal::UnknownOffer));
			quote.verdict_colour = TC_RED;
			return quote;
		}
		const CompanyLoanTerms &terms = info->proposal.terms;
		const CompanyID lender = info->proposal.by_lender ? info->from : info->to;
		const CompanyID borrower = info->proposal.by_lender ? info->to : info->from;
		const CompanyLoanPreview preview = PreviewCompanyLoanAction(this->company, CompanyLoanAction::Accept, CompanyID::Invalid(), this->offer, terms, StockQueryBasis::LastValuation);
		quote.allowed = preview.quote.IsAllowed();
		const std::string na = GetCorporateNotApplicableString();
		auto add = [&quote](StringID label, std::string value, TextColour colour = TC_WHITE) { quote.terms.push_back({GetString(label), std::move(value), colour}); };
		add(STR_COMPANY_LOAN_TERM_RATE, GetCorporatePercentString(terms.rate));
		add(STR_COMPANY_LOAN_TERM_MATURITY, quote.allowed ? GetString(STR_BANKING_DATED_AMOUNT, terms.principal, GetCorporateDateString(preview.quote.maturity)) : na);
		AddCompanyLoanEvaluation(quote.terms, this->company, lender, borrower, terms);
		if (borrower == this->company) {
			const CreditGrade grade = GetCompanyCreditGrade(this->company);
			add(STR_COMPANY_LOAN_TERM_DEBT_AFTER, quote.allowed ? GetChangeText(GetCorporateMoneyString(GetCompanyTotalDebt(this->company)), GetCorporateMoneyString(preview.borrower_debt_after)) : na);
			add(STR_COMPANY_LOAN_TERM_GRADE_AFTER, quote.allowed ? GetChangeText(GetCorporateGradeString(grade), GetCorporateGradeString(preview.borrower_grade_after)) : na,
					quote.allowed && IsValidCreditGrade(preview.borrower_grade_after) && !IsCreditGradeAtLeast(preview.borrower_grade_after, grade) ? TC_ORANGE : TC_WHITE);
		} else {
			add(STR_COMPANY_LOAN_TERM_RECEIVABLES_AFTER, quote.allowed ? GetCorporateMoneyString(preview.lender_receivables_after) : na);
		}
		add(STR_COMPANY_LOAN_TERM_LAPSES, GetCorporateDateString(info->expires));

		if (!quote.allowed) {
			quote.verdict = GetString(STR_CORPORATE_ORDER_VERDICT_REFUSED, GetDebtRefusalReason(preview.quote.refusal));
			quote.verdict_colour = TC_RED;
			return quote;
		}
		if (preview.loan_called) {
			quote.verdict = GetString(STR_COMPANY_LOAN_ORDER_VERDICT_CALL);
			quote.verdict_colour = TC_ORANGE;
			return quote;
		}
		quote.verdict = GetString(borrower == this->company ? STR_COMPANY_LOAN_ORDER_VERDICT_BORROW : STR_COMPANY_LOAN_ORDER_VERDICT_LEND);
		return quote;
	}

	bool Post([[maybe_unused]] int64_t amount) const override
	{
		const std::optional<LoanOfferInfo> info = this->GetOffer();
		if (!info.has_value()) return false;
		const CompanyLoanTerms &t = info->proposal.terms;
		/* The terms as seen: a changed offer is refused rather than accepted on other terms. */
		return Command<CMD_COMPANY_LOAN>::Post(STR_ERROR_DEBT_ACTION_FAILED, CompanyLoanAction::Accept, info->from, this->offer, t.principal, t.rate, t.term_months,
				t.security.IsValid() ? t.security.issuer : CompanyID::Invalid(), ShareCount{t.security.quantity}, t.keep_collateral);
	}

	bool IsStillValid() const override
	{
		return this->company == _local_company && Company::IsValidID(this->company) && this->GetOffer().has_value();
	}
};

/** An early repayment of a loan from a company, placed by the local company. The amount is what is repaid. */
class CompanyLoanRepayOrder : public CorporateOrder {
	CompanyID company; ///< The borrower: the local company when the dialog opened.
	uint32_t loan; ///< The loan.

	/**
	 * Find the loan.
	 * @return The loan, if the company still owes it.
	 */
	std::optional<CompanyLoanInfo> GetLoan() const
	{
		for (const CompanyLoanInfo &info : GetCompanyLoans(this->company)) {
			if (info.loan.id == this->loan && info.loan.borrower == this->company) return info;
		}
		return std::nullopt;
	}

public:
	/**
	 * Create the order.
	 * @param company The borrower.
	 * @param loan The loan.
	 */
	CompanyLoanRepayOrder(CompanyID company, uint32_t loan) : company(company), loan(loan) {}

	std::string GetCaption() const override { return GetString(STR_COMPANY_LOAN_ORDER_REPAY_CAPTION); }
	std::string GetConfirmLabel() const override { return GetString(STR_COMPANY_LOAN_ORDER_REPAY_CONFIRM); }
	CorporateAmountKind GetAmountKind() const override { return CorporateAmountKind::Money; }
	std::string GetAmountLabel() const override { return GetString(STR_BANKING_ORDER_AMOUNT); }
	std::string GetDescription() const override { return GetString(STR_COMPANY_LOAN_ORDER_REPAY_DESCRIPTION); }

	CorporateOrderRange GetRange() const override
	{
		const CompanyLoanRepaymentRange range = GetCompanyLoanRepaymentRange(this->company, this->loan);
		CorporateOrderRange result{range.min.base(), range.max.base()};
		if (range.IsEmpty()) result.refusal = GetDebtRefusalReason(range.refusal);
		return result;
	}

	int64_t GetDefaultAmount(const CorporateOrderRange &range) const override
	{
		/* All of it: early repayment is mostly done in full, which also releases the collateral. */
		return std::max(range.max, range.min);
	}

	CorporateOrderQuote Quote(int64_t amount, [[maybe_unused]] int invalidation) override
	{
		CompanyLoanTerms terms;
		terms.principal = Money{amount};
		const CompanyLoanPreview preview = PreviewCompanyLoanAction(this->company, CompanyLoanAction::Repay, CompanyID::Invalid(), this->loan, terms, StockQueryBasis::LastValuation);
		const CompanyLoanQuote &q = preview.quote;
		CorporateOrderQuote quote;
		quote.allowed = q.IsAllowed();
		const bool priced = quote.allowed || q.refusal == DebtRefusal::NotEnoughCash;
		const std::string na = GetCorporateNotApplicableString();
		auto add = [&quote](StringID label, std::string value, TextColour colour = TC_WHITE) { quote.terms.push_back({GetString(label), std::move(value), colour}); };
		add(STR_COMPANY_LOAN_TERM_OWED, priced ? GetCorporateMoneyString(q.owed) : na);
		add(STR_BANKING_TERM_AMOUNT_REPAID, priced ? GetCorporateMoneyString(q.amount) : na);
		add(STR_BANKING_TERM_INTEREST_SETTLED, priced ? GetCorporateMoneyString(q.interest) : na);
		add(STR_BANKING_TERM_CASH_PAID, priced ? GetCorporateMoneyString(-q.cash) : na);
		add(STR_COMPANY_LOAN_TERM_DEBT_AFTER, quote.allowed ? GetChangeText(GetCorporateMoneyString(GetCompanyTotalDebt(this->company)), GetCorporateMoneyString(preview.borrower_debt_after)) : na);
		const std::optional<CompanyLoanInfo> info = this->GetLoan();
		if (info.has_value() && !info->liens.empty()) add(STR_COMPANY_LOANS_COLLATERAL, GetString(q.owed > 0 && q.amount >= q.owed ? STR_COMPANY_LOAN_TERM_RELEASED : STR_COMPANY_LOAN_TERM_STILL_PLEDGED));
		if (!quote.allowed) {
			quote.verdict = GetString(STR_CORPORATE_ORDER_VERDICT_REFUSED, GetDebtRefusalReason(q.refusal));
			quote.verdict_colour = TC_RED;
			return quote;
		}
		quote.verdict = GetString(STR_COMPANY_LOAN_ORDER_VERDICT_REPAY);
		return quote;
	}

	bool Post(int64_t amount) const override
	{
		return Command<CMD_COMPANY_LOAN>::Post(STR_ERROR_DEBT_ACTION_FAILED, CompanyLoanAction::Repay, CompanyID::Invalid(), this->loan, Money{amount}, BasisPoints{0}, uint16_t{0}, CompanyID::Invalid(), ShareCount{0}, false);
	}

	bool IsStillValid() const override
	{
		return this->company == _local_company && Company::IsValidID(this->company) && this->GetLoan().has_value();
	}
};

/**
 * Open the order dialog of an action on loans between companies by the local company.
 * @param parent The window it is opened from; the dialog closes with it.
 * @param action Offer, request, accept or repay.
 * @param subject The offer (accept) or the loan (repay).
 * @param counterparty The other company of an offer or a request; invalid for the first one.
 */
void ShowCompanyLoanOrderWindow(Window *parent, CompanyLoanAction action, uint32_t subject, CompanyID counterparty)
{
	const CompanyID company = _local_company;
	if (!Company::IsValidID(company)) return;
	switch (action) {
		case CompanyLoanAction::Offer:
		case CompanyLoanAction::Request:
			ShowCorporateOrderWindow(parent, std::make_unique<CompanyLoanProposalOrder>(company, action, counterparty));
			break;
		case CompanyLoanAction::Accept:
			ShowCorporateOrderWindow(parent, std::make_unique<CompanyLoanAcceptOrder>(company, subject));
			break;
		case CompanyLoanAction::Repay:
			ShowCorporateOrderWindow(parent, std::make_unique<CompanyLoanRepayOrder>(company, subject));
			break;
		default:
			break;
	}
}
