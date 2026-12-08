/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file bank_type.h Types of the banks: facilities, requests, quotes, cash flows and credit events.
 *
 * Every company has one facility at each bank (#Lender). The Crown Savings Bank's facility is
 * upstream's loan: its principal is Company::current_loan, its limit upstream's maximum loan; the
 * credit market keeps only its interest accrual and rate. The other banks' facilities are the
 * credit market's own state.
 */

#ifndef BANK_TYPE_H
#define BANK_TYPE_H

#include "credit_type.h"

/** Actions on a bank facility (#CMD_BANK_FACILITY). The numeric values are sent over the network: append only. */
enum class BankAction : uint8_t {
	Draw, ///< Borrow: draw on the facility.
	Repay, ///< Repay principal; overdue amounts are repaid first.

	End, ///< End marker.
};

/** Why a bank refuses an action. Every query that checks an action returns one; the command turns it into an error. */
enum class BankRefusal : uint8_t {
	None, ///< The action is allowed.
	BankingDisabled, ///< Banking (or the corporate layer) is switched off: only upstream's loan exists.
	InvalidCompany, ///< The company does not exist.
	InvalidLender, ///< Unknown bank.
	InvalidAction, ///< Unknown action.
	InvalidAmount, ///< The amount is zero or negative.
	LoanStep, ///< The Crown Savings Bank lends and is repaid in steps of LOAN_INTERVAL only.
	MaximumLoan, ///< The Crown Savings Bank's loan is at upstream's maximum loan.
	GradeTooLow, ///< The bank does not lend at the company's credit grade.
	InArrears, ///< The company is in arrears with a bank: no new credit until they are paid.
	LoanCalled, ///< The bank has called its loan: it lends no more until it is repaid.
	NoAssetValue, ///< The bank lends against assets, and the company has none.
	AboveLimit, ///< More than the bank lends now.
	BreachesCovenant, ///< The draw would lower the grade below the bank's covenant, which would make it call the loan.
	NothingToRepay, ///< Nothing is owed to the bank.
	RepayTooMuch, ///< More than is owed.
	NotEnoughCash, ///< The company does not have the cash to repay.
	TooMuchCash, ///< The company's cash would overflow.
	CourtOrder, ///< An insolvency court order forbids it: no borrowing or repaying in proceedings, only the Crown's working line on probation.

	End, ///< End marker.
};

/** One company's facility at one bank. Saved. */
struct BankFacility {
	Money drawn = 0; ///< Principal owed, including interest that was not paid and so was added to it. Always zero for the Crown Savings Bank, whose principal is upstream's loan.
	Money arrears = 0; ///< The part of #drawn that is overdue: unpaid interest and principal not repaid by its deadline.
	Money line = 0; ///< Committed credit line of a bank that reviews its lines (zero: no line open).
	uint8_t review_months = 0; ///< Months until the bank reviews the line; zero while no line is open.
	Money due = 0; ///< Principal that must be repaid within #due_months: the excess over a reduced line, or a called loan.
	uint8_t due_months = 0; ///< Months left to repay #due.
	bool called = false; ///< The bank has called the loan: it lends no more, and the whole loan is due.
	Money balance_days = 0; ///< Sum of the balance at the start of every day of the month (Crown: upstream's loan), for the month's interest.
	BasisPoints rate{0}; ///< Interest rate per year this month.

	/**
	 * Compare two facilities field by field.
	 * @param other The facility to compare with.
	 * @return True when both are identical.
	 */
	bool operator==(const BankFacility &other) const = default;
};

/** Everything the banks keep about one company. Saved. */
struct CompanyCredit {
	std::array<BankFacility, LENDER_COUNT> facilities{}; ///< One facility per bank, in #Lender order.
	Money overdraft_balance_days = 0; ///< Sum of the overdraft (negative available cash) at the start of every day of the month; the Crown Savings Bank charges interest on it.
	std::array<Money, CREDIT_PROFIT_QUARTERS + 1> interest_paid{}; ///< Interest paid per quarter: [0] the current quarter, [1] the last complete one, and so on; aligned with upstream's quarterly accounts.
	CreditRecord record{}; ///< The credit rating.

	/**
	 * Compare two companies' credit field by field.
	 * @param other The credit to compare with.
	 * @return True when both are identical.
	 */
	bool operator==(const CompanyCredit &other) const = default;
};

/**
 * The calendar of the game: the first day of the month a number of months after the month of a date.
 * Passed in, so the models stay free of the game's settings (economy months follow the timekeeping setting).
 */
using MonthStartFunction = TimerGameEconomy::Date (*)(TimerGameEconomy::Date date, uint months);

/** What the banks (and the other creditors) need from the game besides a company's accounts. */
struct CreditContext {
	BasisPoints base_rate{0}; ///< The central bank's base rate per year (climate).
	BasisPoints credit_appetite{BASIS_POINTS_PER_UNIT}; ///< How freely banks lend (climate).
	uint8_t interest_setting = 0; ///< Upstream's loan interest setting in percent (difficulty.initial_interest), which the Crown rate averages to over a cycle.
	TimerGameEconomy::Date today{}; ///< Today, for the dates the record keeps.
	uint days_in_month = 30; ///< Days of the current month, for the interest accrued so far when a loan is repaid in full.
	MonthStartFunction month_start = nullptr; ///< The calendar, for the schedules of bonds and loans between companies; the banks do not need it.
};

/** A draw or a repayment, with everything the credit market needs to quote it. */
struct BankRequest {
	CompanyID company = CompanyID::Invalid(); ///< The company.
	Lender lender = Lender::End; ///< The bank.
	BankAction action = BankAction::End; ///< Draw or repay.
	Money amount = 0; ///< Principal to draw or repay.
	CompanyAccounts accounts{}; ///< The company's figures now.
	CreditContext context{}; ///< The climate and the date.
};

/** The terms of a draw or a repayment as the bank would execute it now. */
struct BankQuote {
	BankRefusal refusal = BankRefusal::None; ///< Why it is refused; BankRefusal::None when allowed.
	Money amount = 0; ///< The principal drawn or repaid.
	Money cash = 0; ///< Change of the company's cash (positive for a draw). For BankRefusal::NotEnoughCash the (negative) cash it would need.
	Money limit = 0; ///< Draws: the most the facility may reach now. Repayments: what is owed.
	Money arrears_paid = 0; ///< Repayments: the part that pays overdue amounts.
	Money interest = 0; ///< Repayments in full (banks that do not charge into an overdraft): the interest accrued this month, settled with the principal so that nothing is left owing.
	BasisPoints rate{0}; ///< The facility's rate this month.

	/**
	 * Check whether the action is allowed.
	 * @return True when nothing refuses it.
	 */
	constexpr bool IsAllowed() const { return this->refusal == BankRefusal::None; }

	/**
	 * Make the quote of a refused action.
	 * @param refusal Why it is refused.
	 * @return The quote.
	 */
	static constexpr BankQuote Refused(BankRefusal refusal)
	{
		BankQuote quote;
		quote.refusal = refusal;
		return quote;
	}
};

/** What moves money between a company and a bank. */
enum class BankFlowKind : uint8_t {
	Interest, ///< Interest paid (booked as upstream's loan interest).
	Principal, ///< Principal drawn (positive) or repaid (negative).
};

/** One movement of money between a company and a bank; the banks are outside the game economy. */
struct BankCashFlow {
	CompanyID company = CompanyID::Invalid(); ///< The company.
	Lender lender = Lender::End; ///< The bank.
	BankFlowKind kind = BankFlowKind::Interest; ///< Interest or principal.
	Money amount = 0; ///< Positive when the company receives money.
};

/** What happened between a company and its banks. */
enum class CreditEventKind : uint8_t {
	Draw, ///< The company borrowed.
	Repay, ///< The company repaid.
	LineOpened, ///< A bank opened a committed line.
	LineReviewed, ///< The yearly review kept or raised the line.
	LineCut, ///< The yearly review cut the line; an excess drawn must be repaid in time.
	Call, ///< A bank called its loan after a covenant breach.
	PaymentMissed, ///< Interest or principal fell due and the cash did not cover it.
	ArrearsStarted, ///< The company went into arrears.
	Default, ///< The arrears outlasted the grace period: grade D.
	ArrearsCured, ///< The company paid every overdue amount.
	RatingChanged, ///< The grade changed.
	DebtWrittenOff, ///< A company's bank debt was written off when it was sold or closed.

	End, ///< End marker.
};

/** One credit event. */
struct CreditEvent {
	CreditEventKind kind = CreditEventKind::End; ///< What happened.
	CompanyID company = CompanyID::Invalid(); ///< The company.
	Lender lender = Lender::End; ///< The bank, where one is concerned.
	Money amount = 0; ///< The money concerned (drawn, repaid, missed, overdue, the line after a review, the loan called).
	CreditGrade before = CreditGrade::End; ///< Rating changes: the old grade.
	CreditGrade after = CreditGrade::End; ///< Rating changes: the new grade.
};

/** Everything an operation of the credit market changed outside its own state. */
struct BankSettlement {
	std::vector<BankCashFlow> flows{}; ///< Cash flows to book, in order.
	std::vector<CreditEvent> events{}; ///< Credit events to log and announce, in order.
};

/** A rate, built up from its parts. */
struct BankRate {
	BasisPoints base{0}; ///< The central bank's base rate.
	BasisPoints margin{0}; ///< The bank's margin over it (negative for the Crown Savings Bank, see bank_balance.h).
	BasisPoints spread{0}; ///< The rating spread of the company's grade.
	BasisPoints floor{0}; ///< What the bank's lowest rate adds.
	BasisPoints total{0}; ///< The rate: the sum of the parts.
};

/** How a bank's limit for a company comes about. */
struct BankLimit {
	Money asset_value = 0; ///< The company's asset value (vehicles, shareholdings and years of earnings before interest).
	BasisPoints advance{0}; ///< Share of the asset value the bank lends against.
	BasisPoints appetite_factor{0}; ///< How the credit appetite scales it.
	BasisPoints grade_factor{0}; ///< How the company's grade scales it; zero where the bank does not lend.
	Money collateral = 0; ///< Lending value of the assets pledged to the bank (CompanyAccounts::collateral).
	Money secured_extension = 0; ///< What the collateral adds to the ceiling: its lending value, up to the bank's secured share of the asset value.
	Money ceiling = 0; ///< The most total debt (all lenders) the bank accepts, the secured extension included; for the Crown Savings Bank upstream's maximum loan.
	Money other_debt = 0; ///< Debt owed to other lenders (banks, bondholders, companies), which counts against the ceiling.
	Money line = 0; ///< A committed line (banks that review lines); zero otherwise.
	Money limit = 0; ///< The most this bank's loan may reach now.
};

/** A bank's covenants and how far the company is from breaching them. */
struct BankCovenantStatus {
	bool applies = false; ///< Whether the bank has covenants.
	CreditGrade min_grade = CreditGrade::End; ///< The lowest grade the company may have.
	int64_t max_leverage = 0; ///< The highest leverage (net debt / asset value, basis points) it may have.
	int64_t leverage = 0; ///< The leverage now.
	int grade_headroom = 0; ///< Grades the company may still lose before the grade covenant breaks; negative when broken.
	Money debt_headroom = 0; ///< More net debt (or less asset value, scaled) the leverage covenant still allows; zero when broken.
	bool breached = false; ///< Whether a covenant is broken now.
};

/** Everything about one company's facility at one bank, for the windows and the AI. */
struct BankFacilityTerms {
	Lender lender = Lender::End; ///< The bank.
	BankRefusal draw_refusal = BankRefusal::None; ///< Why the company may not draw now; BankRefusal::None when it may.
	BankLimit limit{}; ///< The limit and how it was computed.
	Money drawn = 0; ///< Principal owed.
	Money available = 0; ///< What may be drawn now.
	Money arrears = 0; ///< The overdue part of the principal.
	BankRate rate_now{}; ///< The rate as the bank would price it now; it applies from the next month.
	BasisPoints rate_charged{0}; ///< This month's rate.
	Money monthly_interest = 0; ///< Interest for a month at the current balance and this month's rate.
	BankCovenantStatus covenants{}; ///< Covenants and headroom.
	uint8_t review_months = 0; ///< Months until the bank reviews the line; zero without a reviewed line.
	TimerGameEconomy::Date review_date{}; ///< The day of that review (the first of a month); meaningful while #review_months is not zero.
	Money due = 0; ///< Principal that must be repaid within #due_months.
	uint8_t due_months = 0; ///< Months left to repay #due.
	TimerGameEconomy::Date due_date{}; ///< The day #due is collected (the first of a month); meaningful while #due is not zero.
	bool called = false; ///< The bank has called the loan.
};

/** What a draw or a repayment would leave behind, from an execution on a copy of the credit market. */
struct BankPreview {
	BankQuote quote{}; ///< The terms; nothing below is filled in for a refused action.
	Money drawn_after = 0; ///< The facility's principal afterwards.
	Money total_debt_after = 0; ///< The company's total debt afterwards.
	Money available_after = 0; ///< What the facility would still lend afterwards.
	Money monthly_interest_after = 0; ///< Interest of a month at every facility afterwards, at this month's rates.
	CreditGrade grade_after = CreditGrade::End; ///< The grade after the review the action triggers.
	int score_after = 0; ///< The score of that review.
	Money arrears_after = 0; ///< The company's arrears afterwards.
	bool loan_called = false; ///< Whether the action would make a bank call its loan (a covenant breached by the new grade).
	std::array<BankCovenantStatus, LENDER_COUNT> covenants_after{}; ///< Every bank's covenants afterwards, with their headroom (only a bank with covenants applies them).
};

#endif /* BANK_TYPE_H */
