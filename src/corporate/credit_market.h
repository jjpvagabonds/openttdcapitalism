/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file credit_market.h The banks and the credit ratings as a self-contained domain model.
 *
 * #CreditMarket keeps every company's facilities at the three banks, its interest record and its
 * credit rating. It knows nothing of the game: a company's figures (#CompanyAccounts), the climate
 * and the date (#CreditContext) are passed in, and every operation returns a #BankSettlement with
 * the cash flows the caller books and the credit events it announces. The model applies its own part
 * (principal, arrears, lines, ratings) itself.
 *
 * Draws and repayments come as a pair: Quote() checks and prices one without changing anything, and
 * Execute() applies exactly that quote. A command's test run is the quote; its execution the
 * execution of the same request, so the test run always predicts the result.
 *
 * The company's other creditors (bondholders, lending companies) are the debt market's
 * (debt_market.h): their debts, the loans a company made and the collateral pledged to each bank come
 * in with the accounts (CompanyAccounts::other_debts, receivables, collateral), so the balance sheet,
 * the rating, the limits and the one record of arrears see them. The debt market runs the monthly
 * work around them: ServiceMonth() (the banks first), the bonds and loans, then CloseMonth().
 */

#ifndef CREDIT_MARKET_H
#define CREDIT_MARKET_H

#include "bank_calc.h"
#include "corporate_company_state.h"

/** The credit market: every company's bank facilities, interest record and credit rating. */
class CreditMarket {
public:
	CompanyStateTable<CompanyCredit> companies; ///< Every company. Change only through the operations below; the savegame code loads it directly.

	void Clear();
	void AddCompany(CompanyID company);
	bool HasCompany(CompanyID company) const;
	const CompanyCredit &Get(CompanyID company) const;

	CompanyBalanceSheet GetBalanceSheet(CompanyID company, const CompanyAccounts &accounts) const;
	CreditAssessmentInputs GetAssessmentInputs(CompanyID company, const CompanyAccounts &accounts, const CreditContext &context) const;
	Money GetBorrowingCapacity(CompanyID company, const CompanyBalanceSheet &sheet, const CompanyAccounts &accounts, const CreditContext &context) const;
	Money GetBankDebt(CompanyID company) const;
	Money GetArrears(CompanyID company) const;
	bool IsInArrears(CompanyID company) const;
	Money GetMonthlyInterest(CompanyID company, const CompanyAccounts &accounts) const;
	void RecordInterestPaid(CompanyID company, Money amount);

	BankFacilityTerms GetFacilityTerms(CompanyID company, Lender lender, const CompanyAccounts &accounts, const CreditContext &context) const;
	BankQuote Quote(const BankRequest &request) const;
	BankSettlement Execute(const BankRequest &request);
	BankPreview Preview(const BankRequest &request) const;
	BankSettlement Recover(CompanyID company, Lender lender, Money amount);
	void ReviewArrears(CompanyID company, const CompanyAccounts &accounts, const CreditContext &context, BankSettlement &settlement);

	void AccrueDay(CompanyID company, Money crown_loan, Money overdraft);
	BankSettlement RunMonth(CompanyID company, CompanyAccounts accounts, const CreditContext &context, uint days_in_month, bool new_quarter);
	void ServiceMonth(CompanyID company, CompanyAccounts &accounts, uint days_in_month, bool new_quarter, BankSettlement &settlement);
	void CloseMonth(CompanyID company, const CompanyAccounts &accounts, const CreditContext &context, BankSettlement &settlement);
	BankSettlement RunQuarter(CompanyID company, const CompanyAccounts &accounts, const CreditContext &context);
	BankSettlement Rate(CompanyID company, const CompanyAccounts &accounts, const CreditContext &context, CreditReviewKind kind);
	void Reprice(CompanyID company, const CreditContext &context);

	void TransferDebts(CompanyID from, CompanyID to);
	BankSettlement WriteOff(CompanyID company);
	void RemoveCompany(CompanyID company);

	/* The insolvency court's part (insolvency_court.h). */
	Money EndFacility(CompanyID company, Lender lender);
	void SetCourtOrder(CompanyID company, CourtRestriction court, CreditGrade ceiling, const CompanyAccounts &accounts, const CreditContext &context, BankSettlement &settlement);
	void RestartRecord(CompanyID company, const CompanyAccounts &accounts, const CreditContext &context, BankSettlement &settlement);

	std::optional<std::string> FindInconsistency() const;

private:
	CompanyCredit &GetMutable(CompanyID company);
	BankLimit GetLimit(const CompanyCredit &credit, Lender lender, const CompanyBalanceSheet &sheet, const CompanyAccounts &accounts, const CreditContext &context) const;
	BankRefusal GetDrawEligibility(const CompanyCredit &credit, Lender lender, const BankLimit &limit, const CompanyAccounts &accounts) const;
	BankQuote QuoteDraw(const BankRequest &request) const;
	BankQuote QuoteRepay(const BankRequest &request) const;
	BankSettlement Apply(const BankRequest &request, const BankQuote &quote);
	void Review(CompanyID company, const CompanyAccounts &accounts, const CreditContext &context, CreditReviewKind kind, BankSettlement &settlement);
	void CheckCovenants(CompanyID company, const CompanyBalanceSheet &sheet, BankSettlement &settlement);
	void ChargeInterest(CompanyID company, CompanyAccounts &accounts, uint days_in_month, BankSettlement &settlement);
	void CollectDue(CompanyID company, CompanyAccounts &accounts, BankSettlement &settlement);
	bool UpdateArrears(CompanyID company, bool in_arrears, bool new_month, bool material, const CreditContext &context, BankSettlement &settlement);
	void ReviewLines(CompanyID company, const CompanyAccounts &accounts, const CreditContext &context, BankSettlement &settlement);
};

#endif /* CREDIT_MARKET_H */
