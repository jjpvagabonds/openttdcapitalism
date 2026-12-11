/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file tender_book.h The book of tender offers as a self-contained domain model.
 *
 * #TenderBook keeps every open offer and the failed bidders' waiting periods, and acts on the models it
 * is given (#TenderModels): the stock exchange (shares, prices, the market's reaction), the banks (the
 * financing drawn at the launch and repaid at the close) and the debt market (the shares bought pledged
 * to the bank that financed them). It knows nothing of the game: what it reads comes through a
 * #DebtEnvironment, the climate and the date through a #CreditContext, random numbers are passed in.
 *
 * Why not the offer protocol (offer_book.h): an #OfferBook offer is bilateral (one addressee answers),
 * immutable (terms change by withdrawing and making a new one) and lapses unanswered. A tender offer is
 * public (every holder and the public answer, each for itself), is raised in place (the holders' tenders
 * stand), competes with other offers for the same target under a common closing day, and closes with a
 * resolution instead of lapsing. Forcing that into the protocol would have special-cased every one of
 * its operations, so tenders keep their own book; the protocol stays what loans and treaties need.
 *
 * Every action is a quote/execute pair (the command's test run is the quote); every operation returns a
 * #TenderSettlement that the caller applies.
 */

#ifndef TENDER_BOOK_H
#define TENDER_BOOK_H

#include "debt_market.h"
#include "stock_market.h"
#include "tender_calc.h"

/** The models a tender offer acts on. */
struct TenderModels {
	StockMarket &stock; ///< Shares, prices, the market's reaction.
	CreditMarket &banks; ///< The financing; court orders and ratings.
	DebtMarket &debt; ///< Liens: pledged shares, the shares bought pledged to the bank.
};

/** The open tender offers and the bidders waiting to bid again. */
class TenderBook {
public:
	std::vector<TenderOffer> offers; ///< The open offers, in the order of their numbers. Change only through the operations below; the savegame code loads it directly.
	std::vector<TenderCooldown> cooldowns; ///< Failed bidders waiting, in the order they failed.
	uint32_t next_id = 1; ///< Number of the next offer; numbers are never reused.
	std::vector<TenderResult> results; ///< The record of recent takeovers: how the last #TENDER_RESULTS_KEPT offers ended, oldest first.

	void Clear();

	/* What is open. */
	const TenderOffer *Find(uint32_t id) const;
	std::vector<const TenderOffer *> ForTarget(CompanyID target) const;
	bool IsInPlay(CompanyID target) const;
	const TenderOffer *FindBidFor(CompanyID bidder, CompanyID target) const;
	SharePrice GetBestPrice(CompanyID target, uint32_t excluded = 0) const;
	size_t CountOffersBy(CompanyID bidder) const;
	Money GetEscrow(CompanyID bidder) const;
	std::array<Money, LENDER_COUNT> GetCommittedCollateral(CompanyID bidder) const;
	bool IsCoolingOff(CompanyID bidder, CompanyID target, TimerGameEconomy::Date today) const;
	TimerGameEconomy::Date GetCooldownEnd(CompanyID bidder, CompanyID target) const;
	ShareCount GetFreeShares(CompanyID holder, CompanyID target, const TenderModels &models) const;

	/* What the market and the bidders' bankers see. */
	TenderAcceptanceInputs GetAcceptanceInputs(CompanyID target, SharePrice price, const TenderModels &models) const;
	SharePrice GetMaximumPrice(CompanyID target, SharePrice min_price, const TenderModels &models) const;
	TenderOutcomeInputs GetOutcomeInputs(const TenderOffer &offer, const TenderModels &models) const;
	BasisPoints GetSuccessChance(const TenderOffer &offer, const TenderModels &models) const;
	void UpdateBidSupport(CompanyID target, TenderModels &models) const;

	/* Actions. */
	TenderQuote Quote(const TenderRequest &request, const TenderModels &models, const DebtEnvironment &env, const CreditContext &context) const;
	TenderSettlement Execute(const TenderRequest &request, TenderModels &models, const DebtEnvironment &env, const CreditContext &context);

	/* The close and the ends of offers. */
	std::vector<CompanyID> GetTargetsDue(TimerGameEconomy::Date today) const;
	TenderSettlement Close(CompanyID target, uint32_t random, TenderModels &models, const DebtEnvironment &env, const CreditContext &context);
	TenderSettlement VoidForCompany(CompanyID company, bool repay_bids_for_it, TenderModels &models, const DebtEnvironment &env, const CreditContext &context);
	TenderSettlement VoidBidsOf(CompanyID bidder, TenderModels &models);
	void ExpireCooldowns(TimerGameEconomy::Date today);
	void RecordResults(std::span<const TenderEvent> events, TimerGameEconomy::Date today);
	void RemoveCompany(CompanyID company);

	std::optional<std::string> FindInconsistency() const;

private:
	TenderOffer *FindMutable(uint32_t id);
	TenderQuote QuoteLaunch(const TenderRequest &request, const TenderModels &models, const DebtEnvironment &env, const CreditContext &context) const;
	TenderQuote QuoteRaise(const TenderRequest &request, const TenderModels &models, const DebtEnvironment &env, const CreditContext &context) const;
	TenderQuote QuoteWithdraw(const TenderRequest &request, const TenderModels &models) const;
	TenderQuote QuoteTender(const TenderRequest &request, const TenderModels &models) const;
	TenderRefusal CheckBidder(CompanyID bidder, const TenderModels &models, const DebtEnvironment &env) const;
	TenderRefusal QuoteFinancing(CompanyID bidder, const TenderRequest &request, ShareCount shares, Money collateral_before, Money borrowed_before, Money escrow_added, const TenderModels &models, const DebtEnvironment &env, const CreditContext &context, TenderQuote &quote) const;
	TimerGameEconomy::Date GetClosingDay(CompanyID target, const CreditContext &context) const;
	void SetClosingDay(CompanyID target, TimerGameEconomy::Date closes);
	void PayFee(CompanyID bidder, Money fee, TenderSettlement &settlement) const;
	void DrawFinancing(CompanyID bidder, Lender lender, Money amount, Money collateral_added, TenderModels &models, const DebtEnvironment &env, const CreditContext &context, TenderSettlement &settlement) const;
	void RepayFinancing(CompanyID bidder, Lender lender, Money amount, TenderModels &models, const DebtEnvironment &env, const CreditContext &context, TenderSettlement &settlement) const;
	TenderOffer TakeOffer(uint32_t id);
	void EndOffer(const TenderOffer &offer, TenderEventKind kind, bool repay, bool penalise, TenderModels &models, const DebtEnvironment &env, const CreditContext &context, TenderSettlement &settlement);
};

CompanyAccounts GetTenderAccountsAfter(CompanyID company, const DebtEnvironment &env, const TenderSettlement &settlement);

#endif /* TENDER_BOOK_H */
