/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file restructured_loan_book.h Every term loan a restructuring left, as a self-contained model.
 *
 * The court makes a loan when it settles a company's claims (insolvency_court.h); the book then
 * serves it every month after the banks and the bondholders and before the lending companies: the
 * interest of the month (during the payment holiday only that), then also an equal share of the principal, plus
 * anything overdue, from the debtor's available cash. A payment the cash does not cover is shared out
 * among the creditors in proportion to what each is due, and the rest is overdue (unpaid interest is
 * added to the principal). Every creditor receives its share of every payment.
 */

#ifndef RESTRUCTURED_LOAN_BOOK_H
#define RESTRUCTURED_LOAN_BOOK_H

#include "restructured_loan_calc.h"
#include "credit_type.h"
#include "bank_type.h"

/** The restructured loans. */
class RestructuredLoanBook {
public:
	std::vector<RestructuredLoan> loans; ///< Every loan, in the order of their numbers. Change only through the operations below; the savegame code loads it directly.
	uint32_t next_id = DEBT_FIRST_ID; ///< Number of the next loan.

	void Clear();
	const RestructuredLoan *Find(uint32_t id) const;
	Money GetOwed(CompanyID debtor) const;
	Money GetArrears(CompanyID debtor) const;
	Money GetOwedTo(uint32_t id, const Creditor &creditor) const;
	void AddPositions(CompanyID debtor, std::vector<DebtPosition> &positions) const;

	uint32_t Make(CompanyID debtor, std::vector<RestructuredShare> shares, const RestructuredLoanTerms &terms, const CreditContext &context);
	RestructuredLoanQuote QuoteRepay(CompanyID debtor, uint32_t id, Money amount, Money available_cash) const;
	void ExecuteRepay(CompanyID debtor, uint32_t id, Money amount, Money available_cash, DebtSettlement &settlement);
	Money Recover(uint32_t id, const Creditor &creditor, Money amount, DebtSettlement &settlement);
	Money EndShare(uint32_t id, const Creditor &creditor);

	Money ServiceMonth(CompanyID debtor, CompanyAccounts &accounts, const CreditContext &context, DebtSettlement &settlement);
	void TakeRepaid();
	void ReplaceDebtor(CompanyID from, CompanyID to);
	void ReplaceCreditor(CompanyID from, CompanyID to, DebtSettlement &settlement);
	std::vector<std::pair<uint32_t, Money>> SellCreditor(CompanyID company);
	void WriteOffDebtor(CompanyID company, DebtSettlement &settlement);

	std::optional<std::string> FindInconsistency() const;

private:
	RestructuredLoan *FindMutable(uint32_t id);
	Money ServeLoan(RestructuredLoan &loan, CompanyAccounts &accounts, const CreditContext &context, DebtSettlement &settlement);
};

void AddRestructuredPayment(const RestructuredLoan &loan, const RestructuredShare &share, Money amount, bool interest, DebtSettlement &settlement);

#endif /* RESTRUCTURED_LOAN_BOOK_H */
