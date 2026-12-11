/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file tender_type.h Types of tender offers: a shareholder's announced, financed and contestable bid
 * for the shares of a listed company it does not own (GAME_PLAN.md §5.2).
 *
 * A tender offer is public and slow: it is announced to everyone, stays open for months, is paid for
 * out of money held in escrow, and closes on a fixed day on which the public and the holders that
 * tendered sell their shares at the offer price. Rival bidders may compete, the first bidder may raise,
 * the target may defend; the book (tender_book.h) resolves the contest at its close.
 */

#ifndef TENDER_TYPE_H
#define TENDER_TYPE_H

#include "../timer/timer_game_economy.h"
#include "debt_type.h"
#include "stock_type.h"

/** Actions of the tender offer command (#CMD_TENDER_OFFER). The numeric values are sent over the network: append only. */
enum class TenderAction : uint8_t {
	Launch, ///< Announce an offer for a company's shares: price, shares sought, condition and financing.
	Raise, ///< Improve an open offer of one's own: a higher price, more shares or a softer condition, and its financing.
	Withdraw, ///< Withdraw an open offer of one's own; only allowed once a rival offers a higher price.
	Tender, ///< A holder tenders shares of the target to an open offer (replacing what it tendered before).
	Untender, ///< A holder takes back every share it tendered to an open offer.

	End, ///< End marker.
};

/** Why a tender action is refused. Every query that checks an action returns one; the command turns it into an error message. */
enum class TenderRefusal : uint8_t {
	None, ///< The action is allowed.
	ExchangeDisabled, ///< The stock exchange (or the corporate layer) is switched off.
	InvalidCompany, ///< A company involved does not exist.
	InvalidAction, ///< Unknown action.
	InvalidAmount, ///< A price, a number of shares, a condition or an amount is impossible.
	OwnCompany, ///< A company cannot bid for its own shares (that is a buyback).
	NotListed, ///< The target is not listed.
	TargetInCourt, ///< The target is in insolvency proceedings or in liquidation: the court decides its fate.
	CourtOrder, ///< The bidder is on probation or before the court: it buys no companies.
	InArrears, ///< The bidder is in arrears with a creditor: its money is its creditors'.
	StakeTooSmall, ///< Only a holder of a quarter of the shares may put a company in play; once it is, anyone may compete.
	AlreadyBidding, ///< The company has an open offer for this target already: it raises that one instead.
	TooManyOffers, ///< The company has as many open offers as allowed.
	CoolingOff, ///< The company's last offer for this target failed recently: it waits before bidding again.
	PriceTooLow, ///< The price is below the minimum premium over the market price.
	BelowRivalOffer, ///< The price does not beat the best rival offer by the minimum step.
	TooFewShares, ///< The offer seeks fewer shares than the minimum.
	TooManyShares, ///< More shares are sought than the public and the other holders own.
	ConditionUnreachable, ///< The condition cannot be met even if every share sought is bought.
	NotEnoughCash, ///< Cash and the financing together do not cover the escrow and the fee.
	FinancingRefused, ///< The bank does not lend that much against the offer (see the bank's own reason).
	NoPledgesTaken, ///< The bank chosen for the financing does not lend against shares.
	UnknownOffer, ///< No such open offer.
	NotBidder, ///< Only the bidder may raise or withdraw its offer.
	NoRaisesLeft, ///< The offer has been raised as often as allowed.
	NotBetter, ///< A raise must improve the terms (price, shares sought, condition) and may worsen none.
	WithdrawalNotAllowed, ///< An offer is binding; it may be withdrawn only when a rival offers a higher price.
	IsBidder, ///< A bidder does not tender to its own offer.
	NoShares, ///< The company holds no shares of the target that are free to tender (or fewer than it tendered).
	Pledged, ///< The shares are pledged as security: they cannot be tendered until the pledge ends.
	NothingTendered, ///< The company has tendered nothing to this offer.
	PriceTooHigh, ///< The price is above the one at which the whole float is expected to tender: more buys no shares, it only gives money away (a rival may still be beaten by the minimum step).

	End, ///< End marker.
};

/** How an offer ends, or what happened to it. Saved in no savegame; for the log, the news and the tests. */
enum class TenderEventKind : uint8_t {
	Launched, ///< An offer was launched (the first for its target).
	Contested, ///< A rival offer was launched for a target that is in play.
	Raised, ///< A bidder raised its offer.
	Tendered, ///< A holder tendered shares.
	Untendered, ///< A holder took its shares back.
	Succeeded, ///< The offer closed and bought shares.
	ConditionFailed, ///< The offer closed without enough acceptances for its condition: nothing was bought.
	Outbid, ///< The offer closed because a rival offer succeeded.
	Withdrawn, ///< The bidder withdrew its outbid offer.
	Void, ///< The offer ended without fault of the bidder: the target or the bidder ceased to exist, merged, or went before the court.

	End, ///< End marker.
};

/** One open tender offer. */
struct TenderOffer {
	uint32_t id = 0; ///< The offer's number; never reused.
	CompanyID bidder = CompanyID::Invalid(); ///< The company that bids.
	CompanyID target = CompanyID::Invalid(); ///< The company whose shares it bids for.
	SharePrice price{0}; ///< The price per share.
	ShareCount sought{0}; ///< The most shares the bidder buys.
	/**
	 * The condition: the offer succeeds only if the bidder then holds more than this share of the
	 * target's shares; zero for an unconditional offer, 50 % for "control".
	 */
	BasisPoints condition{0};
	TimerGameEconomy::Date launched{}; ///< When the offer was launched.
	TimerGameEconomy::Date closes{}; ///< The day it closes (the first of a month); every offer for the same target closes on the same day.
	Money escrow = 0; ///< Cash held for the offer: the most it can cost (price times shares sought). It stays in the bidder's accounts but cannot be spent on anything else.
	Lender lender = Lender::End; ///< The bank that finances the offer against the shares it buys; Lender::End for none.
	Money borrowed = 0; ///< What the bank lent for the offer (part of the escrow).
	Money collateral = 0; ///< Lending value the bank counts while the offer is open: the shares sought at the offer price, as if pledged.
	uint8_t raises = 0; ///< How often the offer was raised.
	CompanyShares tendered{}; ///< Shares each other company has tendered, by holder.

	/**
	 * Compare two offers field by field.
	 * @param other The offer to compare with.
	 * @return True when both are identical.
	 */
	bool operator==(const TenderOffer &other) const = default;
};

/** A failed bidder waiting before it may bid for the same target again. */
struct TenderCooldown {
	CompanyID bidder = CompanyID::Invalid(); ///< The bidder.
	CompanyID target = CompanyID::Invalid(); ///< The company it bid for.
	TimerGameEconomy::Date until{}; ///< The first day it may bid again.

	/**
	 * Compare two cooldowns field by field.
	 * @param other The cooldown to compare with.
	 * @return True when both are identical.
	 */
	bool operator==(const TenderCooldown &other) const = default;
};

/** How an offer ended, kept in the record of recent takeovers (TenderBook::results) for the windows. */
struct TenderResult {
	uint32_t offer = 0; ///< The offer.
	TenderEventKind kind = TenderEventKind::End; ///< How it ended: succeeded, failed on its condition, outbid, withdrawn or void.
	CompanyID bidder = CompanyID::Invalid(); ///< The bidder; invalid once it ceased to exist.
	CompanyID target = CompanyID::Invalid(); ///< The target; invalid once it ceased to exist.
	SharePrice price{0}; ///< The offer's price.
	ShareCount bought{0}; ///< Succeeded: the shares bought.
	ShareCount tendered{0}; ///< Closed: the shares the public and the holders tendered to it.
	BasisPoints condition{0}; ///< Its condition.
	BasisPoints stake_after{0}; ///< Closed: the bidder's stake afterwards.
	Money amount = 0; ///< Succeeded: what it paid; otherwise what failing cost the bidder (zero for a void offer).
	TimerGameEconomy::Date ended{}; ///< When it ended.

	/**
	 * Compare two results field by field.
	 * @param other The result to compare with.
	 * @return True when both are identical.
	 */
	bool operator==(const TenderResult &other) const = default;
};

/** A tender action with everything the book needs to know of it. */
struct TenderRequest {
	TenderAction action = TenderAction::End; ///< The action.
	CompanyID actor = CompanyID::Invalid(); ///< The company acting (bidder or holder).
	uint32_t offer = 0; ///< The offer (raise, withdraw, tender, untender).
	CompanyID target = CompanyID::Invalid(); ///< The target (launch).
	SharePrice price{0}; ///< The price per share (launch, raise).
	ShareCount shares{0}; ///< Shares sought (launch, raise) or tendered (tender).
	BasisPoints condition{0}; ///< The condition (launch, raise): the bidder must end with more than this share.
	Lender lender = Lender::End; ///< The bank that finances (launch, raise); Lender::End for none.
	Money borrow = 0; ///< What to borrow from that bank against the offer (launch, raise).
};

/** The terms of a tender action as the book would execute it now, or why it is refused. */
struct TenderQuote {
	TenderRefusal refusal = TenderRefusal::None; ///< Why the action is refused; TenderRefusal::None when allowed.
	BankRefusal bank_refusal = BankRefusal::None; ///< For TenderRefusal::FinancingRefused: the bank's reason.
	SharePrice market_price{0}; ///< The target's market price without any offer (its fair value times the sentiment).
	SharePrice min_price{0}; ///< The lowest price allowed now: the minimum premium over the market price, or the step over the best rival offer.
	SharePrice max_price{0}; ///< The highest price allowed now: the one at which the whole float is expected to tender, or #min_price if that is higher (TenderBook::GetMaximumPrice()).
	SharePrice best_rival_price{0}; ///< The best price of another open offer for the target; zero if none.
	ShareCount shares{0}; ///< Shares sought (launch, raise) or tendered (tender, untender).
	ShareCount available{0}; ///< Shares that could be sought: the public float and the other holders' shares (founder's excluded).
	Money consideration = 0; ///< Launch, raise: the most the offer can cost (price times shares sought) — the escrow.
	Money escrow_added = 0; ///< Launch, raise: cash added to the escrow now.
	Money fee = 0; ///< Launch, raise: the advisers' fee paid now.
	Money borrow = 0; ///< Launch, raise: what the bank lends now.
	Money borrow_limit = 0; ///< Launch, raise: the most the chosen bank would lend against the offer now.
	Money collateral = 0; ///< Launch, raise: the lending value the bank counts while the offer is open.
	Money cash_needed = 0; ///< Launch, raise: cash the bidder needs besides the financing (escrow added + fee - borrowed).
	Money cash_available = 0; ///< Launch, raise: the bidder's cash that it may spend.
	TimerGameEconomy::Date closes{}; ///< Launch, raise: when the offers for the target close afterwards.
	Money failure_cost = 0; ///< Launch, raise, withdraw: what the bidder pays if the offer ends without buying.

	/**
	 * Get the most a launch or a raise may borrow: what the bank lends, never more than the cash it adds to
	 * the escrow (the rule of TenderBook::QuoteFinancing()).
	 * @return The amount; zero or more.
	 */
	Money GetMostBorrowed() const
	{
		return std::max<Money>(std::min(this->borrow_limit, this->escrow_added), 0);
	}

	/**
	 * Check whether the action is allowed.
	 * @return True when nothing refuses it.
	 */
	constexpr bool IsAllowed() const { return this->refusal == TenderRefusal::None; }

	/**
	 * Make the quote of a refused action.
	 * @param refusal Why it is refused.
	 * @return The quote, with no terms.
	 */
	static constexpr TenderQuote Refused(TenderRefusal refusal)
	{
		TenderQuote quote;
		quote.refusal = refusal;
		return quote;
	}
};

/** Who takes part in a cash flow of a tender offer besides what the stock exchange and the banks settle. */
enum class TenderParty : uint8_t {
	Company, ///< A company's cash, booked through the corporate ledger.
	Fees, ///< Advisers and the cost of failed bids: they leave the game economy.
};

/** One cash flow of a tender offer (fees and failure costs). The amounts of a settlement sum to zero. */
struct TenderCashFlow {
	TenderParty party = TenderParty::Company; ///< Who receives (positive) or pays (negative).
	CompanyID company = CompanyID::Invalid(); ///< The company, for TenderParty::Company.
	Money amount = 0; ///< Positive when the party receives money.
};

/** Something that happened to an offer, for the log, the newspaper and the tests. */
struct TenderEvent {
	TenderEventKind kind = TenderEventKind::End; ///< What happened.
	uint32_t offer = 0; ///< The offer.
	CompanyID bidder = CompanyID::Invalid(); ///< The bidder.
	CompanyID target = CompanyID::Invalid(); ///< The target.
	CompanyID holder = CompanyID::Invalid(); ///< The holder that tendered or took back shares; invalid otherwise.
	SharePrice price{0}; ///< The offer's price.
	ShareCount shares{0}; ///< Shares sought (launch, raise), tendered (tender), bought (success).
	Money amount = 0; ///< Launch, raise: the escrow; success: what was paid; failure: the failure cost.
	BasisPoints condition{0}; ///< The offer's condition.
	ShareCount public_tendered{0}; ///< Close: shares the public tendered.
	ShareCount companies_tendered{0}; ///< Close: shares the other holders tendered.
	BasisPoints stake_before{0}; ///< Close: the bidder's stake before.
	BasisPoints stake_after{0}; ///< Close: the bidder's stake after.
	TimerGameEconomy::Date closes{}; ///< Launch, raise: when the offer closes.
};

/**
 * Everything a tender operation changed outside the book: the exchange's part (shares bought, paid for,
 * threshold crossings; the model applied the shares itself), the banks' and the liens' part (the
 * financing drawn and repaid, the shares pledged to the bank), the fees, and the events.
 */
struct TenderSettlement {
	StockSettlement stock{}; ///< Purchases at the close: the bidder pays, the public and the holders receive.
	DebtSettlement debt{}; ///< The financing: draws, repayments, liens.
	std::vector<TenderCashFlow> flows{}; ///< Fees and failure costs.
	std::vector<TenderEvent> events{}; ///< What happened, in order.
};

/** What the public's decision to tender depends on (GetPublicAcceptance()). */
struct TenderAcceptanceInputs {
	SharePrice offer_price{0}; ///< The offer's price.
	SharePrice market_price{0}; ///< The target's market price without any offer (fair value times sentiment).
	SharePrice fair_value{0}; ///< The target's fair value per share.
	BasisPoints dividend_bonus{0}; ///< What the target's dividend record adds to its multiple (GetDividendRecordAdjustment()): holders of a reliable payer are loyal.
	BasisPoints credit_adjustment{0}; ///< What the target's rating does to its multiple (GetCreditValuationAdjustment()): holders of a shaky company are eager to sell.
};

/** What the public will tender at a price: the estimate a bidder's bankers give, not the draw of the close. */
struct TenderAcceptanceEstimate {
	SharePrice reservation_price{0}; ///< The price the public weighs the offer against: the higher of market price and fair value, times its loyalty.
	BasisPoints loyalty{0}; ///< How much more than that higher price the public holds out for (negative: eager to sell).
	BasisPoints premium{0}; ///< The offer's premium over the reservation price; may be negative.
	BasisPoints expected{0}; ///< The share of the public float expected to tender.
	BasisPoints low{0}; ///< The least it can be (the noise at its worst).
	BasisPoints high{0}; ///< The most it can be.
};

#endif /* TENDER_TYPE_H */
