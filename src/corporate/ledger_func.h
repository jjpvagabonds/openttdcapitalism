/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file ledger_func.h Functions other corporate systems use to move money and to read the ledger.
 *
 * Every fork money movement of a company goes through BookCorporateCashFlow() (or
 * TransferCorporateCash(), which is built on it), interest on bank debt through
 * BookCorporateLoanInterest(). Never change Company::money directly.
 */

#ifndef LEDGER_FUNC_H
#define LEDGER_FUNC_H

#include "../company_type.h"
#include "ledger_type.h"

void BookCorporateCashFlow(CompanyID company, LedgerCategory category, Money amount);
void TransferCorporateCash(CompanyID payer, LedgerCategory payer_category, CompanyID payee, LedgerCategory payee_category, Money amount);
void BookCorporateLoanInterest(CompanyID company, Money interest);
const LedgerBook &GetCompanyLedger(CompanyID company);

#endif /* LEDGER_FUNC_H */
