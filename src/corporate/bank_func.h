/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file bank_func.h Queries of the banks, for the GUI, the finance director and other systems.
 *
 * Everything a borrower wants to know is answered here; nobody has to re-derive a rule. The
 * Quote...() and Preview...() functions run exactly the checks and pricing of #CMD_BANK_FACILITY,
 * so a quote allowed now is executed with the same terms when the command is posted in the same
 * tick; a preview adds what the action leaves behind (debt, interest, grade), from an execution on
 * a copy of the credit market. Queries that value the company take a #StockQueryBasis, as the stock
 * exchange's do: StockQueryBasis::Now walks the vehicles (commands, game logic), LastValuation
 * takes their value at the last valuation (windows).
 *
 * While banking is switched off (corporate.banking, or the corporate layer) upstream's loan works as
 * in stock OpenTTD, the other banks do not exist, every action is refused with
 * BankRefusal::BankingDisabled, and a company's debt is upstream's loan.
 */

#ifndef BANK_FUNC_H
#define BANK_FUNC_H

#include "bank_type.h"
#include "stock_func.h"

bool IsBankingEnabled();

Money GetCompanyTotalDebt(CompanyID company);
Money GetCompanyBankDebt(CompanyID company);
Money GetCompanyDebtBesidesLoan(CompanyID company);
Money GetCompanyArrears(CompanyID company);
Money GetCompanyOverdraftArrears(CompanyID company);
bool IsCompanyInArrears(CompanyID company);
Money GetCompanyMonthlyInterest(CompanyID company);
BasisPoints GetBankRateCharged(CompanyID company, Lender lender);
TimerGameEconomy::Date GetBankMonthStart(uint months);
void TransferCompanyDebts(CompanyID from, CompanyID to);

/** The amounts a bank action accepts right now; empty (min > max) when none is possible. */
struct BankRange {
	Money min = 1; ///< Smallest accepted amount.
	Money max = 0; ///< Largest accepted amount.
	BankRefusal refusal = BankRefusal::None; ///< Why no amount is possible; BankRefusal::None while the range is not empty.

	/**
	 * Check whether no amount is possible.
	 * @return True when the range is empty.
	 */
	constexpr bool IsEmpty() const { return this->min > this->max; }
};

BankFacilityTerms GetBankFacilityTerms(CompanyID company, Lender lender, StockQueryBasis basis);
BankQuote QuoteBankAction(CompanyID company, Lender lender, BankAction action, Money amount, StockQueryBasis basis);
BankPreview PreviewBankAction(CompanyID company, Lender lender, BankAction action, Money amount, StockQueryBasis basis);
BankRange GetBankActionRange(CompanyID company, Lender lender, BankAction action, StockQueryBasis basis);

Money GetCompanyBorrowingCapacity(CompanyID company, StockQueryBasis basis);

StringID GetLenderNameString(Lender lender);
std::string GetLenderCharacter(Lender lender);
CreditGrade GetLenderMinimumGrade(Lender lender);
std::string_view GetLenderName(Lender lender);
StringID GetBankRefusalMessage(BankRefusal refusal);
std::string GetBankRefusalReason(BankRefusal refusal, Lender lender);
std::string_view GetBankRefusalName(BankRefusal refusal);

#endif /* BANK_FUNC_H */
