/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file finance_director_type.h Types of the finance director: personalities, the snapshot a
 * director decides on, and the actions it decides to take.
 *
 * Script AIs know nothing of the corporate layer, so every AI company gets a built-in finance
 * director. Once a month a pure decision function (finance_director_calc.h) looks at a
 * #DirectorSnapshot of the company and the market, asks a #DirectorExchange for every price, and
 * returns #DirectorAction%s; the shell (finance_director.cpp) executes them through the same
 * commands a player uses.
 */

#ifndef FINANCE_DIRECTOR_TYPE_H
#define FINANCE_DIRECTOR_TYPE_H

#include "climate_type.h"
#include "insolvency_type.h"
#include "stock_type.h"

/** The character of a finance director. Saved: append only. */
enum class DirectorPersonality : uint8_t {
	Conservative, ///< Lists late and small, never gives up control, pays high and steady dividends, invests in dividend payers only, never raids, defends early.
	Opportunist, ///< Times the market: lists and issues while shares are dear, buys rivals whose outlook pays, sells them when dear; raids bargains only when directors are aggressive.
	Raider, ///< Lists at once and big to raise capital, pays little, builds stakes in companies whose founders gave up control and merges them.

	End, ///< End marker; number of personalities.
};

/** Number of personalities. */
static constexpr size_t DIRECTOR_PERSONALITY_COUNT = to_underlying(DirectorPersonality::End);

/** How readily finance directors raid: the values of the setting corporate.ai_finance_aggression. Append only. */
enum class DirectorAggression : uint8_t {
	Passive, ///< Never raid anyone; directors still list, pay dividends, issue, invest and defend.
	Normal, ///< Raiders take over companies, AI or human, whose founders hold less than half of the shares.
	Aggressive, ///< Raids start on dearer targets and commit more of the cash; opportunists raid bargains too.

	End, ///< End marker; number of levels.
};

/** Number of aggression levels. */
static constexpr size_t DIRECTOR_AGGRESSION_COUNT = to_underlying(DirectorAggression::End);

/** How a director goes about listing its company. */
enum class DirectorListingStyle : uint8_t {
	WhenCalm, ///< Lists when it needs capital, or once it has waited a while and the economy is not in a slump.
	WhenSharesAreDear, ///< Lists when it needs capital or when the market pays a high multiple.
	AtOnce, ///< Lists as soon as the exchange allows it.
};

/** Whether and what a director raids. */
enum class DirectorRaidStyle : uint8_t {
	Never, ///< Never builds a stake towards control.
	Bargains, ///< Raids only targets trading well below fair value, and only when directors are aggressive.
	Vulnerable, ///< Raids any affordable company whose founder holds less than half.
};

/** How dangerous the largest holding of another company in a director's company is. Ordered: a larger value is a larger threat. */
enum class DirectorThreat : uint8_t {
	None, ///< No other company holds a disclosed stake (5 %).
	Watch, ///< A disclosed stake, but either below 10 % or unable to win control: the founder and the other holders keep half.
	Contested, ///< A stake of at least 10 % whose holder could buy control from the public float.
	Serious, ///< A stake of at least 25 % whose holder could buy control from the public float.
	Critical, ///< The holder could complete control within a few months, or holds it already.

	End, ///< End marker; in a profile: never.
};

/** What a director does: one command. */
enum class DirectorActionKind : uint8_t {
	Ipo, ///< List the company (#StockCapitalAction::Ipo).
	Issue, ///< Follow-on issue (#StockCapitalAction::Issue).
	Buyback, ///< Buy back own shares (#StockCapitalAction::Buyback).
	InjectFortune, ///< Founder capital injection (#StockCapitalAction::InjectFortune).
	SetDividend, ///< Set the quarterly dividend (#StockCapitalAction::SetDividend).
	Buy, ///< Buy shares of another company (#StockTradeAction::Buy).
	Sell, ///< Sell shares of another company (#StockTradeAction::Sell).
	Merge, ///< Merge a controlled company (#StockControlAction::Merge).

	End, ///< End marker.
};

/** Why a director takes an action. Each reason names one rule of finance_director_calc.cpp. */
enum class DirectorReason : uint8_t {
	ListForCapital, ///< Listing: the company has borrowed most of what it can and has no spare cash.
	ListWhileSharesAreDear, ///< Listing: the market pays a high multiple.
	ListAtOnce, ///< Listing: a raider lists as soon as it may.
	ListWhenCalm, ///< Listing: eligible for a while, and the economy is not in a slump.
	ListAfterWaiting, ///< Listing: eligible so long that the director stops waiting for better conditions.
	IssueForCapital, ///< Issue: short of cash, and the shares trade at a fair price.
	IssueWhileSharesAreDear, ///< Issue: an opportunist sells equity while the market pays a high multiple.
	DividendStart, ///< Dividend: the first dividend, or one resumed after a pause.
	DividendRaise, ///< Dividend: earnings and cash allow a higher dividend.
	DividendTrim, ///< Dividend: earnings no longer cover the dividend.
	DividendCutCashTight, ///< Dividend: the payout would eat into the cash the business needs.
	DividendCutProfits, ///< Dividend: the retained earnings no longer cover a quarter of it, or the company is in arrears with a bank; cut before it is missed.
	DividendDefence, ///< Dividend: raised to make a threatening stake dearer to complete.
	BuybackDefence, ///< Buyback: lifts the founder's stake against a threatening holder.
	InjectDefence, ///< Injection: the founder's fortune buys back control against a threatening holder.
	BuyOutlook, ///< Buy: an investment in a rival whose dividend and fading news promise clearly more than the fees.
	BuyTowardsControl, ///< Buy: a raid; the stake grows towards control of the target.
	BuyToehold, ///< Buy: a raid's first stage; a stake in a company whose founder is close to giving up control, held until the founder dilutes.
	SellOvervalued, ///< Sell: the holding trades well above fair value.
	SellOutlook, ///< Sell: the holding's outlook turned negative, after the minimum holding period.
	SellForCash, ///< Sell: the company is short of cash.
	SellWeakIssuer, ///< Sell: a conservative leaves an issuer that stopped paying or makes losses.
	MergeControlled, ///< Merge: the director controls the target and can pay the buy-out and carry its debts.

	End, ///< End marker.
};

/** One action a director decided to take. */
struct DirectorAction {
	DirectorActionKind kind = DirectorActionKind::End; ///< The command.
	DirectorReason reason = DirectorReason::End; ///< The rule that chose it.
	CompanyID other = CompanyID::Invalid(); ///< The issuer of a trade, the target of a merger, or the holder a defence answers; otherwise invalid.
	int64_t amount = 0; ///< The command's amount: shares (IPO, issue, buyback, trades), money (injection) or #SharePrice units per share (dividend); unused for a merger.
	SharePrice price{0}; ///< Expected price per share; for a dividend the dividend per share it replaces.
	Money cash = 0; ///< Expected change of the company's cash: negative when it spends. For a dividend: minus one quarter's payout.
	BasisPoints detail{0}; ///< The figure behind the reason, for the log: a gap to fair value, a stake, a payout ratio.
};

/** A number of months per company, indexed by the company. */
using CompanyMonths = TypedIndexContainer<std::array<uint8_t, MAX_COMPANIES>, CompanyID>;

/** What a director remembers from month to month. Saved with the director's state. */
struct DirectorMemory {
	CompanyID raid_target = CompanyID::Invalid(); ///< The company whose control the director is buying towards; invalid when it is not raiding.
	uint8_t months_eligible = 0; ///< Months the company could have listed but has not (saturating).
	uint8_t months_since_dividend_cut = UINT8_MAX; ///< Months since the director last cut the dividend (saturating).
	uint8_t months_since_defence = UINT8_MAX; ///< Months since the director last answered a threat with a dividend rise (saturating).
	CompanyMonths months_held{}; ///< Per other company: months since the director last bought its shares while it holds them (saturating); 0 when it holds none.

	/**
	 * Compare two memories field by field.
	 * @param other The memory to compare with.
	 * @return True when both are identical.
	 */
	constexpr bool operator==(const DirectorMemory &other) const = default;
};

/** The finance director of one company: its personality and what it remembers. */
struct DirectorState {
	DirectorPersonality personality = DirectorPersonality::Conservative; ///< Drawn when the company is founded.
	DirectorMemory memory{}; ///< Memory between monthly reviews.
};

/** The director's own company, as the director sees it in a monthly review. */
struct DirectorOwnCompany {
	CompanyID id = CompanyID::Invalid(); ///< The company.
	Money cash = 0; ///< Cash at hand (not counting infinite money).
	Money loan = 0; ///< Total debt: every bank's loan (GetCompanyTotalDebt()), upstream's included.
	Money max_loan = 0; ///< Upstream's maximum loan (the Crown Savings Bank's limit), which sizes the reserve.
	Money arrears = 0; ///< What is overdue to the banks; the banks collect it from the cash as it comes in.
	Money quarterly_costs = 0; ///< Operating costs (running costs, property maintenance, interest) per quarter, averaged over the last year; positive.
	uint8_t quarters = 0; ///< Complete quarters of accounts.
	Money annual_earnings = 0; ///< Trailing earnings as the exchange values them; may be negative.
	Money retained_earnings = 0; ///< Profits since founding less dividends paid: dividends are paid out of them only.
	bool listed = false; ///< Whether the company is listed.
	SharePrice price{0}; ///< Settled price (the private value per share while unlisted).
	SharePrice fair_value{0}; ///< The exchange's fair value per share.
	BasisPoints sentiment{0}; ///< The market's sentiment on the company: the settled price is the fair value times (1 + sentiment).
	ShareCount total_shares{0}; ///< Shares outstanding.
	ShareCount founder_shares{0}; ///< Shares of the founder.
	ShareCount public_float{0}; ///< Shares held by the public.
	std::array<ShareCount, MAX_COMPANIES> held_by{}; ///< Shares of this company held by each other company, by CompanyID::base().
	SharePrice dividend_per_share{0}; ///< Declared quarterly dividend per share.
	Money fortune = 0; ///< The founder's banked fortune.
	StockRange ipo_range{}; ///< Share counts an IPO accepts now; empty when the company may not list.
	StockRange issue_range{}; ///< Share counts a follow-on issue accepts now.
	StockRange buyback_range{}; ///< Share counts a buyback accepts now (float, monthly volume, cash).
	StockRange injection_range{}; ///< Amounts of money a founder injection accepts now.
	StockRange dividend_range{}; ///< Dividends per share the exchange accepts now: up to what the retained earnings pay for one quarter.
};

/** Another company, as a director sees it in a monthly review. */
struct DirectorRival {
	CompanyID id = CompanyID::Invalid(); ///< The company.
	bool human = false; ///< Whether a human plays it (it has no finance director).
	bool listed = false; ///< Whether it is listed.
	SharePrice price{0}; ///< Settled price.
	SharePrice fair_value{0}; ///< Fair value per share.
	BasisPoints sentiment{0}; ///< The market's sentiment on it.
	BasisPoints sentiment_change{0}; ///< Change of the sentiment over the last month; a director does not buy into a falling market.
	BasisPoints outlook{0}; ///< Where the exchange expects the settled price in a year if nothing changes (the fading of the sentiment).
	ShareCount total_shares{0}; ///< Shares outstanding.
	ShareCount founder_shares{0}; ///< Shares of its founder.
	ShareCount public_float{0}; ///< Shares held by the public.
	ShareCount held{0}; ///< Shares the director's company holds.
	Money annual_earnings = 0; ///< Trailing earnings as the exchange values them.
	BasisPoints dividend_yield{0}; ///< Annual dividend yield.
	Money cash = 0; ///< Its cash, which a merger hands to the acquirer (even when negative).
	Money loan = 0; ///< Its total debt, which a merger hands to the acquirer.
	Money toehold_cost = 0; ///< What the shares missing to a toehold (#DIRECTOR_TOEHOLD_STAKE) cost, one monthly volume at a time, as the exchange estimates it; zero when held already.
	int64_t buy_max = 0; ///< Most shares the director's company may buy now (float, monthly volume, cash); 0 when none.
	int64_t sell_max = 0; ///< Most shares it may sell now (holding, monthly volume); 0 when none.
	bool merger_allowed = false; ///< Whether a merger is allowed now (control, cash, vehicle limits); only asked when the director holds more than half.
	Money merger_cost = 0; ///< What the merger pays the other shareholders; only when #merger_allowed.
};

/** Everything a director decides on in one monthly review. Plain data: the decision is a pure function of it. */
struct DirectorSnapshot {
	DirectorPersonality personality = DirectorPersonality::Conservative; ///< The director's personality.
	DirectorAggression aggression = DirectorAggression::Normal; ///< The aggression setting.
	bool board_meeting = false; ///< Whether the board meets this month (listing, issues, dividends, buybacks for cash); quarterly, staggered by company.
	ClimatePhase phase = ClimatePhase::Expansion; ///< Phase of the business cycle.
	BasisPoints market_multiple{0}; ///< The market's price/earnings multiple.
	DirectorOwnCompany own{}; ///< The director's company.
	std::vector<DirectorRival> rivals{}; ///< Every other company, in company order.
	DirectorMemory memory{}; ///< What the director remembers.
	uint32_t random = 0; ///< A full-range random number of the game, drawn for this review.
};

/**
 * The stock exchange as a director asks it. Every price, cost and proceeds a decision rule uses
 * comes from here, so a director never re-derives the exchange's pricing: the shell answers with
 * the exchange's own quotes and previews (stock_func.h), the tests with the exchange's formulas.
 * The quotes are for the director's company as things stand at the start of the review.
 */
class DirectorExchange {
public:
	virtual ~DirectorExchange() = default;

	/**
	 * Quote a trade of the director's company in another company's shares.
	 * @param action Buy or sell.
	 * @param issuer The company whose shares are traded.
	 * @param shares The shares.
	 * @return The exchange's quote.
	 */
	virtual StockQuote QuoteTrade(StockTradeAction action, CompanyID issuer, ShareCount shares) const = 0;

	/**
	 * Preview a capital action of the director's company.
	 * @param action The action.
	 * @param amount Its amount.
	 * @return The exchange's preview: its quote and what the action leaves behind.
	 */
	virtual StockOrderPreview PreviewCapital(StockCapitalAction action, int64_t amount) const = 0;
};

/** What a review decided: the actions, in the order they are executed, and the memory for the next review. */
struct DirectorDecision {
	std::vector<DirectorAction> actions{}; ///< The actions, in execution order.
	DirectorMemory memory{}; ///< The director's memory after the review.
};

/** What a director sees of its company's standing with the insolvency court (insolvency_func.h). */
struct DirectorInsolvencyView {
	InsolvencyRung rung = InsolvencyRung::Solvent; ///< Where the company stands.
	uint8_t months_to_deadline = 0; ///< Months to the deadline of the current step (the default, for a company in arrears).
	bool may_file = false; ///< Whether the company may file for restructuring now.
	Money arrears = 0; ///< What is overdue.
	Money cash = 0; ///< Cash at hand (negative: an overdraft).
	Money sellable = 0; ///< What its shareholdings would fetch, which it sells first when it needs cash.
};

/** What a director sees of a tender offer for shares its company holds. */
struct DirectorTenderView {
	SharePrice offer_price{0}; ///< The offer's price.
	SharePrice market_price{0}; ///< The target's market price without any offer.
	SharePrice fair_value{0}; ///< The target's fair value per share.
	BasisPoints stake{0}; ///< The company's stake in the target.
	bool raid_target = false; ///< Whether the director raids the target itself.
	ShareCount free{0}; ///< The company's shares of the target free of pledges.
	ShareCount tendered{0}; ///< What it tendered to the offer so far.
};

/** What a director does before the court. */
enum class DirectorCourtDecision : uint8_t {
	CarryOn, ///< Nothing before the court: review the company as usual.
	StandAside, ///< The company is in proceedings: the court decides, the director does nothing.
	File, ///< File for restructuring now.
};

#endif /* FINANCE_DIRECTOR_TYPE_H */
