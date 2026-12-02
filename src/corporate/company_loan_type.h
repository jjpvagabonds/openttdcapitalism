/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file company_loan_type.h Types of loans between companies: one company offers another a loan (or
 * is asked for one) at a fixed rate for a term, optionally secured by shares the borrower pledges.
 * Interest is charged monthly on the daily balance, the principal is due at maturity, early
 * repayment is allowed (GAME_PLAN.md §5.3: "lending to a weak rival is a legitimate takeover strategy").
 */

#ifndef COMPANY_LOAN_TYPE_H
#define COMPANY_LOAN_TYPE_H

#include "debt_type.h"

/** Actions on loans between companies (#CMD_COMPANY_LOAN). The numeric values are sent over the network: append only. */
enum class CompanyLoanAction : uint8_t {
	Offer, ///< Offer a company a loan, as its lender. Counterparty: the borrower; the terms.
	Request, ///< Ask a company for a loan, as the borrower. Counterparty: the lender; the terms.
	Accept, ///< Accept an offer or a request addressed to the company. Subject: the offer; the terms as seen.
	Decline, ///< Decline an offer or a request addressed to the company. Subject: the offer.
	Withdraw, ///< Withdraw an offer or a request the company made. Subject: the offer.
	Repay, ///< Repay a loan, as its borrower: overdue amounts first; in full, with the interest accrued this month. Subject: the loan; principal: the amount.

	End, ///< End marker.
};

/** The terms of a loan between companies. */
struct CompanyLoanTerms {
	Money principal = 0; ///< What is lent.
	BasisPoints rate{0}; ///< Fixed interest per year.
	uint16_t term_months = 0; ///< Months until the principal is due.
	AssetRef security{}; ///< Shares the borrower pledges; AssetKind::End for an unsecured loan.
	bool keep_collateral = false; ///< On a default the lender keeps shares worth what is owed instead of auctioning them.

	/**
	 * Compare two sets of terms field by field.
	 * @param other The terms to compare with.
	 * @return True when both are identical.
	 */
	bool operator==(const CompanyLoanTerms &other) const = default;
};

/** What an offer of the loan protocol carries (OfferBook<LoanProposal>). */
struct LoanProposal {
	bool by_lender = true; ///< The lender proposes (an offer); otherwise the borrower asks (a request).
	CompanyLoanTerms terms{}; ///< The terms.
	CreditGrade borrower_grade = CreditGrade::End; ///< The borrower's grade when the offer was made: a lender's terms do not stand after a downgrade.

	/**
	 * Compare two proposals field by field.
	 * @param other The proposal to compare with.
	 * @return True when both are identical.
	 */
	bool operator==(const LoanProposal &other) const = default;
};

/** One loan between companies. Saved. */
struct CompanyLoan {
	uint32_t id = 0; ///< The loan's number; never reused.
	CompanyID lender = CompanyID::Invalid(); ///< Who lent; CompanyID::Invalid() once the public holds the loan (its lender ceased to exist).
	CompanyID borrower = CompanyID::Invalid(); ///< Who owes.
	Money principal = 0; ///< What is owed, including interest that was not paid and so was added to it.
	Money arrears = 0; ///< The part of #principal that is overdue.
	BasisPoints rate{0}; ///< Fixed interest per year.
	TimerGameEconomy::Date start{}; ///< When the loan was made.
	TimerGameEconomy::Date maturity{}; ///< When the principal is due (the first of a month).
	Money balance_days = 0; ///< Sum of the principal at the start of every day of the month, for the month's interest.
	uint8_t arrears_months = 0; ///< Whole months the loan has been in arrears; 0 while nothing is overdue.
	bool keep_collateral = false; ///< On a default the lender keeps the pledged shares (worth what is owed) instead of auctioning them.

	/**
	 * Check whether the public holds the loan: its lender ceased to exist and the loan was sold
	 * (CompanyLoanBook::SellLender()); the borrower keeps paying, to the public.
	 * @return True when no company lends it any more.
	 */
	bool IsHeldByPublic() const { return this->lender == CompanyID::Invalid(); }

	/**
	 * Compare two loans field by field.
	 * @param other The loan to compare with.
	 * @return True when both are identical.
	 */
	bool operator==(const CompanyLoan &other) const = default;
};

/** The terms of an action on a loan between companies as it would be executed now. */
struct CompanyLoanQuote {
	DebtRefusal refusal = DebtRefusal::None; ///< Why it is refused; DebtRefusal::None when allowed.
	CompanyID lender = CompanyID::Invalid(); ///< The lender.
	CompanyID borrower = CompanyID::Invalid(); ///< The borrower.
	CompanyLoanTerms terms{}; ///< The terms (an offer, an acceptance).
	Money amount = 0; ///< A repayment: the principal repaid.
	Money interest = 0; ///< A repayment in full: the interest accrued this month, settled with it.
	Money owed = 0; ///< A repayment: what is owed before it.
	Money cash = 0; ///< Change of the acting company's cash. For DebtRefusal::NotEnoughCash the (negative) cash it would need.
	Money monthly_interest = 0; ///< Interest of a month at the loan's principal and rate.
	TimerGameEconomy::Date maturity{}; ///< When the principal is due.
	TimerGameEconomy::Date expires{}; ///< An offer: when it lapses.

	/**
	 * Check whether the action is allowed.
	 * @return True when nothing refuses it.
	 */
	constexpr bool IsAllowed() const { return this->refusal == DebtRefusal::None; }

	/**
	 * Make the quote of a refused action.
	 * @param refusal Why it is refused.
	 * @return The quote.
	 */
	static constexpr CompanyLoanQuote Refused(DebtRefusal refusal)
	{
		CompanyLoanQuote quote;
		quote.refusal = refusal;
		return quote;
	}
};

#endif /* COMPANY_LOAN_TYPE_H */
