/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file debt_market.h The debt market: bonds, loans between companies, their offers, liens and
 * auctions, tied to the banks' credit market, as a self-contained domain model.
 *
 * Each instrument has its own model (bond_book.h, company_loan_book.h, offer_book.h,
 * lien_registry.h, auction_house.h); the debt market owns them and does what involves more than one:
 * - one balance sheet: FillAccounts() adds every bond and loan as a debt position, every loan to
 *   another company as an asset (at what it is worth) and the lending value of collateral pledged to
 *   each bank, so the credit market's balance sheet, rating, limits and arrears see them all;
 * - the monthly debt service in order of seniority: the banks, then the bondholders, then the lending
 *   companies, from the available cash; then the one record of arrears is brought up to date;
 * - seizure of collateral when a secured debt is in default beyond its grace, its auction (or its
 *   keeping by a lending company) and the split of the proceeds;
 * - what happens when a company merges or ceases to exist;
 * - the claims on a company with their seniority and security (GetClaims()), for the insolvency ladder.
 *
 * Like the credit market it knows nothing of the game: what it reads of companies and assets comes
 * through a #DebtEnvironment, the climate and the date in a #CreditContext. Every action is a
 * quote/execute pair (the command's test run is the quote); every operation returns a #DebtSettlement
 * with the cash flows, asset transfers and events the caller applies.
 */

#ifndef DEBT_MARKET_H
#define DEBT_MARKET_H

#include "auction_house.h"
#include "bond_book.h"
#include "company_loan_book.h"
#include "credit_market.h"
#include "lien_registry.h"
#include "offer_book.h"
#include "pledge_asset.h"
#include "restructured_loan_book.h"

/** What the debt market reads of the game: the companies, their figures and the assets. */
class DebtEnvironment {
public:
	virtual ~DebtEnvironment() = default;

	/**
	 * Check whether a company exists (and so may deal in debt).
	 * @param company The company.
	 * @return True when it exists.
	 */
	virtual bool IsCompany(CompanyID company) const = 0;

	/**
	 * Check whether a company is listed on the stock exchange (only listed companies issue bonds).
	 * @param company The company.
	 * @return True when listed.
	 */
	virtual bool IsListed(CompanyID company) const = 0;

	/**
	 * Get the cash a company may spend.
	 * @param company The company.
	 * @return Its available cash.
	 */
	virtual Money GetAvailableCash(CompanyID company) const = 0;

	/**
	 * Get a company's figures for its balance sheet, the debt market's part included (FillAccounts()).
	 * @param company The company.
	 * @return The figures.
	 */
	virtual CompanyAccounts GetAccounts(CompanyID company) const = 0;

	/**
	 * Get the classes of pledgeable assets.
	 * @return The classes.
	 */
	virtual const PledgeAssets &GetAssets() const = 0;

	/**
	 * Get the insolvency court order a company is under (the banks keep it with the credit record).
	 * @param company The company.
	 * @return The restriction; CourtRestriction::None unless a court restricts the company.
	 */
	virtual CourtRestriction GetCourt([[maybe_unused]] CompanyID company) const { return CourtRestriction::None; }
};

/** An amount of money per company, indexed by the company. */
using CompanyMoney = TypedIndexContainer<std::array<Money, MAX_COMPANIES>, CompanyID>;

/** The debt market. */
class DebtMarket {
public:
	BondBook bonds; ///< Every bond.
	CompanyLoanBook loans; ///< Every loan between companies.
	OfferBook<LoanProposal> offers; ///< Open offers and requests of loans between companies.
	LienRegistry liens; ///< Every lien.
	AuctionHouse auctions; ///< Every open auction.
	RestructuredLoanBook restructured; ///< Every term loan a restructuring left.

	void Clear();

	/* The balance sheet. */
	void FillAccounts(CompanyID company, CompanyAccounts &accounts, const CreditMarket &banks, const PledgeAssets &assets) const;
	Money GetDebt(CompanyID company) const;
	Money GetArrears(CompanyID company) const;
	bool IsInArrears(CompanyID company, const CreditMarket &banks) const;
	Money GetLoanValue(const CompanyLoan &loan, const CreditMarket &banks, const PledgeAssets &assets) const;
	static BasisPoints GetDebtorRecovery(CompanyID debtor, const CreditMarket &banks);
	Money GetReceivablesValue(CompanyID lender, const CreditMarket &banks, const PledgeAssets &assets) const;
	Money GetCollateralValue(const DebtRef &debt, const PledgeAssets &assets) const;
	Money GetOwed(const DebtRef &debt, const CreditMarket &banks) const;
	Money GetOwedTo(const DebtRef &debt, const Creditor &creditor, const CreditMarket &banks) const;
	bool IsDueForSeizure(const Lien &lien, const CreditMarket &banks) const;
	std::vector<DebtClaim> GetClaims(CompanyID debtor, Money crown_loan, const CreditMarket &banks, const PledgeAssets &assets, const CreditContext &context) const;

	/* Bonds. */
	BondQuote QuoteBondIssue(CompanyID company, uint8_t term_years, Money face, const CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context) const;
	DebtSettlement IssueBond(CompanyID company, uint8_t term_years, Money face, CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context);
	BondQuote QuoteBondRedemption(CompanyID company, uint32_t bond, const DebtEnvironment &env, const CreditContext &context) const;
	DebtSettlement RedeemBond(CompanyID company, uint32_t bond, CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context);

	/* Loans between companies. */
	CompanyLoanQuote QuoteLoanProposal(CompanyID proposer, CompanyID counterparty, bool by_lender, const CompanyLoanTerms &terms, const CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context) const;
	DebtSettlement ProposeLoan(CompanyID proposer, CompanyID counterparty, bool by_lender, const CompanyLoanTerms &terms, const CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context);
	CompanyLoanQuote QuoteLoanAcceptance(CompanyID by, uint32_t offer, const CompanyLoanTerms &seen, const CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context) const;
	DebtSettlement AcceptLoan(CompanyID by, uint32_t offer, const CompanyLoanTerms &seen, CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context);
	DebtRefusal QuoteLoanAnswer(CompanyID by, uint32_t offer, CompanyLoanAction action, const CreditContext &context) const;
	DebtSettlement AnswerLoan(CompanyID by, uint32_t offer, CompanyLoanAction action, const CreditContext &context);
	CompanyLoanQuote QuoteLoanRepayment(CompanyID by, uint32_t loan, Money amount, const DebtEnvironment &env, const CreditContext &context) const;
	DebtSettlement RepayLoan(CompanyID by, uint32_t loan, Money amount, CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context);

	/* Liens. */
	LienQuote QuotePledge(CompanyID company, Lender lender, const AssetRef &asset, const CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context) const;
	DebtSettlement Pledge(CompanyID company, Lender lender, const AssetRef &asset, const CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context);
	LienQuote QuoteRelease(CompanyID company, uint32_t lien, const CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context) const;
	DebtSettlement Release(CompanyID company, uint32_t lien, const CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context);

	/* Auctions. */
	DebtRefusal QuoteBid(CompanyID company, uint32_t auction, Money amount, const CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context) const;
	DebtSettlement Bid(CompanyID company, uint32_t auction, Money amount, const CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context);
	DebtRefusal QuoteWithdrawBid(CompanyID company, uint32_t auction, const CreditContext &context) const;
	DebtSettlement WithdrawBid(CompanyID company, uint32_t auction, const CreditContext &context);

	/* Restructured loans. */
	RestructuredLoanQuote QuoteRestructuredRepayment(CompanyID company, uint32_t loan, Money amount, const CreditMarket &banks, const DebtEnvironment &env) const;
	DebtSettlement RepayRestructured(CompanyID company, uint32_t loan, Money amount, CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context);

	/* Periodic work. */
	void AccrueDay(const CreditMarket &banks);
	DebtSettlement RunMonth(CompanyID company, CompanyAccounts accounts, CreditMarket &banks, const PledgeAssets &assets, const CreditContext &context, uint days_in_month, bool new_quarter);
	DebtSettlement SeizeDefaulted(CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context);
	DebtSettlement CloseAuction(uint32_t id, CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context, CompanyMoney *committed = nullptr);
	DebtSettlement LapseOffers(const CreditContext &context);

	/* Companies merging and ending. */
	DebtSettlement SettleBoughtOutShares(CompanyID issuer, SharePrice price, CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context);
	DebtSettlement TransferCompany(CompanyID from, CompanyID to);
	DebtSettlement RemoveCompany(CompanyID company, CompanyID successor, const CreditMarket &banks, const PledgeAssets &assets);
	DebtSettlement ApplySeizedDividends(CompanyID issuer, SharePrice dividend, CreditMarket &banks);

	/* Tender offers (tender_book.h) and the mergers they lead to. */
	uint32_t PledgeAcquired(CompanyID company, Lender lender, const AssetRef &asset, const CreditContext &context, DebtSettlement &settlement);
	MergerPledgeTerms GetMergerPledgeTerms(CompanyID acquirer, CompanyID target, const CompanyAccounts &merged, const CreditMarket &banks, const PledgeAssets &assets, const CreditContext &context) const;
	DebtSettlement ReleaseMergerPledges(CompanyID acquirer, CompanyID target, const MergerPledgeTerms &terms, CreditMarket &banks);

	/* What an insolvency court does with the instruments (insolvency_court.h). */
	Money Recover(const AuctionClaim &claim, Money amount, CreditMarket &banks, DebtSettlement &settlement);
	Money EndClaim(const DebtRef &debt, const Creditor &creditor, CreditMarket &banks, DebtSettlement &settlement);
	void SeizeAllLiens(CompanyID owner, CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context, DebtSettlement &settlement);
	void SellReceivables(CompanyID lender, const CreditMarket &banks, const PledgeAssets &assets, DebtSettlement &settlement);
	void EndLien(uint32_t id, DebtSettlement &settlement);

	std::optional<std::string> FindInconsistency() const;

private:
	BondIssueRequest MakeBondIssueRequest(CompanyID company, uint8_t term_years, Money face, const CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context) const;
	CompanyAccounts GetAccountsAfter(CompanyID company, const DebtEnvironment &env, const DebtSettlement &settlement) const;
	void CancelAuctionOf(const Lien &lien, DebtSettlement &settlement);
	DebtRefusal CheckSecurity(CompanyID borrower, CompanyID lender, const CompanyLoanTerms &terms, const PledgeAssets &assets) const;
	void RemoveLien(uint32_t id, DebtEventKind kind, DebtSettlement &settlement);
	void ReleaseLiensOnLoan(uint32_t loan, DebtSettlement &settlement);
	void CloseRepaidLoans(DebtSettlement &settlement);
	void SeizeLien(uint32_t id, CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context, DebtSettlement &settlement);
	void CollectTrivialArrears(CompanyID company, CompanyAccounts &accounts, CreditMarket &banks, const PledgeAssets &assets, const CreditContext &context, DebtSettlement &settlement);
};

#endif /* DEBT_MARKET_H */
