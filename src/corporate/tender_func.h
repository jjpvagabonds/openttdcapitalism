/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file tender_func.h Queries of tender offers, for the GUI, the finance directors and other systems.
 *
 * QuoteTenderAction() runs exactly the checks and pricing of #CMD_TENDER_OFFER; PreviewTenderAction()
 * adds what the action would leave behind (from an execution on copies of the models). The estimate of
 * the public's acceptance is what a bidder's bankers know (its range), never the draw of the close. While
 * the stock exchange is closed there are no offers and every action is refused.
 */

#ifndef TENDER_FUNC_H
#define TENDER_FUNC_H

#include "stock_func.h"
#include "tender_type.h"

bool AreTenderOffersEnabled();
bool IsCompanyInTender(CompanyID company);
Money GetTenderEscrow(CompanyID company);
std::array<Money, LENDER_COUNT> GetTenderCommittedCollateral(CompanyID company);
void VoidTenderOffersBeforeCourt(CompanyID company);

/** One open offer as a company sees it. */
struct TenderOfferInfo {
	TenderOffer offer{}; ///< The offer: bidder, target, price, shares sought, condition, dates, escrow and financing.
	SharePrice market_price{0}; ///< The target's market price without any offer.
	SharePrice quoted_price{0}; ///< The target's price as the market quotes it now, moved towards the best offer.
	SharePrice fair_value{0}; ///< The target's fair value per share.
	BasisPoints premium_market{0}; ///< The offer's premium over the market price without any offer.
	BasisPoints premium_fair{0}; ///< The offer's premium over the fair value.
	bool best = false; ///< Whether it is the best offer for the target (the highest price; on equal prices the earlier).
	uint8_t raises_left = 0; ///< How often it may still be raised.
	BasisPoints bidder_stake{0}; ///< The bidder's stake now.
	BasisPoints stake_if_filled{0}; ///< The bidder's stake if every share sought is bought.
	TenderAcceptanceEstimate acceptance{}; ///< What the public is expected to tender at this price, and its range.
	ShareCount companies_tendered{0}; ///< Shares other companies have tendered (and hold free of pledges).
	BasisPoints success_chance{0}; ///< The chance it succeeds at the close as things stand.
	ShareCount viewer_held{0}; ///< The viewing company's holding of the target.
	ShareCount viewer_free{0}; ///< The part of it free of pledges, which it may tender.
	ShareCount viewer_tendered{0}; ///< What the viewing company tendered to this offer.
	uint months_left = 0; ///< Months to the close (at least one).
	Money failure_cost = 0; ///< What the bidder pays if the offer ends without buying (TENDER_FAILURE_COST of its escrow).
};

/** A tender action and what it would leave behind. */
struct TenderPreview {
	TenderQuote quote{}; ///< The terms, or why the action is refused; nothing below is filled in for a refused action.
	TenderAcceptanceEstimate acceptance{}; ///< Launch, raise: what the public is expected to tender at the price.
	BasisPoints success_chance{0}; ///< Launch, raise, tender: the offer's chance of success afterwards.
	BasisPoints stake_before{0}; ///< Launch, raise: the bidder's stake now.
	BasisPoints stake_if_filled{0}; ///< Launch, raise: its stake if every share sought is bought.
	SharePrice quoted_price_after{0}; ///< The target's quoted price afterwards (the market's reaction).
	std::array<Money, LENDER_COUNT> financing_limits{}; ///< Launch, raise: the most each bank that lends against shares would lend for the offer.
	Money cash_after = 0; ///< Launch, raise: the bidder's spendable cash afterwards (the escrow is held).
	BasisPoints premium_market{0}; ///< Launch, raise: the price's premium over the market price without any offer.
	BasisPoints premium_fair{0}; ///< Launch, raise: the price's premium over the fair value.
	Money proceeds_if_filled = 0; ///< Tender: what the shares tendered bring if every one is bought.
	BasisPoints fill_ratio{0}; ///< Tender: the share of a tendered share the offer is expected to buy afterwards (pro rata when over-subscribed).
	Money expected_proceeds = 0; ///< Tender: what the shares tendered are expected to bring.
};

/** What each defence would cost a company in play now. */
struct TenderDefenceCosts {
	bool in_play = false; ///< Whether an offer for the company is open.
	SharePrice market_price{0}; ///< The price without any offer: what the founder's shares count at.
	SharePrice quoted_price{0}; ///< The quoted price, moved towards the best offer.
	SharePrice best_offer{0}; ///< The best offer's price.
	CompanyID best_bidder = CompanyID::Invalid(); ///< Its bidder.
	BasisPoints best_condition{0}; ///< Its condition.
	BasisPoints best_success_chance{0}; ///< Its chance of success now.
	SharePrice injection_price{0}; ///< The price of new founder shares now (the quoted price or the fair value, whichever is higher).
	Money fortune = 0; ///< The founder's banked fortune.
	ShareCount injection_shares{0}; ///< The founder shares the whole fortune would buy.
	Money injection_score_cost = 0; ///< What injecting the whole fortune costs the founder's score: the price paid above the market price the new shares count at.
	BasisPoints best_stake_if_filled_after_injection{0}; ///< The best bidder's stake if its offer fills, after injecting the whole fortune.
	StockRange buyback{}; ///< The shares a buyback may take now (at most the month's volume), or why none.
	Money buyback_cost = 0; ///< What the largest buyback costs, fee included.
	BasisPoints buyback_premium{0}; ///< The buyback price's premium over the market price without the offer.
	StockRange dividend{}; ///< The dividends the retained profits pay for (they reach the public's loyalty only through the record, quarter by quarter).
	StockRefusal issue_refusal = StockRefusal::None; ///< Why an issue is refused now (an issue would frustrate the offer).
};

/** What a holder gets by tendering to an offer. */
struct TenderHolderView {
	TenderRefusal refusal = TenderRefusal::None; ///< Why it may not tender, if it may not.
	ShareCount held{0}; ///< Its holding.
	ShareCount pledged{0}; ///< The part pledged as security; it cannot be tendered.
	ShareCount free{0}; ///< The part it may tender.
	ShareCount tendered{0}; ///< What it tendered so far.
	SharePrice price{0}; ///< The offer's price.
	SharePrice market_price{0}; ///< The price without any offer: what it would fetch if the offer failed.
	Money proceeds_if_filled = 0; ///< What tendering the free shares brings if all of them are bought.
	BasisPoints fill_ratio{0}; ///< The share of a tendered share the offer is expected to buy (pro rata when over-subscribed).
	Money expected_proceeds = 0; ///< What tendering them is expected to bring: the part bought at the offer price.
	Money market_value = 0; ///< The free shares at the price without any offer.
	BasisPoints success_chance{0}; ///< The offer's chance of success.
};

/** The prices and the shares a bid (a launch or a raise) may name now: the limits of its order dialog. */
struct TenderBidRange {
	TenderRefusal refusal = TenderRefusal::None; ///< Why no bid is possible now whatever its terms (no stake, cooling off, arrears, ...); TenderRefusal::None when one may be.
	TenderOffer offer{}; ///< A raise: the offer as it stands.
	SharePrice market_price{0}; ///< The target's market price without any offer.
	SharePrice fair_value{0}; ///< The target's fair value per share.
	SharePrice min_price{0}; ///< The lowest price a launch may name (the minimum premium, or the step over the best rival); a raise: its own price, which a raise of the shares or the condition keeps.
	SharePrice raise_price{0}; ///< A raise: the lowest new price (the step over its own and every rival's).
	SharePrice full_price{0}; ///< The highest price the exchange accepts (TenderQuote::max_price): the lowest at which the public is expected to tender all it ever tenders (a higher price buys no more acceptance), or the step over a rival if that is higher. At least #min_price.
	ShareCount total_shares{0}; ///< The target's shares outstanding.
	ShareCount held{0}; ///< The bidder's holding.
	ShareCount available{0}; ///< The shares a bid may seek: the public's and the other holders' (the founder's never tender).
	ShareCount min_sought{0}; ///< The fewest shares the bid may seek (a raise: those its offer seeks).
	ShareCount step{0}; ///< The fewest shares a launch seeks: a natural step for seeking more.
	ShareCount control_shares{0}; ///< The shares the bidder must buy to hold more than half (control); zero when it does already.
	BasisPoints stake_now{0}; ///< The bidder's stake now.
	BasisPoints max_stake{0}; ///< The bidder's stake if it bought every available share: the most a condition can ask.
};

std::vector<TenderOfferInfo> GetTenderOffers(CompanyID viewer);
TenderBidRange GetTenderBidRange(CompanyID company, TenderAction action, CompanyID target, uint32_t offer);
std::vector<TenderCooldown> GetTenderCooldowns(CompanyID bidder);
std::span<const TenderResult> GetTenderResults();
TenderQuote QuoteTenderAction(CompanyID company, const TenderRequest &request);
TenderPreview PreviewTenderAction(CompanyID company, const TenderRequest &request);
TenderAcceptanceEstimate GetTenderAcceptanceEstimate(CompanyID target, SharePrice price);
TenderDefenceCosts GetTenderDefenceCosts(CompanyID target);
TenderHolderView GetTenderHolderView(CompanyID holder, uint32_t offer);
TimerGameEconomy::Date GetTenderCooldownEnd(CompanyID bidder, CompanyID target);

StringID GetTenderRefusalMessage(TenderRefusal refusal);
std::string GetTenderRefusalReason(TenderRefusal refusal, BankRefusal bank_refusal = BankRefusal::None, Lender lender = Lender::End);
std::string_view GetTenderRefusalName(TenderRefusal refusal);
std::string_view GetTenderEventName(TenderEventKind kind);

#endif /* TENDER_FUNC_H */
