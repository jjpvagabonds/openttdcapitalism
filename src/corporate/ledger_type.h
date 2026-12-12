/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file ledger_type.h Types of the corporate ledger: the fork's own income and expense categories.
 *
 * Upstream's #ExpensesType cannot be extended: the company chunk stores yearly_expenses as a
 * fixed array of 3 * 13 values. All fork cash flows are therefore booked as #EXPENSES_OTHER in
 * upstream's bookkeeping and additionally recorded per #LedgerCategory in the corporate ledger.
 */

#ifndef LEDGER_TYPE_H
#define LEDGER_TYPE_H

#include "../core/enum_type.hpp"
#include "../economy_type.h"

/**
 * Categories of cash flows of the corporate layer.
 * To add one: add the enumerator before #End and a row at the same position in #_ledger_categories.
 * The numeric values are not saved (the savegame uses LedgerCategoryInfo::save_key), so new
 * categories may be inserted anywhere.
 */
enum class LedgerCategory : uint8_t {
	ShareIssue, ///< Proceeds of issuing shares (IPO, follow-on issue, founder injection); buybacks are negative.
	ShareTrading, ///< Buying (negative) and selling (positive) shares of other companies.
	BrokerFees, ///< Broker fees paid on share trades.
	UnderwritingFees, ///< Underwriting fees paid on share issues.
	DividendsPaid, ///< Dividends paid to shareholders.
	DividendsReceived, ///< Dividends received from shares held in other companies.
	BankInterest, ///< Interest on bank loans and overdrafts (booked as upstream's loan interest, see BookCorporateLoanInterest()).
	BankLoans, ///< Principal of the corporate banks' loans: drawn (positive) and repaid (negative). The Crown loan is upstream's and not booked here.
	BondCoupons, ///< Coupons paid on bonds, and interest on overdue bond payments.
	BondPrincipal, ///< Bond principal: issue proceeds (positive) and repayment (negative).
	Mergers, ///< Mergers: buying out a target's shareholders (negative), being bought out of a holding (positive), and the cash of an absorbed company.
	BondFees, ///< One-off costs of bonds: the underwriting fee of an issue and the premium of an early redemption. Not earnings: a fee must not move the earnings a valuation multiplies.
	CompanyLoans, ///< Principal of loans between companies: lent (negative) and repaid to the lender (positive); borrowed (positive) and repaid by the borrower (negative).
	LoanInterestPaid, ///< Interest the company paid on loans from other companies.
	LoanInterestReceived, ///< Interest the company received on loans to other companies. Not earnings: interest paid in a circle between companies must not create earnings.
	Auctions, ///< Auctions of seized assets: the price paid by the winner (negative), the proceeds received by the seller (positive).
	Restructuring, ///< An insolvency court's restructuring: the overdraft it funded, cash it paid to the creditors, dividends it took back from the founder, and the principal of the restructured loan paid (negative) and received by a lending company (positive).
	Liquidation, ///< A liquidation or a sale of a company by the court: the estate paying its creditors and shareholders (negative), and what they received (positive).
	TenderOffers, ///< Tender offers: shares a bidder bought at the close (negative) and a holder sold to it (positive), the advisers' fee of a launch or a raise and the cost of an offer that failed (negative). Not earnings: a takeover is capital.

	End, ///< End marker; number of categories.
};

/** Number of ledger categories. */
static constexpr size_t LEDGER_CATEGORY_COUNT = to_underlying(LedgerCategory::End);

/** How a ledger category affects a company's earnings. */
enum class LedgerFlowClass : uint8_t {
	OperatingIncome, ///< Counts towards the quarterly income (CompanyEconomyEntry::income), i.e. earnings.
	OperatingExpense, ///< Counts towards the quarterly expenses (CompanyEconomyEntry::expenses), i.e. earnings.
	Capital, ///< Moves cash only; no effect on earnings or the performance rating.
};

/** Static description of a ledger category. */
struct LedgerCategoryInfo {
	LedgerCategory category; ///< The category described; must equal the row's position in #_ledger_categories.
	LedgerFlowClass flow_class; ///< Effect of the category on earnings.
	const char *save_key; ///< Field name in the savegame. Never change it once released; old savegames are matched by it.
};

/** Description of every ledger category, in #LedgerCategory order. */
inline constexpr std::array<LedgerCategoryInfo, LEDGER_CATEGORY_COUNT> _ledger_categories{{
	{LedgerCategory::ShareIssue,        LedgerFlowClass::Capital,          "share_issue"},
	{LedgerCategory::ShareTrading,      LedgerFlowClass::Capital,          "share_trading"},
	{LedgerCategory::BrokerFees,        LedgerFlowClass::OperatingExpense, "broker_fees"},
	{LedgerCategory::UnderwritingFees,  LedgerFlowClass::OperatingExpense, "underwriting_fees"},
	{LedgerCategory::DividendsPaid,     LedgerFlowClass::Capital,          "dividends_paid"},
	{LedgerCategory::DividendsReceived, LedgerFlowClass::OperatingIncome,  "dividends_received"},
	{LedgerCategory::BankInterest,      LedgerFlowClass::OperatingExpense, "bank_interest"},
	{LedgerCategory::BankLoans,         LedgerFlowClass::Capital,          "bank_loans"},
	{LedgerCategory::BondCoupons,       LedgerFlowClass::OperatingExpense, "bond_coupons"},
	{LedgerCategory::BondPrincipal,     LedgerFlowClass::Capital,          "bond_principal"},
	{LedgerCategory::Mergers,           LedgerFlowClass::Capital,          "mergers"},
	{LedgerCategory::BondFees,          LedgerFlowClass::Capital,          "bond_fees"},
	{LedgerCategory::CompanyLoans,      LedgerFlowClass::Capital,          "company_loans"},
	{LedgerCategory::LoanInterestPaid,  LedgerFlowClass::OperatingExpense, "loan_interest_paid"},
	{LedgerCategory::LoanInterestReceived, LedgerFlowClass::Capital,       "loan_interest_received"},
	{LedgerCategory::Auctions,          LedgerFlowClass::Capital,          "auctions"},
	{LedgerCategory::Restructuring,     LedgerFlowClass::Capital,          "restructuring"},
	{LedgerCategory::Liquidation,       LedgerFlowClass::Capital,          "liquidation"},
	{LedgerCategory::TenderOffers,      LedgerFlowClass::Capital,          "tender_offers"},
}};

/**
 * Check that every row of #_ledger_categories sits at the position of its category.
 * @return True when the table is consistent.
 */
constexpr bool IsLedgerCategoryTableOrdered()
{
	for (size_t i = 0; i < _ledger_categories.size(); i++) {
		if (to_underlying(_ledger_categories[i].category) != i) return false;
	}
	return true;
}
static_assert(IsLedgerCategoryTableOrdered(), "_ledger_categories must list the categories in LedgerCategory order");

/**
 * Number of years of history in the ledger: the current year plus the two previous ones, as
 * CompanyProperties::yearly_expenses keeps. Changing it does not break savegames (the years are
 * saved as a list), it only changes how much history is kept.
 */
static constexpr size_t LEDGER_YEARS = 3;

/** Net cash flow per category during one economy year; positive amounts are money received by the company. */
struct LedgerYear {
	std::array<Money, LEDGER_CATEGORY_COUNT> amounts{}; ///< Net amount per category, indexed by #LedgerCategory.
};

/** The corporate ledger of one company. */
struct LedgerBook {
	std::array<LedgerYear, LEDGER_YEARS> years{}; ///< years[0] is the current economy year, years[1] the previous one, and so on.
};

/** Change of a company's quarterly earnings figures caused by one cash flow. */
struct EarningsDelta {
	Money income = 0; ///< Change of CompanyEconomyEntry::income.
	Money expenses = 0; ///< Change of CompanyEconomyEntry::expenses (upstream stores expenses as negative numbers).
};

/** Totals of one ledger year by #LedgerFlowClass. */
struct LedgerYearSummary {
	Money operating_income = 0; ///< Sum over the categories of class LedgerFlowClass::OperatingIncome.
	Money operating_expenses = 0; ///< Sum over the categories of class LedgerFlowClass::OperatingExpense.
	Money capital = 0; ///< Sum over the categories of class LedgerFlowClass::Capital.
};

#endif /* LEDGER_TYPE_H */
