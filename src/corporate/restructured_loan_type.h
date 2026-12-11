/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file restructured_loan_type.h Types of the term loan a restructuring leaves: one loan of the
 * company, owed to every creditor whose claim the court termed out, each holding a share of it. It
 * starts with a payment holiday (interest only, no principal), then is repaid in equal monthly
 * installments with interest at a rate fixed at the settlement, every payment shared out among the
 * creditors in proportion to what each is owed (insolvency_court.h, GAME_PLAN.md §5.3).
 */

#ifndef RESTRUCTURED_LOAN_TYPE_H
#define RESTRUCTURED_LOAN_TYPE_H

#include "debt_type.h"

/** One creditor's share of a restructured loan. Saved. */
struct RestructuredShare {
	Creditor creditor{}; ///< Who is owed this share: a bank, the public (former bondholders, sold loans) or a company.
	DebtSeniority seniority = DebtSeniority::Senior; ///< The rank its claim had; it keeps it in a later liquidation.
	Money principal = 0; ///< What is owed to it, unpaid interest included.
	Money arrears = 0; ///< The part of #principal that is overdue.

	/**
	 * Compare two shares field by field.
	 * @param other The share to compare with.
	 * @return True when both are identical.
	 */
	bool operator==(const RestructuredShare &other) const = default;
};

/** The term loan a restructuring left. Saved. */
struct RestructuredLoan {
	uint32_t id = 0; ///< The loan's number; never reused.
	CompanyID debtor = CompanyID::Invalid(); ///< The company that owes it.
	TimerGameEconomy::Date start{}; ///< Day of the settlement that made it.
	TimerGameEconomy::Date first_payment{}; ///< Day of the first installment (the first of a month); before it only the interest is due.
	TimerGameEconomy::Date maturity{}; ///< Day of the last installment (the first of a month).
	BasisPoints rate{0}; ///< Fixed interest per year, charged from the first month after the settlement (the holiday spares the principal only).
	uint8_t arrears_months = 0; ///< Whole months something has been overdue; 0 while nothing is.
	std::vector<RestructuredShare> shares{}; ///< The creditors' shares, in the order of the claims they replaced.

	/**
	 * Get what is owed on the loan.
	 * @return The principal of every share.
	 */
	Money GetPrincipal() const
	{
		Money total = 0;
		for (const RestructuredShare &share : this->shares) total += share.principal;
		return total;
	}

	/**
	 * Get what is overdue on the loan.
	 * @return The arrears of every share.
	 */
	Money GetArrears() const
	{
		Money total = 0;
		for (const RestructuredShare &share : this->shares) total += share.arrears;
		return total;
	}

	/**
	 * Compare two loans field by field.
	 * @param other The loan to compare with.
	 * @return True when both are identical.
	 */
	bool operator==(const RestructuredLoan &other) const = default;
};

/** The terms a court sets for a restructured loan. */
struct RestructuredLoanTerms {
	BasisPoints rate{0}; ///< Fixed interest per year, from the settlement (the payment holiday spares the principal only).
	uint16_t holiday_months = 0; ///< Months from the settlement without any payment or interest.
	uint16_t installments = 0; ///< Monthly installments after the holiday; at least one.
};

/** An early repayment of a restructured loan as it would be executed now. */
struct RestructuredLoanQuote {
	DebtRefusal refusal = DebtRefusal::None; ///< Why it is refused; DebtRefusal::None when allowed.
	Money amount = 0; ///< What is repaid; overdue amounts first.
	Money owed = 0; ///< What is owed before it.
	Money cash = 0; ///< Change of the debtor's cash; for DebtRefusal::NotEnoughCash the (negative) cash it would need.

	/**
	 * Check whether the repayment is allowed.
	 * @return True when nothing refuses it.
	 */
	constexpr bool IsAllowed() const { return this->refusal == DebtRefusal::None; }

	/**
	 * Make the quote of a refused repayment.
	 * @param refusal Why it is refused.
	 * @return The quote.
	 */
	static constexpr RestructuredLoanQuote Refused(DebtRefusal refusal)
	{
		RestructuredLoanQuote quote;
		quote.refusal = refusal;
		return quote;
	}
};

#endif /* RESTRUCTURED_LOAN_TYPE_H */
