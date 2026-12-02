/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file company_loan_book.h Every loan between companies, as a self-contained model.
 *
 * The book keeps the loans once they are made (the offers that lead to them are the offer protocol's,
 * offer_book.h; their security is the lien registry's). It charges interest on the daily balance,
 * collects the principal at maturity and overdue amounts from the borrower's available cash after the
 * banks and the bondholders, and turns what the cash does not cover into arrears. The lender receives
 * every payment.
 */

#ifndef COMPANY_LOAN_BOOK_H
#define COMPANY_LOAN_BOOK_H

#include "company_loan_calc.h"

/** The loans between companies. */
class CompanyLoanBook {
public:
	std::vector<CompanyLoan> loans; ///< Every loan, in the order of their numbers. Change only through the operations below; the savegame code loads it directly.
	uint32_t next_id = DEBT_FIRST_ID; ///< Number of the next loan.

	void Clear();
	const CompanyLoan *Find(uint32_t id) const;
	Money GetOwed(CompanyID borrower) const;
	Money GetArrears(CompanyID borrower) const;
	void AddPositions(CompanyID borrower, std::vector<DebtPosition> &positions) const;

	uint32_t Make(CompanyID lender, CompanyID borrower, const CompanyLoanTerms &terms, const CreditContext &context);
	CompanyLoanQuote QuoteRepay(CompanyID borrower, uint32_t id, Money amount, Money available_cash, const CreditContext &context) const;
	Money ExecuteRepay(CompanyID borrower, uint32_t id, Money amount, Money available_cash, const CreditContext &context, DebtSettlement &settlement);
	Money Recover(uint32_t id, Money amount, DebtSettlement &settlement);
	Money ReduceByCollateral(uint32_t id, Money value);

	void AccrueDay(CompanyMask stayed = {});
	Money ServiceMonth(CompanyID borrower, CompanyAccounts &accounts, const CreditContext &context, uint days_in_month, DebtSettlement &settlement);
	std::vector<uint32_t> TakeRepaid();
	std::vector<uint32_t> ReplaceCompany(CompanyID from, CompanyID to, bool lender_only, DebtSettlement &settlement);
	std::vector<uint32_t> WriteOffBorrower(CompanyID company, DebtSettlement &settlement);
	std::vector<uint32_t> ForgiveLender(CompanyID company, DebtSettlement &settlement);
	std::vector<std::pair<uint32_t, Money>> SellLender(CompanyID company);

	std::optional<std::string> FindInconsistency() const;

private:
	CompanyLoan *FindMutable(uint32_t id);
	Money ServeLoan(CompanyLoan &loan, CompanyAccounts &accounts, const CreditContext &context, uint days_in_month, DebtSettlement &settlement);
};

#endif /* COMPANY_LOAN_BOOK_H */
