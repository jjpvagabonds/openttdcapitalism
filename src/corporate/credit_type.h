/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file credit_type.h Types of credit: the company balance sheet, its debts, and the credit rating.
 *
 * The balance sheet is the one description of a company's financial position that the rating, the
 * banks, the stock exchange and later systems read. It is assembled by the credit market from the
 * game's figures (#CompanyAccounts, gathered with the stock exchange's own gather of the company's
 * fundamentals) and the market's own record of every debt. Ratios are #BasisPoints, money #Money.
 */

#ifndef CREDIT_TYPE_H
#define CREDIT_TYPE_H

#include "../timer/timer_game_economy.h"
#include "stock_type.h"

/** Credit grades, best first. The numeric values are saved: never reorder. */
enum class CreditGrade : uint8_t {
	AAA, ///< Highest quality.
	AA, ///< Very strong.
	A, ///< Strong.
	BBB, ///< Adequate: the lowest investment grade.
	BB, ///< Speculative; where a young company starts.
	B, ///< Highly speculative.
	CCC, ///< Vulnerable.
	CC, ///< Highly vulnerable.
	C, ///< In arrears with a lender, or near it.
	D, ///< In default: in arrears for longer than the grace period.

	End, ///< End marker; number of grades.
};

/** Number of credit grades. */
static constexpr size_t CREDIT_GRADE_COUNT = to_underlying(CreditGrade::End);

/** What the credit score is made of, in the order a breakdown shows them. */
enum class CreditComponent : uint8_t {
	Leverage, ///< Net debt against the asset value.
	InterestCover, ///< Earnings before interest against the interest the debt costs a year.
	ProfitTrend, ///< Earnings before interest of the trailing year against the year before.
	Liquidity, ///< Months of running costs that cash and the banks' remaining lending cover.
	TrackRecord, ///< Years of accounts and how long ago the company was last in arrears.

	End, ///< End marker; number of components.
};

/** Number of components of the credit score. */
static constexpr size_t CREDIT_COMPONENT_COUNT = to_underlying(CreditComponent::End);

/** The banks. The numeric values are saved and sent over the network: append only. */
enum class Lender : uint8_t {
	CrownSavings, ///< Crown Savings Bank: upstream's loan, at a variable rate; lends to anyone up to upstream's maximum loan and never calls.
	UnionCommercial, ///< Union Commercial Bank: a committed credit line against assets, reviewed every year.
	MeridianCapital, ///< Meridian Capital: lends more, to weaker companies, dearer, with covenants; calls the loan on a breach.

	End, ///< End marker; number of banks.
};

/** Number of banks. */
static constexpr size_t LENDER_COUNT = to_underlying(Lender::End);

/** Kinds of debt a balance sheet lists. The numeric values are saved (liens name the debt they secure): append only. */
enum class DebtKind : uint8_t {
	BankLoan, ///< A loan of one of the banks (#Lender).
	Bond, ///< A bond sold to the public (bond_type.h).
	CompanyLoan, ///< A loan from another company (company_loan_type.h).
	Restructured, ///< The term loan a restructuring left (restructured_loan_type.h), owed to the former creditors.

	End, ///< End marker.
};

/** One debt of a company. */
struct DebtPosition {
	DebtKind kind = DebtKind::BankLoan; ///< What kind of debt.
	Lender lender = Lender::End; ///< The bank, for DebtKind::BankLoan.
	Money principal = 0; ///< Outstanding principal, including interest that was not paid and so was added to it.
	Money arrears = 0; ///< The part of the principal that is overdue; never more than the principal.
	BasisPoints rate{0}; ///< Interest rate per year this month (the fixed coupon or rate of a bond or a loan between companies).
	uint32_t id = 0; ///< The bond or the loan, for DebtKind::Bond and DebtKind::CompanyLoan.
	CompanyID creditor = CompanyID::Invalid(); ///< The lending company, for DebtKind::CompanyLoan.
};

/** Number of complete quarters of earnings the credit rating looks at: the trailing year and the year before, for the trend. */
static constexpr size_t CREDIT_PROFIT_QUARTERS = STOCK_PROFIT_QUARTERS;

/**
 * A company's figures from the game, for its balance sheet: what the shell gathers (with the stock
 * exchange's gather of the fundamentals: one walk over the vehicles) before it asks the credit market.
 */
struct CompanyAccounts {
	Money cash = 0; ///< Cash at hand; negative for an overdraft.
	Money available_cash = 0; ///< Cash the company may spend now (infinite money counts).
	Money vehicles = 0; ///< What the vehicles would fetch if sold, as the stock exchange's book value counts them.
	Money shareholdings = 0; ///< Shares held in other companies at their issuers' fair values, as the book value counts them.
	Money retained_earnings = 0; ///< Profits since founding less dividends paid (the stock exchange's record).
	std::array<Money, CREDIT_PROFIT_QUARTERS> quarterly_profit{}; ///< Profit (after interest) of the last complete quarters, corrected as the stock exchange corrects it for valuations; [0] is the most recent.
	uint8_t quarters = 0; ///< Complete quarters of accounts (may exceed #CREDIT_PROFIT_QUARTERS).
	Money quarterly_costs = 0; ///< Recurring costs (running costs, property maintenance, interest) per quarter, averaged over the last year; positive.
	Money crown_loan = 0; ///< Upstream's loan, which is the Crown Savings Bank's loan.
	Money crown_limit = 0; ///< Upstream's maximum loan.
	std::vector<DebtPosition> other_debts{}; ///< Debts besides the banks': bonds and loans from other companies (DebtMarket::FillAccounts()).
	Money receivables = 0; ///< Loans to other companies at what they are worth to the lender (the borrower's grade and the collateral decide), not their face value.
	std::array<Money, LENDER_COUNT> collateral{}; ///< Lending value of the assets pledged to each bank: the share of their value the bank lends against.
	std::array<Money, LENDER_COUNT> committed_collateral{}; ///< Lending value each bank counts for assets promised to it but not yet owned: the shares an open tender offer it finances will buy (tender_book.h). Part of #collateral.
};

/**
 * The balance sheet of a company: what it owns, what it owes and to whom, and what it earns. The
 * net assets are the stock exchange's book value; the rating, the banks' limits and the valuation
 * all read the same figures.
 */
struct CompanyBalanceSheet {
	Money cash = 0; ///< Cash at hand; negative for an overdraft, which the Crown Savings Bank charges interest on.
	Money vehicles = 0; ///< Vehicles at what they would fetch if sold.
	Money shareholdings = 0; ///< Shares of other companies at their issuers' fair values.
	Money receivables = 0; ///< Loans to other companies at what they are worth (CompanyAccounts::receivables).
	std::vector<DebtPosition> debts{}; ///< Every debt, by kind and lender; every bank has a position, empty or not, then every bond and loan from a company.
	std::array<Money, LENDER_COUNT> collateral{}; ///< Lending value of the assets pledged to each bank.
	BasisPoints overdraft_rate{0}; ///< Interest rate per year on an overdraft (negative cash).
	std::array<Money, CREDIT_PROFIT_QUARTERS> quarterly_profit{}; ///< Profit after interest of the last complete quarters, as the stock exchange corrects it; [0] is the most recent.
	std::array<Money, CREDIT_PROFIT_QUARTERS> quarterly_interest{}; ///< Interest paid in the same quarters; positive.
	uint8_t quarters = 0; ///< Complete quarters of accounts.
	Money quarterly_costs = 0; ///< Recurring costs per quarter; positive.
	Money retained_earnings = 0; ///< Profits since founding less dividends paid.
};

/** Earnings the credit rating works with, from a balance sheet. */
struct CreditEarnings {
	Money ebit = 0; ///< Earnings before interest of the trailing year, annualised when fewer than four quarters are known.
	std::optional<Money> previous_ebit; ///< Earnings before interest of the year before, when two full years are known.
	Money profit = 0; ///< Profit after interest of the trailing year, annualised like #ebit.
	Money interest_paid = 0; ///< Interest paid in the trailing year, annualised like #ebit.
};

/** Whether a component could be measured. */
enum class CreditMeasure : uint8_t {
	Measured, ///< The measure is known and scores on its scale.
	NotNeeded, ///< Nothing to measure (no debt, no interest, no running costs): full points.
	Unknown, ///< Not enough accounts to measure it: scored as for a newcomer.

	End, ///< End marker.
};

/** One component of a credit score, with everything a breakdown shows. */
struct CreditComponentScore {
	CreditComponent component = CreditComponent::End; ///< Which component.
	CreditMeasure measure = CreditMeasure::Measured; ///< Whether it was measured.
	int64_t value = 0; ///< The measure, in basis points of its unit (see credit_balance.h): a ratio, a multiple, a growth rate, months, or (track record) quarters of accounts.
	BasisPoints seasoning{BASIS_POINTS_PER_UNIT}; ///< Weight of the measure; the rest of the fraction is the newcomer's assumption, until the company has two years of accounts.
	BasisPoints fraction{0}; ///< Share of the component's points earned.
	int points = 0; ///< Contribution to the score.
	int max_points = 0; ///< The most it can contribute: its weight.
};

/** A credit assessment: the score and how it is made up. */
struct CreditAssessment {
	std::array<CreditComponentScore, CREDIT_COMPONENT_COUNT> components{}; ///< Every component, in #CreditComponent order.
	int score = 0; ///< The credit score, 0 to #CREDIT_SCORE_MAX: exactly the sum of the components' points.
	CreditGrade grade = CreditGrade::End; ///< The grade the score alone gives (no hysteresis, no arrears).
};

/** What a rating assessment needs besides the balance sheet. */
struct CreditAssessmentInputs {
	CompanyBalanceSheet sheet{}; ///< The balance sheet.
	Money borrowing_capacity = 0; ///< What the banks would still lend now: Crown's headroom and the most another bank would lend.
	bool in_arrears = false; ///< Whether the company is in arrears now.
	uint8_t months_since_arrears = UINT8_MAX; ///< Months since it was last in arrears (saturating; #UINT8_MAX for never).
};

/** Why a company is rated (again). */
enum class CreditReviewKind : uint8_t {
	Initial, ///< A new company, or one of a savegame without ratings: the grade the score gives.
	Quarterly, ///< The quarterly review: hysteresis keeps the grade unless the score clearly left its band.
	Borrowing, ///< The company borrowed more: the grade can only fall, with no hysteresis in its favour.
	Event, ///< Another credit event (repayment, arrears, cure, a call): as the quarterly review.
};

/** A company's credit rating as last reviewed, kept between reviews. Saved. */
struct CreditRecord {
	CreditGrade grade = CreditGrade::BB; ///< The grade.
	int16_t score = 0; ///< The score of the last review.
	std::array<int64_t, CREDIT_COMPONENT_COUNT> values{}; ///< Each component's measure at the last review.
	std::array<int16_t, CREDIT_COMPONENT_COUNT> points{}; ///< Each component's points at the last review.
	std::array<CreditMeasure, CREDIT_COMPONENT_COUNT> measures{}; ///< Whether each component was measured at the last review (a value of 0 may mean nothing to measure, or too young to tell).
	TimerGameEconomy::Date reviewed{}; ///< Date of the last review.
	uint8_t months_since_arrears = UINT8_MAX; ///< Months since the company was last in arrears (saturating; #UINT8_MAX for never); 0 while in arrears.
	uint8_t arrears_months = 0; ///< Whole months the current arrears have lasted; 0 while not in arrears.
	TimerGameEconomy::Date arrears_since{}; ///< When the current arrears began; meaningful while in arrears.
	bool in_arrears = false; ///< Whether the company was in arrears (with any creditor: banks, bondholders, companies) when the record was last brought up to date.
	CourtRestriction court = CourtRestriction::None; ///< What an insolvency court order restricts the company to (set by the court, insolvency_court.h).
	CreditGrade grade_ceiling = CreditGrade::End; ///< The best grade a court order allows while the company is on probation; CreditGrade::End for none.

	/**
	 * Compare two records field by field.
	 * @param other The record to compare with.
	 * @return True when both are identical.
	 */
	bool operator==(const CreditRecord &other) const = default;
};

#endif /* CREDIT_TYPE_H */
