/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file insolvency_type.h Types of the insolvency ladder: arrears, restructuring, probation and
 * liquidation (GAME_PLAN.md §5.3). The arrears are the credit record's (credit_type.h); from the
 * default on, an insolvency court (insolvency_court.h) takes over: it restructures a company (a
 * settlement of every claim at once: cash, a term loan, new shares, a loss) or liquidates it (a sale of
 * the whole company, else auctions and a dissolution that pays the creditors in order of seniority).
 */

#ifndef INSOLVENCY_TYPE_H
#define INSOLVENCY_TYPE_H

#include "debt_type.h"
#include "insolvency_balance.h"

/** Where a company stands with the court. The numeric values are saved: append only. */
enum class InsolvencyStage : uint8_t {
	None, ///< No proceedings (the company may still be in arrears: that rung is the credit record's).
	Restructuring, ///< Restructuring proceedings: the court settles every claim on InsolvencyRecord::deadline.
	Probation, ///< Restructured: restrictions until InsolvencyRecord::probation_until.
	Liquidation, ///< In liquidation: offered for sale, then its assets auctioned, then dissolved.

	End, ///< End marker.
};

/** The phases of a liquidation. The numeric values are saved: append only. */
enum class LiquidationPhase : uint8_t {
	Sale, ///< Offered to the other companies as a going concern (upstream's sale of a bankrupt company) until the deadline.
	Auctions, ///< Its shareholdings are auctioned until the deadline.
	Dissolving, ///< Its estate is paid out and the company is removed.

	End, ///< End marker.
};

/** Where a company stands on the insolvency ladder, as the queries tell it. Ordered from best to worst. */
enum class InsolvencyRung : uint8_t {
	Solvent, ///< Nothing overdue, no court.
	Arrears, ///< Something is overdue: the grace period runs until the default.
	Restructuring, ///< In restructuring proceedings.
	Probation, ///< Restructured, on probation (maybe in arrears again: a default now is liquidation).
	Liquidation, ///< In liquidation.
};

/** Actions of a company before the court (#CMD_INSOLVENCY). The numeric values are sent over the network: append only. */
enum class InsolvencyAction : uint8_t {
	File, ///< File for restructuring: allowed in arrears or when the company clearly cannot meet its next payments.
	RepayRestructured, ///< Repay a restructured loan early. Subject: the loan; amount: what to repay.

	End, ///< End marker.
};

/** Why the court refuses an action. */
enum class InsolvencyRefusal : uint8_t {
	None, ///< Allowed.
	BankingDisabled, ///< Banking (or the corporate layer) is off: there is no ladder.
	InvalidCompany, ///< The company does not exist.
	InvalidAction, ///< Unknown action.
	InProceedings, ///< The company is in proceedings already (restructuring or liquidation).
	OnProbation, ///< The company was restructured and is on probation: a second restructuring within a decade is liquidation.
	RestructuredRecently, ///< The company was restructured less than a decade ago.
	NotInDistress, ///< The company is neither in arrears nor short of what falls due soon: a court does not restructure a company that can pay.
	NothingToRestructure, ///< The company owes nothing.
	Repayment, ///< A repayment of a restructured loan was refused (see the debt market's refusal).

	End, ///< End marker.
};

/** A company's standing with the court. Saved per company. */
struct InsolvencyRecord {
	InsolvencyStage stage = InsolvencyStage::None; ///< The stage.
	LiquidationPhase phase = LiquidationPhase::Sale; ///< The phase of a liquidation.
	bool voluntary = false; ///< Whether the company filed itself (the last proceedings).
	TimerGameEconomy::Date opened{}; ///< When the current (or last) proceedings opened.
	TimerGameEconomy::Date deadline{}; ///< Restructuring: the day of the settlement; liquidation: the end of the current phase.
	TimerGameEconomy::Date probation_until{}; ///< Probation: the day it ends.
	TimerGameEconomy::Date restructured{}; ///< The day of the last settlement; zero if never (the once-a-decade rule).
	Money sale_price = 0; ///< Liquidation: what a buyer pays for the whole company.
	Money max_loan_before = 0; ///< Upstream's maximum loan of the company (Company::max_loan) before the court froze it.
	bool max_loan_frozen = false; ///< Whether the court set Company::max_loan (proceedings: at the loan; probation: the working line).
	std::array<Money, INSOLVENCY_CLAWBACK_QUARTERS> founder_dividends{}; ///< Dividends the founder banked, by quarter: [0] the current one.
	Money clawed_back = 0; ///< What the court took back from the founder's fortune when the proceedings opened.

	/**
	 * Compare two records field by field.
	 * @param other The record to compare with.
	 * @return True when both are identical.
	 */
	bool operator==(const InsolvencyRecord &other) const = default;
};

/** One claim a court settles: what the calculation needs of it. */
struct InsolvencyClaimInput {
	DebtSeniority seniority = DebtSeniority::Senior; ///< Its rank: senior claims are paid (and termed out, and converted) before junior ones.
	Money owed = 0; ///< What is owed, unsecured (collateral has been sold for it already).
};

/** What a court needs to settle a company's claims in a restructuring. */
struct RestructuringInputs {
	std::vector<InsolvencyClaimInput> claims{}; ///< The claims, in the order of collection.
	Money cash = 0; ///< The company's available cash (an overdraft is already part of the Crown's claim; it counts as none).
	Money cash_reserve = 0; ///< Cash the company keeps for its operations; the rest is swept to the creditors.
	Money equity = 0; ///< The company's equity at the exchange's valuation before the settlement (book value + earnings value); may be negative.
	/**
	 * The trailing annual earnings the exchange's valuation counts (after interest). The settlement ends the
	 * old debts' interest and the default's grade, so the new shares are priced on the company as it will be:
	 * these earnings plus #annual_interest less the restructured loan's interest, at #multiple_after. Zero
	 * (with the multiples) for a company the exchange does not value: no revaluation.
	 */
	Money annual_earnings = 0;
	Money annual_interest = 0; ///< The interest the claims settled cost a year (as in the trailing earnings): it ends with them.
	BasisPoints multiple_before{0}; ///< The effective earnings multiple of the valuation before the settlement (with the grade the company has now).
	BasisPoints multiple_after{0}; ///< The effective multiple after the settlement: the grade the probation starts at instead of the grade now.
	Money annual_capacity = 0; ///< What the company can pay a year towards a term loan (a share of its earnings before interest).
	BasisPoints term_rate{0}; ///< The term loan's rate after the payment holiday.
	ShareCount total_shares{0}; ///< Shares outstanding.
	ShareCount founder_shares{0}; ///< The founder's shares.
	bool listed = false; ///< Whether the company is listed (a court lists a private company it gives outside shareholders).
	bool exchange_open = true; ///< Whether shares can be issued at all (the stock exchange is open).
};

/** What the business of a company in liquidation is worth as a whole, before the discount of a forced sale. Its cash and its debts stay with the estate. */
struct GoingConcernValue {
	Money vehicles = 0; ///< Its vehicles at what they would fetch.
	Money receivables = 0; ///< Its loans to other companies at what they are worth.
	Money holdings = 0; ///< Its shareholdings at the market.
	Money annual_earnings = 0; ///< Its trailing earnings (none counted when negative).
	Money earnings_value = 0; ///< What the earnings are worth at its multiple.

	/**
	 * Get the whole value.
	 * @return The sum of the parts.
	 */
	Money GetTotal() const { return this->vehicles + this->receivables + this->holdings + this->earnings_value; }
};

/** What a restructuring does to one claim. owed = swept + termed + converted + written_off. */
struct RestructuringClaimOutcome {
	Money owed = 0; ///< What was owed.
	Money swept = 0; ///< Paid in cash from the company's cash above its reserve.
	Money termed = 0; ///< Becomes the creditor's share of the restructured loan.
	Money converted = 0; ///< Paid in new shares, at their value after the settlement.
	Money written_off = 0; ///< Lost: the haircut.
	ShareCount shares{0}; ///< New shares the creditor receives.
};

/** The settlement of a restructuring, computed from #RestructuringInputs. */
struct RestructuringPlan {
	std::vector<RestructuringClaimOutcome> claims{}; ///< One per claim, in the inputs' order.
	Money owed = 0; ///< Total owed.
	Money swept = 0; ///< Total swept.
	Money termed = 0; ///< The restructured loan's principal.
	Money converted = 0; ///< Total paid in shares (their value).
	Money written_off = 0; ///< Total lost by the creditors.
	Money equity_before = 0; ///< The equity before (signed).
	Money equity_after = 0; ///< The equity after (signed): the equity before plus the debt cancelled for shares or written off, plus the revaluation; the new shares are priced on it.
	Money revaluation = 0; ///< What the settlement itself adds to the earnings value: the old interest ends, the restructured loan's starts, the grade leaves the default (GetRestructuringRevaluation()).
	ShareCount new_shares{0}; ///< New shares issued to the creditors.
	BasisPoints creditor_stake{0}; ///< The creditors' share of the company afterwards.
	BasisPoints founder_stake_before{0}; ///< The founder's share before.
	BasisPoints founder_stake_after{0}; ///< The founder's share afterwards.
	bool lists_company = false; ///< Whether the court lists a private company (it gets outside shareholders).
	uint16_t installments = 0; ///< Monthly installments of the restructured loan after the holiday; 0 without a loan.
	Money first_installment = 0; ///< The first full installment: principal and a month's interest.
};

/** Who takes part in a cash flow of the court itself (besides the instruments' and the exchange's flows). */
enum class InsolvencyParty : uint8_t {
	Company, ///< A company's cash, booked through the corporate ledger.
	Bank, ///< A bank (the Crown Savings Bank's overdraft and principal), outside the game economy.
	Public, ///< The public, outside the game economy (it buys what a liquidation sells without a bidder).
	Buyer, ///< The buyer of a whole company, whose payment upstream's command books (CmdBuyCompany()); the shell books nothing for it.
};

/** One movement of money by the court. The flows of one settlement sum to zero with the other parts' flows. */
struct InsolvencyCashFlow {
	InsolvencyParty party = InsolvencyParty::Company; ///< Who receives (positive amount) or pays (negative amount).
	CompanyID company = CompanyID::Invalid(); ///< The company, for InsolvencyParty::Company and InsolvencyParty::Buyer.
	LedgerCategory category = LedgerCategory::End; ///< Ledger category, for InsolvencyParty::Company.
	Money amount = 0; ///< Positive when the party receives money.
};

/** A change of upstream's loan (the Crown Savings Bank's principal) and maximum loan the court orders. */
struct CrownLoanOrder {
	CompanyID company = CompanyID::Invalid(); ///< The company.
	Money cancelled = 0; ///< Principal of upstream's loan the settlement ended (Company::current_loan falls by it).
	std::optional<Money> max_loan{}; ///< The maximum loan to set (Company::max_loan), if any: the court freezes it, then restores it.
};

/** What the court did, for the log and the newspaper. */
enum class InsolvencyEventKind : uint8_t {
	Filed, ///< The company filed for restructuring.
	ProceedingsOpened, ///< The court opened restructuring proceedings after a default.
	Settled, ///< The court settled a restructuring.
	ProbationEnded, ///< A probation ended.
	LiquidationOpened, ///< The court put the company into liquidation (default without the right to restructure).
	AuctionsOpened, ///< A company in liquidation was not sold: its assets are auctioned.
	Sold, ///< A company was sold as a whole (going concern, or upstream's takeover); the price paid its creditors.
	Dissolved, ///< A company's estate was paid out before its removal.
	ClawedBack, ///< The court took dividends back from the founder's fortune.

	End, ///< End marker.
};

/** One event of the court. */
struct InsolvencyEvent {
	InsolvencyEventKind kind = InsolvencyEventKind::End; ///< What happened.
	CompanyID company = CompanyID::Invalid(); ///< The company concerned.
	CompanyID other = CompanyID::Invalid(); ///< The buyer of a sale; otherwise invalid.
	Money amount = 0; ///< The money concerned: claims settled, price, estate, clawback.
	Money paid = 0; ///< Sold, dissolved: what the creditors received; settled: the restructured loan.
	Money lost = 0; ///< What the creditors lost.
	Money residual = 0; ///< Sold, dissolved: what the shareholders received.
	BasisPoints stake_before{0}; ///< Settled: the founder's share before.
	BasisPoints stake_after{0}; ///< Settled: the founder's share afterwards.
	TimerGameEconomy::Date date{}; ///< The next date that matters: the settlement, the end of a phase or of the probation.
};

/** Everything an operation of the court changed outside its own state. */
struct InsolvencySettlement {
	DebtSettlement debt{}; ///< The banks' and the instruments' part (payments, ended claims, the new loan, seizures, auctions).
	StockSettlement stock{}; ///< The exchange's part (new shares, the residual, a claw-back); the model applied the shares and fortunes.
	std::vector<InsolvencyCashFlow> flows{}; ///< The court's own cash flows.
	std::vector<CrownLoanOrder> crown{}; ///< Changes of upstream's loan and maximum loan.
	std::vector<InsolvencyEvent> events{}; ///< Events to log and announce.
};

#endif /* INSOLVENCY_TYPE_H */
