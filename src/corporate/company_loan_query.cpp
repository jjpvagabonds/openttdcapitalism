/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file company_loan_query.cpp Queries of loans between companies for the deal-maker (debt_func.h): the
 * terms a loan may carry now, what a loan on given terms means to the viewer (its cost against the banks,
 * its security, what a default costs), and what an early repayment accepts.
 */

#include "../stdafx.h"
#include "bank_calc.h"
#include "bank_func.h"
#include "company_loan_calc.h"
#include "credit_func.h"
#include "debt_base.h"
#include "disclosure_func.h"

#include "../company_base.h"

#include "../safeguards.h"

/**
 * Get the holdings a borrower may pledge for a loan, as a viewer may know them: the borrower's own view of
 * its holdings, or an outsider's of its disclosed stakes; each free of pledges, in full and in half.
 * @param viewer The viewing company.
 * @param borrower The borrower.
 * @param lender The lender: its own shares are no security for a loan to it.
 * @return The choices.
 */
static std::vector<LoanSecurityChoice> GetLoanSecurityChoices(CompanyID viewer, CompanyID borrower, CompanyID lender)
{
	std::vector<LoanSecurityChoice> choices;
	const CompanyDisclosure disclosure = GetCompanyDisclosure(viewer, borrower);
	for (const StockPosition &position : GetStockPortfolio(borrower)) {
		if (position.issuer == lender || !Company::IsValidID(position.issuer)) continue;
		if (!disclosure.IsFull() && position.level == StakeLevel::None) continue;
		const ShareCount free = GetHoldingPledgeStatus(borrower, position.issuer).free;
		if (free <= 0) continue;
		const ShareCount total = GetStockShareholders(position.issuer).total;
		for (ShareCount shares : {free, ShareCount{free.base() / 2}}) {
			if (shares <= 0) continue;
			if (!choices.empty() && choices.back().issuer == position.issuer && choices.back().shares == shares) continue;
			choices.push_back({position.issuer, shares, GetPledgeAssets().GetValue({AssetKind::Shares, position.issuer, shares.base()}), GetStockStakeShare(shares, total)});
		}
	}
	return choices;
}

/**
 * Get the terms a loan between companies may carry now: the principal (from the smallest loan to the
 * lender's cash, as the proposer may know it), the rate band (the base rate to the cap), the usual terms,
 * the holdings the borrower may pledge, and when an offer made today lapses.
 * @param company The company that offers (CompanyLoanAction::Offer) or asks (CompanyLoanAction::Request).
 * @param action CompanyLoanAction::Offer or CompanyLoanAction::Request.
 * @param counterparty The borrower (offer) or the lender (request).
 * @return The terms; with the refusal when no loan is possible whatever its terms.
 */
CompanyLoanTermsOnOffer GetCompanyLoanTermsOnOffer(CompanyID company, CompanyLoanAction action, CompanyID counterparty)
{
	CompanyLoanTermsOnOffer offer;
	if (action != CompanyLoanAction::Offer && action != CompanyLoanAction::Request) {
		offer.refusal = DebtRefusal::InvalidAction;
		return offer;
	}
	/* No principal: everything that refuses a loan whatever its terms answers first, the principal last. */
	const CompanyLoanQuote probe = QuoteCompanyLoanAction(company, action, counterparty, 0, {}, StockQueryBasis::LastValuation);
	if (probe.refusal != DebtRefusal::InvalidAmount) {
		offer.refusal = probe.refusal == DebtRefusal::None ? DebtRefusal::InvalidAmount : probe.refusal;
		return offer;
	}
	const bool by_lender = action == CompanyLoanAction::Offer;
	const CompanyID lender = by_lender ? company : counterparty;
	const CompanyID borrower = by_lender ? counterparty : company;
	if (IsCompanyInArrears(lender)) {
		offer.refusal = DebtRefusal::InArrears;
		return offer;
	}
	const GameDebtEnvironment env(StockQueryBasis::LastValuation);
	const CreditContext context = GetCreditContext();
	offer.min_principal = Money{COMPANY_LOAN_MIN_PRINCIPAL};
	const Money lender_cash = std::max<Money>(env.GetAvailableCash(lender), 0);
	offer.max_principal = by_lender ? lender_cash : GetCompanyDisclosure(company, lender).Figure(lender_cash);
	offer.base_rate = context.base_rate;
	offer.max_rate = context.base_rate + COMPANY_LOAN_MAX_MARGIN;
	offer.terms.assign(COMPANY_LOAN_USUAL_TERMS.begin(), COMPANY_LOAN_USUAL_TERMS.end());
	offer.security = GetLoanSecurityChoices(company, borrower, lender);
	offer.expires = context.today + COMPANY_LOAN_OFFER_DAYS;
	return offer;
}

/**
 * Get what a loan on given terms means to a viewer that is one of its parties: the interest a month and
 * over the term; for the borrower, what the cheapest bank would charge for as much (if one lends it); the
 * security and what it brings the lender on a default; and what the lender stands to lose on a default,
 * given the borrower's grade (public) and the collateral.
 * @param viewer The viewing company: the lender or the borrower.
 * @param lender The lender.
 * @param borrower The borrower.
 * @param terms The terms; for a running loan, the principal is what is owed.
 * @return The evaluation; the bank comparison only for a borrower looking at its own banks.
 */
CompanyLoanEvaluation EvaluateCompanyLoan(CompanyID viewer, CompanyID lender, CompanyID borrower, const CompanyLoanTerms &terms)
{
	CompanyLoanEvaluation e;
	e.viewer_lends = viewer == lender;
	e.monthly_interest = GetMonthlyInterest(terms.principal, terms.rate);
	e.interest_over_term = GetCompanyLoanInterestOverTerm(terms.principal, terms.rate, terms.term_months);
	if (viewer == borrower && Company::IsValidID(borrower) && IsBankingEnabled()) {
		for (Lender bank = Lender::CrownSavings; bank != Lender::End; bank = static_cast<Lender>(to_underlying(bank) + 1)) {
			const BankFacilityTerms facility = GetBankFacilityTerms(borrower, bank, StockQueryBasis::LastValuation);
			if (facility.draw_refusal != BankRefusal::None || facility.available < terms.principal) continue;
			if (e.best_bank == Lender::End || facility.rate_now.total < e.best_bank_rate) {
				e.best_bank = bank;
				e.best_bank_rate = facility.rate_now.total;
			}
		}
		if (e.best_bank != Lender::End) e.best_bank_monthly_interest = GetMonthlyInterest(terms.principal, e.best_bank_rate);
		e.banks_available = GetCompanyBorrowingCapacity(borrower, StockQueryBasis::LastValuation);
	}
	if (terms.security.IsValid() && Company::IsValidID(terms.security.issuer)) {
		e.security_value = GetPledgeAssets().GetValue(terms.security);
		e.security_stake = GetStockStakeShare(ShareCount{terms.security.quantity}, GetStockShareholders(terms.security.issuer).total);
	}
	e.collateral_recovery = GetCompanyLoanCollateralRecovery(e.security_value, terms.principal, terms.keep_collateral);
	e.borrower_grade = Company::IsValidID(borrower) ? GetCompanyCreditGrade(borrower) : CreditGrade::D;
	e.recovery_rate = COMPANY_LOAN_RECOVERY[IsValidCreditGrade(e.borrower_grade) ? to_underlying(e.borrower_grade) : to_underlying(CreditGrade::D)];
	e.recovery = GetCompanyLoanValue(terms.principal, e.borrower_grade, e.collateral_recovery);
	e.at_risk = std::max<Money>(terms.principal - e.recovery, 0);
	return e;
}

/**
 * Get the amounts an early repayment of a loan between companies accepts now: up to what is owed and the
 * borrower's spendable cash.
 * @param company The borrower.
 * @param loan The loan.
 * @return The range; empty with the reason when no repayment is possible.
 */
CompanyLoanRepaymentRange GetCompanyLoanRepaymentRange(CompanyID company, uint32_t loan)
{
	CompanyLoanRepaymentRange range;
	range.refusal = CheckDebtActor(company);
	if (range.refusal != DebtRefusal::None) return range;
	const CompanyLoan *found = nullptr;
	for (const CompanyLoan &l : _debt_market.loans.loans) {
		if (l.id == loan) found = &l;
	}
	if (found == nullptr) {
		range.refusal = DebtRefusal::UnknownLoan;
		return range;
	}
	if (found->borrower != company) {
		range.refusal = DebtRefusal::NotBorrower;
		return range;
	}
	if (found->principal <= 0) {
		range.refusal = DebtRefusal::NothingToRepay;
		return range;
	}
	const Money cash = GameDebtEnvironment(StockQueryBasis::LastValuation).GetAvailableCash(company);
	range.max = std::min(found->principal, cash);
	if (range.IsEmpty()) range.refusal = DebtRefusal::NotEnoughCash;
	return range;
}
