/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file company_loan_book.cpp Every loan between companies, as a self-contained model. */

#include "../stdafx.h"
#include "company_loan_book.h"
#include "bank_calc.h"

#include "../safeguards.h"

/**
 * Add the two sides of a payment from a borrower to its lender to a settlement.
 * @param loan The loan.
 * @param amount What the borrower pays; nothing for zero.
 * @param interest Whether it is interest (booked as such on both sides) or principal.
 * @param settlement The settlement.
 */
static void AddLoanPayment(const CompanyLoan &loan, Money amount, bool interest, DebtSettlement &settlement)
{
	AddDebtFlow(settlement, DebtParty::Company, loan.borrower, interest ? LedgerCategory::LoanInterestPaid : LedgerCategory::CompanyLoans, -amount);
	if (loan.IsHeldByPublic()) {
		/* Its lender ceased to exist and the public bought the loan (CompanyLoanBook::SellLender()). */
		AddDebtFlow(settlement, DebtParty::Public, CompanyID::Invalid(), LedgerCategory::End, amount);
		return;
	}
	AddDebtFlow(settlement, DebtParty::Company, loan.lender, interest ? LedgerCategory::LoanInterestReceived : LedgerCategory::CompanyLoans, amount);
}

/**
 * Pay a lender from the borrower's available cash, as far as it covers what is due.
 * @param loan The loan.
 * @param due What is due.
 * @param interest Whether it is interest or principal.
 * @param accounts The borrower's figures; the payment is taken off them.
 * @param settlement The settlement.
 * @return What was paid.
 */
static Money PayLender(const CompanyLoan &loan, Money due, bool interest, CompanyAccounts &accounts, DebtSettlement &settlement)
{
	const Money paid = std::min(std::max<Money>(due, 0), std::max<Money>(accounts.available_cash, 0));
	if (paid <= 0) return 0;
	AddLoanPayment(loan, paid, interest, settlement);
	ApplyCashToCompanyAccounts(accounts, -paid);
	return paid;
}

/** Drop every loan. */
void CompanyLoanBook::Clear()
{
	this->loans.clear();
	this->next_id = DEBT_FIRST_ID;
}

/**
 * Find a loan.
 * @param id The loan.
 * @return The loan, or nullptr.
 */
const CompanyLoan *CompanyLoanBook::Find(uint32_t id) const
{
	for (const CompanyLoan &loan : this->loans) {
		if (loan.id == id) return &loan;
	}
	return nullptr;
}

/**
 * Find a loan for changing it.
 * @param id The loan.
 * @return The loan, or nullptr.
 */
CompanyLoan *CompanyLoanBook::FindMutable(uint32_t id)
{
	for (CompanyLoan &loan : this->loans) {
		if (loan.id == id) return &loan;
	}
	return nullptr;
}

/**
 * Get what a company owes other companies.
 * @param borrower The company.
 * @return The principal of its loans, unpaid interest included.
 */
Money CompanyLoanBook::GetOwed(CompanyID borrower) const
{
	Money owed = 0;
	for (const CompanyLoan &loan : this->loans) {
		if (loan.borrower == borrower) owed += loan.principal;
	}
	return owed;
}

/**
 * Get what a company owes other companies that is overdue.
 * @param borrower The company.
 * @return The arrears of its loans.
 */
Money CompanyLoanBook::GetArrears(CompanyID borrower) const
{
	Money arrears = 0;
	for (const CompanyLoan &loan : this->loans) {
		if (loan.borrower == borrower) arrears += loan.arrears;
	}
	return arrears;
}

/**
 * Add a company's loans from other companies to its list of debts, for its balance sheet.
 * @param borrower The company.
 * @param positions The list to append to, one position per loan.
 */
void CompanyLoanBook::AddPositions(CompanyID borrower, std::vector<DebtPosition> &positions) const
{
	for (const CompanyLoan &loan : this->loans) {
		if (loan.borrower != borrower) continue;
		DebtPosition position;
		position.kind = DebtKind::CompanyLoan;
		position.id = loan.id;
		position.creditor = loan.lender;
		position.principal = loan.principal;
		position.arrears = loan.arrears;
		position.rate = loan.rate;
		positions.push_back(position);
	}
}

/**
 * Make a loan; the debt market has checked the offer and moves the money.
 * @param lender Who lends.
 * @param borrower Who borrows.
 * @param terms The terms.
 * @param context The date and the calendar.
 * @return The loan's number.
 */
uint32_t CompanyLoanBook::Make(CompanyID lender, CompanyID borrower, const CompanyLoanTerms &terms, const CreditContext &context)
{
	assert(context.month_start != nullptr);
	CompanyLoan loan;
	loan.id = this->next_id++;
	loan.lender = lender;
	loan.borrower = borrower;
	loan.principal = terms.principal;
	loan.rate = terms.rate;
	loan.start = context.today;
	loan.maturity = context.month_start(context.today, terms.term_months);
	loan.keep_collateral = terms.keep_collateral;
	this->loans.push_back(loan);
	return loan.id;
}

/**
 * Check and price a repayment by the borrower: overdue amounts are repaid first; a repayment in full
 * settles the interest accrued this month with it, so nothing is left owing.
 * @param borrower The repaying company.
 * @param id The loan.
 * @param amount The principal to repay.
 * @param available_cash Cash the borrower may spend.
 * @param context The date (days of the month so far).
 * @return The quote; CompanyLoanQuote::owed is what is owed before.
 */
CompanyLoanQuote CompanyLoanBook::QuoteRepay(CompanyID borrower, uint32_t id, Money amount, Money available_cash, const CreditContext &context) const
{
	const CompanyLoan *loan = this->Find(id);
	if (loan == nullptr) return CompanyLoanQuote::Refused(DebtRefusal::UnknownLoan);
	if (loan->borrower != borrower) return CompanyLoanQuote::Refused(DebtRefusal::NotBorrower);
	if (amount <= 0) return CompanyLoanQuote::Refused(DebtRefusal::InvalidAmount);
	if (loan->principal <= 0) return CompanyLoanQuote::Refused(DebtRefusal::NothingToRepay);
	if (amount > loan->principal) return CompanyLoanQuote::Refused(DebtRefusal::RepayTooMuch);

	CompanyLoanQuote quote;
	quote.lender = loan->lender;
	quote.borrower = loan->borrower;
	quote.amount = amount;
	quote.owed = loan->principal;
	quote.maturity = loan->maturity;
	quote.terms.rate = loan->rate;
	quote.monthly_interest = GetMonthlyInterest(loan->principal - amount, loan->rate);
	if (amount == loan->principal) quote.interest = GetMonthInterest(loan->balance_days, loan->rate, context.days_in_month);
	quote.cash = -(amount + quote.interest);
	if (available_cash < amount + quote.interest) quote.refusal = DebtRefusal::NotEnoughCash;
	return quote;
}

/**
 * Repay a loan exactly as quoted.
 * @param borrower The repaying company.
 * @param id The loan.
 * @param amount The principal to repay.
 * @param available_cash Cash the borrower may spend.
 * @param context The date.
 * @param settlement The settlement to add the payments and the event to.
 * @return The interest paid with it, for the borrower's interest record.
 */
Money CompanyLoanBook::ExecuteRepay(CompanyID borrower, uint32_t id, Money amount, Money available_cash, const CreditContext &context, DebtSettlement &settlement)
{
	const CompanyLoanQuote quote = this->QuoteRepay(borrower, id, amount, available_cash, context);
	assert(quote.IsAllowed());
	if (!quote.IsAllowed()) return 0;

	CompanyLoan &loan = *this->FindMutable(id);
	loan.arrears -= std::min(loan.arrears, amount);
	loan.principal -= amount;
	if (loan.arrears <= 0) loan.arrears_months = 0;
	if (quote.interest > 0) loan.balance_days = 0;
	AddLoanPayment(loan, amount, false, settlement);
	AddLoanPayment(loan, quote.interest, true, settlement);
	AddDebtEvent(settlement, {DebtEventKind::LoanRepaid, borrower, loan.lender, Lender::End, id, amount, {}});
	return quote.interest;
}

/**
 * Pay a lender what the sale of the collateral brought: the borrower, who received the proceeds, pays
 * them on, overdue amounts first, without the checks of a repayment (the money is earmarked).
 * @param id The loan.
 * @param amount What the sale brought for the lender; at most what is owed is taken.
 * @param settlement The settlement to add the payment to.
 * @return What was paid.
 */
Money CompanyLoanBook::Recover(uint32_t id, Money amount, DebtSettlement &settlement)
{
	CompanyLoan *loan = this->FindMutable(id);
	if (loan == nullptr) return 0;
	const Money paid = std::min(std::max<Money>(amount, 0), loan->principal);
	if (paid <= 0) return 0;
	loan->arrears -= std::min(loan->arrears, paid);
	loan->principal -= paid;
	if (loan->arrears <= 0) loan->arrears_months = 0;
	AddLoanPayment(*loan, paid, false, settlement);
	return paid;
}

/**
 * Settle what a lender recovered by keeping seized collateral: the debt falls by the collateral's value,
 * overdue amounts first; no money moves.
 * @param id The loan.
 * @param value What the kept collateral is worth.
 * @return How much the debt fell.
 */
Money CompanyLoanBook::ReduceByCollateral(uint32_t id, Money value)
{
	CompanyLoan *loan = this->FindMutable(id);
	if (loan == nullptr) return 0;
	const Money reduced = std::min(std::max<Money>(value, 0), loan->principal);
	loan->arrears -= std::min(loan->arrears, reduced);
	loan->principal -= reduced;
	if (loan->arrears <= 0) loan->arrears_months = 0;
	return reduced;
}

/** Add a day's principal of every loan to its interest accrual: interest is charged on the average daily balance. */
void CompanyLoanBook::AccrueDay(CompanyMask stayed)
{
	for (CompanyLoan &loan : this->loans) {
		if (loan.borrower < MAX_COMPANIES && stayed.Test(loan.borrower)) continue;
		loan.balance_days += loan.principal;
	}
}

/**
 * Serve one loan for the month that ended: the month's interest, the principal if it is due today,
 * and the arrears, from the borrower's available cash. Unpaid interest is added to the principal; what
 * is unpaid is overdue.
 * @param loan The loan.
 * @param accounts The borrower's figures; the payments are taken off them.
 * @param context The date (the first of the new month).
 * @param days_in_month Days of the month that ended.
 * @param settlement The settlement to add to.
 * @return The interest paid, for the borrower's interest record.
 */
Money CompanyLoanBook::ServeLoan(CompanyLoan &loan, CompanyAccounts &accounts, const CreditContext &context, uint days_in_month, DebtSettlement &settlement)
{
	const Money interest = GetMonthInterest(loan.balance_days, loan.rate, days_in_month);
	loan.balance_days = 0;
	const Money interest_paid = PayLender(loan, interest, true, accounts, settlement);
	if (interest_paid > 0) AddDebtEvent(settlement, {DebtEventKind::LoanInterestPaid, loan.borrower, loan.lender, Lender::End, loan.id, interest_paid, {}});
	if (interest > interest_paid) {
		loan.principal += interest - interest_paid;
		loan.arrears += interest - interest_paid;
		AddDebtEvent(settlement, {DebtEventKind::PaymentMissed, loan.borrower, loan.lender, Lender::End, loan.id, interest - interest_paid, {}});
	}

	if (context.today >= loan.maturity) {
		const Money due = loan.principal - loan.arrears;
		const Money repaid = PayLender(loan, due, false, accounts, settlement);
		loan.principal -= repaid;
		if (due > repaid) {
			loan.arrears += due - repaid;
			AddDebtEvent(settlement, {DebtEventKind::PaymentMissed, loan.borrower, loan.lender, Lender::End, loan.id, due - repaid, {}});
		}
	}

	const Money collected = PayLender(loan, loan.arrears, false, accounts, settlement);
	loan.principal -= collected;
	loan.arrears -= collected;
	if (collected > 0) AddDebtEvent(settlement, {DebtEventKind::OverdueCollected, loan.borrower, loan.lender, Lender::End, loan.id, collected, {}});

	if (loan.arrears > 0) {
		if (loan.arrears_months < UINT8_MAX) loan.arrears_months++;
	} else {
		loan.arrears_months = 0;
	}
	if (loan.principal <= 0) AddDebtEvent(settlement, {DebtEventKind::LoanMatured, loan.borrower, loan.lender, Lender::End, loan.id, 0, {}});
	return interest_paid;
}

/**
 * Serve a company's loans from other companies for the month that ended, in the order of their
 * numbers, after the banks and the bondholders: loans between companies rank last for the cash.
 * Loans repaid in full stay in the book until TakeRepaid(), so their liens can be released.
 * @param borrower The company.
 * @param accounts Its figures; the payments are taken off them.
 * @param context The date (the first of the new month).
 * @param days_in_month Days of the month that ended.
 * @param settlement The settlement to add to.
 * @return The interest paid, for the borrower's interest record.
 */
Money CompanyLoanBook::ServiceMonth(CompanyID borrower, CompanyAccounts &accounts, const CreditContext &context, uint days_in_month, DebtSettlement &settlement)
{
	Money interest = 0;
	for (CompanyLoan &loan : this->loans) {
		if (loan.borrower == borrower) interest += this->ServeLoan(loan, accounts, context, days_in_month, settlement);
	}
	return interest;
}

/**
 * Take the loans repaid in full out of the book.
 * @return Their numbers, ascending; the debt market releases their liens.
 */
std::vector<uint32_t> CompanyLoanBook::TakeRepaid()
{
	std::vector<uint32_t> repaid;
	for (const CompanyLoan &loan : this->loans) {
		if (loan.principal <= 0) repaid.push_back(loan.id);
	}
	std::erase_if(this->loans, [](const CompanyLoan &loan) { return loan.principal <= 0; });
	return repaid;
}

/**
 * A company's loans pass to another company: in a merger the acquirer lends and borrows where the
 * absorbed company did; in a bankruptcy sale the buyer takes over its loans to others (they are
 * assets it paid for). A loan between the two is gone: a company cannot owe itself (the receivable and
 * the debt cancel).
 * @param from The company whose loans pass on.
 * @param to The company they pass to.
 * @param lender_only Whether only the loans it made pass on (a bankruptcy sale; its debts are written off).
 * @param settlement The settlement to add events to.
 * @return The loans that ended, ascending; the debt market releases their liens.
 */
std::vector<uint32_t> CompanyLoanBook::ReplaceCompany(CompanyID from, CompanyID to, bool lender_only, DebtSettlement &settlement)
{
	std::vector<uint32_t> ended;
	for (CompanyLoan &loan : this->loans) {
		if (loan.lender == from) loan.lender = to;
		if (!lender_only && loan.borrower == from) loan.borrower = to;
		if (loan.lender == loan.borrower) {
			AddDebtEvent(settlement, {DebtEventKind::LoanForgiven, loan.borrower, loan.lender, Lender::End, loan.id, loan.principal, {}});
			ended.push_back(loan.id);
		}
	}
	std::erase_if(this->loans, [](const CompanyLoan &loan) { return loan.lender == loan.borrower; });
	return ended;
}

/**
 * A company ceases to exist without anybody taking over its debts: what it owes other companies is
 * written off, and its lenders lose it.
 * @param company The company.
 * @param settlement The settlement to add events to.
 * @return The loans that ended, ascending; the debt market settles their liens.
 */
std::vector<uint32_t> CompanyLoanBook::WriteOffBorrower(CompanyID company, DebtSettlement &settlement)
{
	std::vector<uint32_t> ended;
	for (const CompanyLoan &loan : this->loans) {
		if (loan.borrower != company) continue;
		AddDebtEvent(settlement, {DebtEventKind::DebtWrittenOff, loan.borrower, loan.lender, Lender::End, loan.id, loan.principal, {}});
		ended.push_back(loan.id);
	}
	std::erase_if(this->loans, [company](const CompanyLoan &loan) { return loan.borrower == company; });
	return ended;
}

/**
 * A company ceases to exist without anybody taking over its assets: what it lent is forgiven, and its
 * borrowers keep the money.
 * @param company The company.
 * @param settlement The settlement to add events to.
 * @return The loans that ended, ascending; the debt market releases their liens.
 */
std::vector<uint32_t> CompanyLoanBook::ForgiveLender(CompanyID company, DebtSettlement &settlement)
{
	std::vector<uint32_t> ended;
	for (const CompanyLoan &loan : this->loans) {
		if (loan.lender != company) continue;
		AddDebtEvent(settlement, {DebtEventKind::LoanForgiven, loan.borrower, loan.lender, Lender::End, loan.id, loan.principal, {}});
		ended.push_back(loan.id);
	}
	std::erase_if(this->loans, [company](const CompanyLoan &loan) { return loan.lender == company; });
	return ended;
}

/**
 * A company ceases to exist while others owe it money: its loans pass to the public, which goes on
 * collecting them on their terms (the borrowers keep owing). The caller prices them for the lender's
 * estate (a liquidation's waterfall) and settles their liens: the public auctions collateral, it keeps none.
 * @param company The lender.
 * @return The loans sold, ascending, with what was owed on each.
 */
std::vector<std::pair<uint32_t, Money>> CompanyLoanBook::SellLender(CompanyID company)
{
	std::vector<std::pair<uint32_t, Money>> sold;
	for (CompanyLoan &loan : this->loans) {
		if (loan.lender != company) continue;
		loan.lender = CompanyID::Invalid();
		loan.keep_collateral = false;
		sold.emplace_back(loan.id, loan.principal);
	}
	return sold;
}

/**
 * Check every invariant of the book: numbers ascending, distinct parties, amounts not negative,
 * arrears within the principal, a rate, a maturity after the start.
 * @return A description of the first broken invariant, or std::nullopt.
 */
std::optional<std::string> CompanyLoanBook::FindInconsistency() const
{
	uint32_t previous = 0;
	for (const CompanyLoan &loan : this->loans) {
		if (loan.id <= previous || loan.id >= this->next_id) return fmt::format("loan {}: number out of order", loan.id);
		previous = loan.id;
		if (loan.lender == loan.borrower || (loan.lender >= MAX_COMPANIES && !loan.IsHeldByPublic()) || loan.borrower >= MAX_COMPANIES) return fmt::format("loan {}: invalid parties", loan.id);
		if (loan.IsHeldByPublic() && loan.keep_collateral) return fmt::format("loan {}: the public keeps no collateral", loan.id);
		if (loan.principal < 0 || loan.arrears < 0 || loan.arrears > loan.principal || loan.balance_days < 0) return fmt::format("loan {}: principal {}, arrears {}", loan.id, loan.principal, loan.arrears);
		if (loan.rate <= 0 || loan.maturity <= loan.start) return fmt::format("loan {}: rate {} or maturity", loan.id, loan.rate.base());
	}
	return std::nullopt;
}
