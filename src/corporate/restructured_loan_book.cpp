/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file restructured_loan_book.cpp Every term loan a restructuring left, as a self-contained model. */

#include "../stdafx.h"
#include "restructured_loan_book.h"
#include "bank_calc.h"

#include "../safeguards.h"

/**
 * Get the party of a creditor of a cash flow.
 * @param creditor The creditor.
 * @return The party: a company's cash, a bank or the public.
 */
static DebtParty GetCreditorParty(const Creditor &creditor)
{
	switch (creditor.kind) {
		case CreditorKind::Company: return DebtParty::Company;
		case CreditorKind::Bank: return DebtParty::Bank;
		default: return DebtParty::Public;
	}
}

/**
 * Add the two sides of a payment from the debtor of a restructured loan to one of its creditors to a
 * settlement. The debtor books interest as an expense (LoanInterestPaid) and principal as restructuring;
 * a lending company receives interest as capital (as on its other loans) and principal as restructuring.
 * @param loan The loan.
 * @param share The creditor's share.
 * @param amount What is paid; nothing for zero.
 * @param interest Whether it is interest or principal.
 * @param settlement The settlement.
 */
void AddRestructuredPayment(const RestructuredLoan &loan, const RestructuredShare &share, Money amount, bool interest, DebtSettlement &settlement)
{
	if (amount <= 0) return;
	AddDebtFlow(settlement, DebtParty::Company, loan.debtor, interest ? LedgerCategory::LoanInterestPaid : LedgerCategory::Restructuring, -amount);
	const DebtParty party = GetCreditorParty(share.creditor);
	const LedgerCategory category = party != DebtParty::Company ? LedgerCategory::End : (interest ? LedgerCategory::LoanInterestReceived : LedgerCategory::Restructuring);
	AddDebtFlow(settlement, party, party == DebtParty::Company ? share.creditor.company : CompanyID::Invalid(), category, amount);
}

/** Drop every loan. */
void RestructuredLoanBook::Clear()
{
	this->loans.clear();
	this->next_id = DEBT_FIRST_ID;
}

/**
 * Find a loan.
 * @param id The loan.
 * @return The loan, or nullptr.
 */
const RestructuredLoan *RestructuredLoanBook::Find(uint32_t id) const
{
	for (const RestructuredLoan &loan : this->loans) {
		if (loan.id == id) return &loan;
	}
	return nullptr;
}

/**
 * Find a loan for changing it.
 * @param id The loan.
 * @return The loan, or nullptr.
 */
RestructuredLoan *RestructuredLoanBook::FindMutable(uint32_t id)
{
	for (RestructuredLoan &loan : this->loans) {
		if (loan.id == id) return &loan;
	}
	return nullptr;
}

/**
 * Get what a company owes on its restructured loans.
 * @param debtor The company.
 * @return The principal, unpaid interest included.
 */
Money RestructuredLoanBook::GetOwed(CompanyID debtor) const
{
	Money owed = 0;
	for (const RestructuredLoan &loan : this->loans) {
		if (loan.debtor == debtor) owed += loan.GetPrincipal();
	}
	return owed;
}

/**
 * Get what is overdue on a company's restructured loans.
 * @param debtor The company.
 * @return The arrears.
 */
Money RestructuredLoanBook::GetArrears(CompanyID debtor) const
{
	Money arrears = 0;
	for (const RestructuredLoan &loan : this->loans) {
		if (loan.debtor == debtor) arrears += loan.GetArrears();
	}
	return arrears;
}

/**
 * Get what a loan owes one creditor.
 * @param id The loan.
 * @param creditor The creditor.
 * @return The principal of its shares; zero when it has none.
 */
Money RestructuredLoanBook::GetOwedTo(uint32_t id, const Creditor &creditor) const
{
	const RestructuredLoan *loan = this->Find(id);
	if (loan == nullptr) return 0;
	Money owed = 0;
	for (const RestructuredShare &share : loan->shares) {
		if (share.creditor == creditor) owed += share.principal;
	}
	return owed;
}

/**
 * Add a company's restructured loans to its list of debts, for its balance sheet: one position per loan.
 * @param debtor The company.
 * @param positions The list to append to.
 */
void RestructuredLoanBook::AddPositions(CompanyID debtor, std::vector<DebtPosition> &positions) const
{
	for (const RestructuredLoan &loan : this->loans) {
		if (loan.debtor != debtor) continue;
		DebtPosition position;
		position.kind = DebtKind::Restructured;
		position.id = loan.id;
		position.principal = loan.GetPrincipal();
		position.arrears = loan.GetArrears();
		position.rate = loan.rate;
		positions.push_back(position);
	}
}

/**
 * Make a restructured loan; the court has computed the shares and moves nothing (the loan replaces claims).
 * @param debtor The company that owes it.
 * @param shares The creditors' shares; those with nothing owed are left out.
 * @param terms The rate, the payment holiday and the number of installments.
 * @param context The date and the calendar.
 * @return The loan's number; zero when no share is owed anything.
 */
uint32_t RestructuredLoanBook::Make(CompanyID debtor, std::vector<RestructuredShare> shares, const RestructuredLoanTerms &terms, const CreditContext &context)
{
	std::erase_if(shares, [](const RestructuredShare &share) { return share.principal <= 0; });
	if (shares.empty()) return 0;
	assert(context.month_start != nullptr);
	RestructuredLoan loan;
	loan.id = this->next_id++;
	loan.debtor = debtor;
	loan.start = context.today;
	loan.first_payment = context.month_start(context.today, terms.holiday_months + 1u);
	loan.maturity = context.month_start(context.today, terms.holiday_months + std::max<uint>(terms.installments, 1));
	loan.rate = terms.rate;
	loan.shares = std::move(shares);
	for (RestructuredShare &share : loan.shares) share.arrears = 0;
	this->loans.push_back(std::move(loan));
	return this->loans.back().id;
}

/**
 * Check an early repayment by the debtor: overdue amounts first, then every creditor in proportion.
 * @param debtor The repaying company.
 * @param id The loan.
 * @param amount What it repays.
 * @param available_cash Cash it may spend.
 * @return The quote.
 */
RestructuredLoanQuote RestructuredLoanBook::QuoteRepay(CompanyID debtor, uint32_t id, Money amount, Money available_cash) const
{
	const RestructuredLoan *loan = this->Find(id);
	if (loan == nullptr || loan->debtor != debtor) return RestructuredLoanQuote::Refused(DebtRefusal::UnknownRestructuredLoan);
	if (amount <= 0) return RestructuredLoanQuote::Refused(DebtRefusal::InvalidAmount);
	RestructuredLoanQuote quote;
	quote.owed = loan->GetPrincipal();
	if (quote.owed <= 0) return RestructuredLoanQuote::Refused(DebtRefusal::NothingToRepay);
	if (amount > quote.owed) return RestructuredLoanQuote::Refused(DebtRefusal::RepayTooMuch);
	quote.amount = amount;
	quote.cash = -amount;
	if (available_cash < amount) quote.refusal = DebtRefusal::NotEnoughCash;
	return quote;
}

/**
 * Repay a restructured loan early, as quoted: the overdue amounts of every creditor first, in
 * proportion, then the principal of every creditor, in proportion.
 * @param debtor The repaying company.
 * @param id The loan.
 * @param amount What it repays.
 * @param available_cash Cash it may spend.
 * @param settlement The settlement to add the payments and the event to.
 */
void RestructuredLoanBook::ExecuteRepay(CompanyID debtor, uint32_t id, Money amount, Money available_cash, DebtSettlement &settlement)
{
	if (!this->QuoteRepay(debtor, id, amount, available_cash).IsAllowed()) return;
	RestructuredLoan &loan = *this->FindMutable(id);

	std::vector<Money> overdue;
	for (const RestructuredShare &share : loan.shares) overdue.push_back(share.arrears);
	const std::vector<Money> to_arrears = DistributeProRata(amount, overdue);
	Money left = amount;
	for (size_t i = 0; i < loan.shares.size(); i++) {
		RestructuredShare &share = loan.shares[i];
		share.arrears -= to_arrears[i];
		share.principal -= to_arrears[i];
		AddRestructuredPayment(loan, share, to_arrears[i], false, settlement);
		left -= to_arrears[i];
	}
	std::vector<Money> principal;
	for (const RestructuredShare &share : loan.shares) principal.push_back(share.principal);
	const std::vector<Money> to_principal = DistributeProRata(left, principal);
	for (size_t i = 0; i < loan.shares.size(); i++) {
		loan.shares[i].principal -= to_principal[i];
		AddRestructuredPayment(loan, loan.shares[i], to_principal[i], false, settlement);
	}
	if (loan.GetArrears() <= 0) loan.arrears_months = 0;
	AddDebtEvent(settlement, {DebtEventKind::RestructuredLoanRepaid, debtor, CompanyID::Invalid(), Lender::End, id, amount, {}});
}

/**
 * Pay one creditor of a restructured loan from proceeds the debtor received (a court's cash sweep, a
 * liquidation's waterfall), overdue amounts first, without the checks of a repayment.
 * @param id The loan.
 * @param creditor The creditor.
 * @param amount What is to be paid; at most what is owed to it is taken.
 * @param settlement The settlement to add the payment to.
 * @return What was paid.
 */
Money RestructuredLoanBook::Recover(uint32_t id, const Creditor &creditor, Money amount, DebtSettlement &settlement)
{
	RestructuredLoan *loan = this->FindMutable(id);
	if (loan == nullptr) return 0;
	Money paid = 0;
	for (RestructuredShare &share : loan->shares) {
		if (!(share.creditor == creditor)) continue;
		const Money part = std::min(std::max<Money>(amount - paid, 0), share.principal);
		if (part <= 0) continue;
		share.arrears -= std::min(share.arrears, part);
		share.principal -= part;
		AddRestructuredPayment(*loan, share, part, false, settlement);
		paid += part;
	}
	if (loan->GetArrears() <= 0) loan->arrears_months = 0;
	return paid;
}

/**
 * End one creditor's share of a restructured loan: a court settled it (paid, converted or wrote it
 * off). The loan ends with its last share.
 * @param id The loan.
 * @param creditor The creditor.
 * @return What was owed to it.
 */
Money RestructuredLoanBook::EndShare(uint32_t id, const Creditor &creditor)
{
	RestructuredLoan *loan = this->FindMutable(id);
	if (loan == nullptr) return 0;
	Money owed = 0;
	for (const RestructuredShare &share : loan->shares) {
		if (share.creditor == creditor) owed += share.principal;
	}
	std::erase_if(loan->shares, [&creditor](const RestructuredShare &share) { return share.creditor == creditor; });
	if (loan->shares.empty()) std::erase_if(this->loans, [id](const RestructuredLoan &l) { return l.id == id; });
	return owed;
}

/**
 * Serve one loan for the month that ended: what is overdue, the month's interest and, after the payment
 * holiday, an equal part of the principal, every creditor in proportion to what it is due, from the
 * debtor's available cash. The holiday spares the principal, not the interest: a year without interest
 * would hand the creditors' money to the old shareholders and make the probation's earnings look better
 * than the business is. Unpaid interest is added to the principal; whatever is unpaid is overdue.
 * @param loan The loan.
 * @param accounts The debtor's figures; the payments are taken off them.
 * @param context The date (the first of the new month).
 * @param settlement The settlement to add to.
 * @return The interest paid, for the debtor's interest record.
 */
Money RestructuredLoanBook::ServeLoan(RestructuredLoan &loan, CompanyAccounts &accounts, const CreditContext &context, DebtSettlement &settlement)
{
	const bool holiday = context.today < loan.first_payment;
	const uint payments_left = GetRestructuredPaymentsLeft(context.today, loan.maturity);

	std::vector<Money> overdue, interest, installment, due;
	for (const RestructuredShare &share : loan.shares) {
		overdue.push_back(share.arrears);
		interest.push_back(GetMonthlyInterest(share.principal, loan.rate));
		installment.push_back(holiday ? Money{0} : GetRestructuredInstallment(share.principal - share.arrears, payments_left));
		due.push_back(overdue.back() + interest.back() + installment.back());
	}
	Money total_due = 0;
	for (const Money &amount : due) total_due += amount;
	const std::vector<Money> paid = DistributeProRata(std::min(total_due, std::max<Money>(accounts.available_cash, 0)), due);

	Money interest_paid = 0;
	Money total_paid = 0;
	Money missed = 0;
	for (size_t i = 0; i < loan.shares.size(); i++) {
		RestructuredShare &share = loan.shares[i];
		Money left = paid[i];
		total_paid += left;

		const Money to_arrears = std::min(left, overdue[i]);
		share.arrears -= to_arrears;
		share.principal -= to_arrears;
		AddRestructuredPayment(loan, share, to_arrears, false, settlement);
		left -= to_arrears;

		const Money to_interest = std::min(left, interest[i]);
		AddRestructuredPayment(loan, share, to_interest, true, settlement);
		interest_paid += to_interest;
		left -= to_interest;
		share.principal += interest[i] - to_interest;
		share.arrears += interest[i] - to_interest;

		const Money to_principal = std::min(left, installment[i]);
		share.principal -= to_principal;
		AddRestructuredPayment(loan, share, to_principal, false, settlement);
		share.arrears += installment[i] - to_principal;
		missed += due[i] - paid[i];
	}
	ApplyCashToCompanyAccounts(accounts, -total_paid);

	if (total_paid > 0) AddDebtEvent(settlement, {DebtEventKind::RestructuredLoanPaid, loan.debtor, CompanyID::Invalid(), Lender::End, loan.id, total_paid, {}});
	if (missed > 0) AddDebtEvent(settlement, {DebtEventKind::PaymentMissed, loan.debtor, CompanyID::Invalid(), Lender::End, loan.id, missed, {}});
	if (loan.GetArrears() > 0) {
		if (loan.arrears_months < UINT8_MAX) loan.arrears_months++;
	} else {
		loan.arrears_months = 0;
	}
	return interest_paid;
}

/**
 * Serve a company's restructured loans for the month that ended, in the order of their numbers.
 * Loans repaid in full stay in the book until TakeRepaid().
 * @param debtor The company.
 * @param accounts Its figures; the payments are taken off them.
 * @param context The date (the first of the new month).
 * @param settlement The settlement to add to.
 * @return The interest paid, for the debtor's interest record.
 */
Money RestructuredLoanBook::ServiceMonth(CompanyID debtor, CompanyAccounts &accounts, const CreditContext &context, DebtSettlement &settlement)
{
	Money interest = 0;
	for (RestructuredLoan &loan : this->loans) {
		if (loan.debtor == debtor) interest += this->ServeLoan(loan, accounts, context, settlement);
	}
	return interest;
}

/** Take the shares repaid in full, and the loans without shares left, out of the book. */
void RestructuredLoanBook::TakeRepaid()
{
	for (RestructuredLoan &loan : this->loans) {
		std::erase_if(loan.shares, [](const RestructuredShare &share) { return share.principal <= 0; });
	}
	std::erase_if(this->loans, [](const RestructuredLoan &loan) { return loan.shares.empty(); });
}

/**
 * A debtor merges into another company: the acquirer owes its restructured loans. A share the acquirer
 * itself held is gone (a company cannot owe itself).
 * @param from The absorbed company.
 * @param to The acquirer.
 */
void RestructuredLoanBook::ReplaceDebtor(CompanyID from, CompanyID to)
{
	for (RestructuredLoan &loan : this->loans) {
		if (loan.debtor != from) continue;
		loan.debtor = to;
		std::erase_if(loan.shares, [to](const RestructuredShare &share) { return share.creditor.kind == CreditorKind::Company && share.creditor.company == to; });
	}
	std::erase_if(this->loans, [](const RestructuredLoan &loan) { return loan.shares.empty(); });
}

/**
 * A creditor company passes its shares on: in a merger (or a sale) to the acquirer. A share in a loan
 * the acquirer owes itself is forgiven.
 * @param from The company whose shares pass on.
 * @param to The company they pass to.
 * @param settlement The settlement to add events to.
 */
void RestructuredLoanBook::ReplaceCreditor(CompanyID from, CompanyID to, DebtSettlement &settlement)
{
	for (RestructuredLoan &loan : this->loans) {
		for (RestructuredShare &share : loan.shares) {
			if (share.creditor.kind != CreditorKind::Company || share.creditor.company != from) continue;
			share.creditor.company = to;
			if (loan.debtor == to) AddDebtEvent(settlement, {DebtEventKind::LoanForgiven, loan.debtor, to, Lender::End, loan.id, share.principal, {}});
		}
		if (loan.debtor == to) std::erase_if(loan.shares, [to](const RestructuredShare &share) { return share.creditor.kind == CreditorKind::Company && share.creditor.company == to; });
	}
	std::erase_if(this->loans, [](const RestructuredLoan &loan) { return loan.shares.empty(); });
}

/**
 * A creditor company ceases to exist: its shares pass to the public, which goes on collecting them
 * (the debtor keeps owing). The caller prices them for the creditor's estate.
 * @param company The company.
 * @return Every loan in which it had a share, with what was owed to it.
 */
std::vector<std::pair<uint32_t, Money>> RestructuredLoanBook::SellCreditor(CompanyID company)
{
	std::vector<std::pair<uint32_t, Money>> sold;
	for (RestructuredLoan &loan : this->loans) {
		Money owed = 0;
		for (RestructuredShare &share : loan.shares) {
			if (share.creditor.kind != CreditorKind::Company || share.creditor.company != company) continue;
			owed += share.principal;
			share.creditor = {CreditorKind::Public, Lender::End, CompanyID::Invalid()};
		}
		if (owed > 0) sold.emplace_back(loan.id, owed);
	}
	return sold;
}

/**
 * A debtor ceases to exist and nobody took over its debts: its restructured loans are written off.
 * @param company The company.
 * @param settlement The settlement to add events to.
 */
void RestructuredLoanBook::WriteOffDebtor(CompanyID company, DebtSettlement &settlement)
{
	for (const RestructuredLoan &loan : this->loans) {
		if (loan.debtor != company) continue;
		for (const RestructuredShare &share : loan.shares) {
			AddDebtEvent(settlement, {DebtEventKind::DebtWrittenOff, company, share.creditor.kind == CreditorKind::Company ? share.creditor.company : CompanyID::Invalid(), share.creditor.lender, loan.id, share.principal, {}});
		}
	}
	std::erase_if(this->loans, [company](const RestructuredLoan &loan) { return loan.debtor == company; });
}

/**
 * Check every invariant of the book: numbers ascending, a valid debtor, at least one share, creditors
 * that can be owed (a bank, the public, another company), amounts not negative, arrears within the
 * principal, the schedule in order.
 * @return A description of the first broken invariant, or std::nullopt.
 */
std::optional<std::string> RestructuredLoanBook::FindInconsistency() const
{
	uint32_t previous = 0;
	for (const RestructuredLoan &loan : this->loans) {
		if (loan.id <= previous || loan.id >= this->next_id) return fmt::format("restructured loan {}: number out of order", loan.id);
		previous = loan.id;
		if (loan.debtor >= MAX_COMPANIES) return fmt::format("restructured loan {}: invalid debtor", loan.id);
		if (loan.shares.empty()) return fmt::format("restructured loan {}: no creditors", loan.id);
		if (loan.rate < 0 || loan.first_payment <= loan.start || loan.maturity < loan.first_payment) return fmt::format("restructured loan {}: rate or schedule", loan.id);
		for (const RestructuredShare &share : loan.shares) {
			if (share.principal < 0 || share.arrears < 0 || share.arrears > share.principal) return fmt::format("restructured loan {}: principal {}, arrears {}", loan.id, share.principal, share.arrears);
			switch (share.creditor.kind) {
				case CreditorKind::Bank:
					if (share.creditor.lender >= Lender::End) return fmt::format("restructured loan {}: invalid bank", loan.id);
					break;
				case CreditorKind::Company:
					if (share.creditor.company >= MAX_COMPANIES || share.creditor.company == loan.debtor) return fmt::format("restructured loan {}: invalid creditor company", loan.id);
					break;
				case CreditorKind::Public:
					break;
				default:
					return fmt::format("restructured loan {}: invalid creditor", loan.id);
			}
		}
	}
	return std::nullopt;
}
