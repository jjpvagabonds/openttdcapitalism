/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file bank_base.h State of the banks and the shell around the credit market.
 *
 * Only the banks' own files (shell, commands, queries, console, newspaper, savegame) use this
 * header; other systems use bank_func.h and credit_func.h. The shell gathers a company's figures
 * into #CompanyAccounts for the model (credit_market.h) and applies the model's settlements:
 * interest and principal through the ledger (the Crown loan through upstream's loan commands), the
 * credit events in the log and the newspaper (bank_news.cpp).
 */

#ifndef BANK_BASE_H
#define BANK_BASE_H

#include "bank_func.h"
#include "corporate_subsystem.h"
#include "credit_func.h"
#include "credit_market.h"

/** The banks of the game. */
extern CreditMarket _credit_market;

/** Lifecycle and periodic callbacks of the banks. */
extern const CorporateSubsystem _bank_subsystem;

CompanyAccounts GatherBaseCompanyAccounts(CompanyID company, const CompanyFundamentals &fundamentals);
CompanyAccounts GatherBaseCompanyAccounts(CompanyID company, StockQueryBasis basis);
CompanyAccounts GatherCompanyAccounts(CompanyID company, const CompanyFundamentals &fundamentals);
CompanyAccounts GatherCompanyAccounts(CompanyID company, StockQueryBasis basis);
CreditContext GetCreditContext();
BankRefusal CheckBankActor(CompanyID company);
BankRequest MakeBankRequest(CompanyID company, Lender lender, BankAction action, Money amount, StockQueryBasis basis);
void ExecuteBankAction(CompanyID company, Lender lender, BankAction action, Money amount);
void ApplyBankSettlement(const BankSettlement &settlement);
void ReviewCrownBorrowing(CompanyID company);
void InvalidateCreditWindows(int data);
void InvalidateCompanyCreditWindows(CompanyID company);

void RegisterBankConsoleCommands();

/* The newspaper (bank_news.cpp): local display, nothing of it is saved. */
void AnnounceCreditEvent(const CreditEvent &event);

/** Number of sample items of PostCreditNewsSample(). */
static constexpr uint CREDIT_NEWS_SAMPLES = 5;
void PostCreditNewsSample(uint sample);

#endif /* BANK_BASE_H */
