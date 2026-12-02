/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file bank_cmd.cpp Commands of the banks.
 *
 * The command validates through the same quote a window or an AI sees (bank_func.h) and changes
 * state only when executing. Money moves through the ledger (the Crown principal through upstream's
 * loan command) inside the execution, so the command returns a zero cost.
 */

#include "../stdafx.h"
#include "bank_base.h"
#include "bank_cmd.h"

#include "../command_func.h"
#include "../company_base.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Turn a refused quote into the command's error.
 * @param quote The refused quote.
 * @param company The company.
 * @param lender The bank.
 * @return The error, with the amount the message names.
 */
static CommandCost MakeBankError(const BankQuote &quote, CompanyID company, Lender lender)
{
	switch (quote.refusal) {
		case BankRefusal::LoanStep: return CommandCostWithParam(STR_ERROR_BANK_LOAN_STEP, LOAN_INTERVAL);
		case BankRefusal::MaximumLoan: return CommandCostWithParam(STR_ERROR_MAXIMUM_PERMITTED_LOAN, Company::IsValidID(company) ? Company::Get(company)->GetMaxLoan() : Money{0});
		case BankRefusal::NotEnoughCash: return CommandCostWithParam(STR_ERROR_CURRENCY_REQUIRED, -quote.cash);
		case BankRefusal::AboveLimit: {
			const BankFacilityTerms terms = GetBankFacilityTerms(company, lender, StockQueryBasis::Now);
			return CommandCostWithParam(STR_ERROR_BANK_ABOVE_LIMIT, terms.available);
		}
		default: return CommandCost(GetBankRefusalMessage(quote.refusal));
	}
}

/**
 * Draw on or repay a facility of the current company at a bank. Repayments pay overdue amounts
 * first. The Crown Savings Bank's facility is upstream's loan, moved by upstream's loan command with
 * upstream's rules (steps of LOAN_INTERVAL, upstream's maximum loan).
 * @param flags Type of operation.
 * @param action Draw or repay.
 * @param lender The bank.
 * @param amount The principal; positive.
 * @return The cost of this operation (always zero; money moves through the ledger) or an error.
 */
CommandCost CmdBankFacility(DoCommandFlags flags, BankAction action, Lender lender, Money amount)
{
	const BankQuote quote = QuoteBankAction(_current_company, lender, action, amount, StockQueryBasis::Now);
	if (!quote.IsAllowed()) return MakeBankError(quote, _current_company, lender);

	if (flags.Test(DoCommandFlag::Execute)) ExecuteBankAction(_current_company, lender, action, amount);
	return CommandCost(EXPENSES_OTHER);
}
