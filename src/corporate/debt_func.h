/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file debt_func.h Queries of the debt instruments (bonds, loans between companies, their offers,
 * liens and auctions), for the GUI, the finance director and other systems.
 *
 * Everything a borrower, a lender and a bidder needs is answered here, nobody has to re-derive a rule.
 * The Quote...() functions run exactly the checks and pricing of #CMD_BOND, #CMD_COMPANY_LOAN and
 * #CMD_COLLATERAL; the Preview...() functions add what the action leaves behind, from an execution on
 * copies of the debt market and the banks. Queries that value a company take a #StockQueryBasis as
 * the stock exchange's do (StockQueryBasis::Now for commands and game logic, LastValuation for windows).
 *
 * While banking is off (or the corporate layer) none of these instruments exist: every action is
 * refused with DebtRefusal::BankingDisabled and the lists are empty. Loans between companies have
 * their own switch (corporate.company_loans): while it is off no loan can be offered, asked for or
 * accepted, but loans already made run to maturity.
 */

#ifndef DEBT_FUNC_H
#define DEBT_FUNC_H

#include "auction_type.h"
#include "bond_balance.h"
#include "company_loan_type.h"
#include "lien_type.h"
#include "stock_func.h"

bool AreCompanyLoansEnabled();

/* For the other systems of the corporate layer. */
int64_t GetPledgedShares(CompanyID holder, CompanyID issuer);
Money GetCompanyLoanReceivablesValue(CompanyID company);
Money GetCompanyInstrumentDebt(CompanyID company);
Money GetCompanyInstrumentArrears(CompanyID company);
void AddDebtInstrumentsToAccounts(CompanyID company, CompanyAccounts &accounts);
void TransferDebtInstruments(CompanyID from, CompanyID to);
void SettleBoughtOutPledges(CompanyID issuer, SharePrice price);
MergerPledgeTerms GetMergerPledgeTerms(CompanyID acquirer, CompanyID target, StockQueryBasis basis);
void SettleMergerPledges(CompanyID acquirer, CompanyID target);
void PayDividendsOnSeizedShares(CompanyID issuer, SharePrice dividend);

/** The terms a company would get for a bond of one term today. */
struct BondTermOffer {
	uint8_t term_years = 0; ///< The term.
	DebtRefusal refusal = DebtRefusal::None; ///< Why the company may not issue it now (DebtRefusal::AboveLeverageCap when the cap leaves less than the smallest issue).
	BondCouponBuildUp coupon{}; ///< The coupon and its parts.
	Money min_face = 0; ///< The smallest issue.
	Money max_face = 0; ///< The largest issue the leverage cap allows now.
	BasisPoints fee{0}; ///< The underwriting fee, a share of the face value.
	TimerGameEconomy::Date first_coupon{}; ///< The first coupon date of an issue today.
	TimerGameEconomy::Date maturity{}; ///< The maturity of an issue today.
};

/** One bond outstanding, for the issuer's windows. */
struct BondInfo {
	Bond bond{}; ///< The bond (face, coupon, dates, overdue amounts).
	Money next_coupon_amount = 0; ///< What the next coupon will be (with the principal at maturity).
	BondQuote redemption{}; ///< What redeeming it now would cost (or why not).
};

/** What an action on bonds would leave behind. */
struct BondPreview {
	BondQuote quote{}; ///< The terms; nothing below is filled in for a refused action.
	Money total_debt_after = 0; ///< The company's total debt afterwards.
	Money annual_interest_after = 0; ///< What all its debt costs a year afterwards, at this month's rates.
	CreditGrade grade_after = CreditGrade::End; ///< Its grade after the review the action triggers.
	int score_after = 0; ///< The score of that review.
	bool loan_called = false; ///< Whether a bank would call its loan (a covenant broken by the new grade).
};

/** One open offer or request of a loan between companies. */
struct LoanOfferInfo {
	uint32_t id = 0; ///< The offer.
	CompanyID from = CompanyID::Invalid(); ///< The proposer.
	CompanyID to = CompanyID::Invalid(); ///< The addressee.
	LoanProposal proposal{}; ///< Lender or borrower proposing, the terms, the borrower's grade when made.
	TimerGameEconomy::Date made{}; ///< When it was made.
	TimerGameEconomy::Date expires{}; ///< When it lapses.
	DebtRefusal accept_refusal = DebtRefusal::None; ///< Why the addressee could not accept it now; DebtRefusal::None when it could.
};

/** One loan between companies, for the lender's and the borrower's windows. */
struct CompanyLoanInfo {
	CompanyLoan loan{}; ///< The loan.
	Money monthly_interest = 0; ///< Interest of a month at the principal and the rate.
	Money value_to_lender = 0; ///< What the loan is worth to its lender (the borrower's grade and the collateral).
	std::vector<uint32_t> liens{}; ///< The liens securing it.
	Money collateral_value = 0; ///< What they are worth now.
	bool in_default = false; ///< Whether it is overdue beyond the grace period: the collateral is seized.
};

/** What an action on a loan between companies would leave behind. */
struct CompanyLoanPreview {
	CompanyLoanQuote quote{}; ///< The terms; nothing below is filled in for a refused action.
	Money borrower_debt_after = 0; ///< The borrower's total debt afterwards.
	CreditGrade borrower_grade_after = CreditGrade::End; ///< The borrower's grade afterwards.
	int borrower_score_after = 0; ///< The borrower's score afterwards.
	bool loan_called = false; ///< Whether a bank would call its loan to the borrower.
	Money lender_receivables_after = 0; ///< What the lender's loans to companies are worth afterwards.
};

/** One lien, for the windows of its owner and its creditor. */
struct LienInfo {
	Lien lien{}; ///< The lien.
	Money value = 0; ///< What the asset is worth now.
	Money lending_value = 0; ///< What a bank lends against it (zero for a company's lien).
	Money owed = 0; ///< What is owed on the debt it secures.
	DebtRefusal release_refusal = DebtRefusal::None; ///< Why its owner could not release it now.
};

/** What a company holds of another company's shares and how much of it is pledged. */
struct HoldingPledgeStatus {
	ShareCount held{0}; ///< Shares held.
	ShareCount pledged{0}; ///< Shares pledged (seized ones included).
	ShareCount free{0}; ///< Shares that may be sold or pledged.
	std::vector<uint32_t> liens{}; ///< The liens on them.
};

/** What a pledge or a release would leave behind. */
struct CollateralPreview {
	LienQuote quote{}; ///< The terms.
	Money available_after = 0; ///< What the bank would lend the company afterwards.
};

/** An open auction as a bidder sees it: sealed bids reveal nothing but their number. */
struct AuctionInfo {
	uint32_t id = 0; ///< The auction.
	AuctionReason reason = AuctionReason::Seizure; ///< Why the asset is sold.
	AssetRef asset{}; ///< What is sold.
	CompanyID seller = CompanyID::Invalid(); ///< Whose asset it is.
	Creditor creditor{}; ///< Who the proceeds pay first.
	TimerGameEconomy::Date opened{}; ///< When it opened.
	TimerGameEconomy::Date closes{}; ///< When it closes.
	Money reserve = 0; ///< The lowest valid bid; what the public pays without one.
	Money value_now = 0; ///< What the asset is worth now (at the settled price).
	BasisPoints stake{0}; ///< Shares: their share of the issuer.
	size_t bids = 0; ///< How many companies bid.
	Money own_bid = 0; ///< The viewer's bid; zero for none.
	DebtRefusal bid_refusal = DebtRefusal::None; ///< Why the viewer could not bid the reserve now.
};

/** What falls due in one economy year. */
struct DebtMaturityRung {
	TimerGameEconomy::Year year{}; ///< The year.
	Money banks = 0; ///< Bank principal with a deadline (an excess over a cut line, a called loan).
	Money bonds = 0; ///< Bond principal maturing.
	Money loans = 0; ///< Principal of loans from companies maturing.
	Money restructured = 0; ///< Installments of principal of a restructured loan.

	/**
	 * Get everything that falls due in the year.
	 * @return The sum of every kind of debt.
	 */
	Money GetTotal() const { return this->banks + this->bonds + this->loans + this->restructured; }
};

/** A company's debts by when they fall due. */
struct DebtMaturityLadder {
	Money overdue = 0; ///< What is overdue now.
	Money revolving = 0; ///< Bank debt without a deadline (the banks review it instead).
	std::vector<DebtMaturityRung> years{}; ///< What falls due, by year, from this year on; years without anything are left out.
};

std::array<BondTermOffer, BOND_TERM_COUNT> GetBondTermsOnOffer(CompanyID company, StockQueryBasis basis);
std::vector<BondInfo> GetCompanyBonds(CompanyID company);
BondQuote QuoteBondAction(CompanyID company, BondAction action, uint32_t subject, Money amount, StockQueryBasis basis);
BondPreview PreviewBondAction(CompanyID company, BondAction action, uint32_t subject, Money amount, StockQueryBasis basis);

std::vector<LoanOfferInfo> GetLoanOffers(CompanyID company);
std::vector<CompanyLoanInfo> GetCompanyLoans(CompanyID company);
CompanyLoanQuote QuoteCompanyLoanAction(CompanyID company, CompanyLoanAction action, CompanyID counterparty, uint32_t subject, const CompanyLoanTerms &terms, StockQueryBasis basis);
CompanyLoanPreview PreviewCompanyLoanAction(CompanyID company, CompanyLoanAction action, CompanyID counterparty, uint32_t subject, const CompanyLoanTerms &terms, StockQueryBasis basis);

std::vector<LienInfo> GetCompanyLiens(CompanyID company);
std::vector<LienInfo> GetLiensOnDebt(const DebtRef &debt);
HoldingPledgeStatus GetHoldingPledgeStatus(CompanyID holder, CompanyID issuer);
DebtRefusal QuoteCollateralAction(CompanyID company, CollateralAction action, uint32_t subject, Lender lender, const AssetRef &asset, Money amount, StockQueryBasis basis);
CollateralPreview PreviewCollateralAction(CompanyID company, CollateralAction action, uint32_t subject, Lender lender, const AssetRef &asset, StockQueryBasis basis);

std::vector<AuctionInfo> GetAuctions(CompanyID viewer);

DebtMaturityLadder GetDebtMaturityLadder(CompanyID company);
std::vector<DebtClaim> GetCompanyDebtClaims(CompanyID company);

StringID GetDebtRefusalMessage(DebtRefusal refusal);
std::string GetDebtRefusalReason(DebtRefusal refusal);
std::string_view GetDebtRefusalName(DebtRefusal refusal);

#endif /* DEBT_FUNC_H */
