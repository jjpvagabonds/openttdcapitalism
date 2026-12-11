/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file stock_type.h Types of the stock exchange: share prices, actions, quotes and cash flows.
 *
 * Share prices are #SharePrice: millionths of the base currency unit, so that a share worth a
 * few pounds still moves by a fraction of a percent. Share counts are #ShareCount, ratios
 * #BasisPoints and amounts of money #Money, as everywhere in the corporate layer.
 */

#ifndef STOCK_TYPE_H
#define STOCK_TYPE_H

#include "../company_type.h"
#include "../core/convertible_through_base.hpp"
#include "../core/enum_type.hpp"
#include "../gfx_type.h"
#include "../strings_type.h"
#include "../timer/timer_game_calendar.h"
#include "corporate_type.h"
#include "ledger_type.h"

/** A price per share, in millionths of the base currency unit (#SHARE_PRICE_SCALE units are one pound). */
using SharePrice = StrongType::Typedef<int64_t, struct SharePriceTag, StrongType::Compare, StrongType::Integer>;

/** Number of #SharePrice units that make up one unit of money. */
static constexpr int64_t SHARE_PRICE_SCALE = 1'000'000;

/** Number of complete quarters of profit the stock exchange looks at: the trailing year and the year before it, for the profit trend. */
static constexpr size_t STOCK_PROFIT_QUARTERS = 8;

/** Actions of a company on its own shares (#CMD_STOCK_CAPITAL). The numeric values are sent over the network: append only. */
enum class StockCapitalAction : uint8_t {
	Ipo, ///< List the company: sell new shares to the public. Amount: number of new shares.
	Issue, ///< Follow-on issue of a listed company. Amount: number of new shares.
	Buyback, ///< Buy shares back from the public and cancel them. Amount: number of shares.
	InjectFortune, ///< The founder pays banked fortune into the company for new founder shares. Amount: money.
	SetDividend, ///< Set the dividend per share paid every quarter. Amount: #SharePrice units per share.

	End, ///< End marker.
};

/** Trades of a company in the shares of another company (#CMD_STOCK_TRADE). Append only. */
enum class StockTradeAction : uint8_t {
	Buy, ///< Buy shares from the public float.
	Sell, ///< Sell shares to the public.

	End, ///< End marker.
};

/** Actions of a shareholder that aim at control of another company (#CMD_STOCK_CONTROL). Append only; tender offers have a command of their own (#CMD_TENDER_OFFER). */
enum class StockControlAction : uint8_t {
	Merge, ///< Absorb a company in which the acting company holds more than half of the shares.

	End, ///< End marker.
};

/**
 * Why the stock exchange refuses an action. Every query that checks an action returns one, and
 * the commands turn it into an error message (GetStockRefusalMessage()).
 */
enum class StockRefusal : uint8_t {
	None, ///< The action is allowed.
	ExchangeDisabled, ///< The stock exchange (or the corporate layer) is switched off.
	InvalidCompany, ///< A company involved does not exist, or the actor is not a company.
	InvalidAction, ///< Unknown action.
	InvalidAmount, ///< The amount is zero, negative or otherwise impossible.
	AlreadyListed, ///< An IPO of a company that is already listed.
	NotListed, ///< The company is not listed, so its shares cannot be issued, traded or bought out.
	AccountsTooShort, ///< An IPO needs two full years of accounts.
	BookValueNotPositive, ///< An IPO needs a positive book value.
	IpoSizeOutOfRange, ///< An IPO must sell between the minimum and maximum share of the post-issue total.
	IssueAllowanceExceeded, ///< More new shares than the yearly issue allowance leaves.
	CapitalCoolingOff, ///< Issues and buybacks must be some months apart, so no round trip goes through the public.
	TooManyShares, ///< The company would have more shares than the exchange allows.
	NotEnoughFloat, ///< The public does not hold that many shares.
	MonthlyVolumeExceeded, ///< The trader has reached its monthly volume in these shares.
	NotEnoughShares, ///< The trader does not hold that many shares.
	NotEnoughCash, ///< The company cannot pay for the action.
	NotEnoughFortune, ///< The founder's banked fortune is too small.
	AmountTooSmall, ///< The amount does not buy a single share.
	OwnShares, ///< A company cannot trade in or take over itself.
	NoControl, ///< A merger needs more than half of the target's shares.
	VehicleLimit, ///< The merged company would exceed the vehicle limits.
	DividendTooHigh, ///< The dividend per share exceeds the highest share price the exchange knows.
	DividendNotCovered, ///< One quarter of the dividend exceeds the retained earnings: dividends are paid out of profits only.
	InArrears, ///< The company is in arrears with a bank: it pays no dividends.
	Pledged, ///< The shares are pledged as security for a debt: they cannot be sold (or cancelled by a merger) until the pledge ends.
	CourtOrder, ///< An insolvency court order forbids it: on probation no dividends, buybacks or mergers; in proceedings nothing at all.
	TradingSuspended, ///< The company is in insolvency proceedings: its shares are not traded and it cannot be merged until the court has settled.
	TenderOpen, ///< A tender offer for the company is open: companies tender or wait instead of trading its shares, it issues no shares and it cannot be merged until the offer closes.
	MergerInArrears, ///< The acquirer is in arrears with a creditor: it merges nothing until it has paid what is overdue (its creditors' money).

	End, ///< End marker.
};

/** How large a holding of another company's shares is, by the thresholds of the exchange. Ordered: a larger stake has a larger level. */
enum class StakeLevel : uint8_t {
	None, ///< Below the disclosure threshold.
	Disclosure, ///< At least 5 %: publicly disclosed.
	Insider, ///< At least 10 %: full view of the target's accounts.
	Tender, ///< At least 25 %: may launch a tender offer (tender_book.h).
	Control, ///< More than 50 %: may merge the target.

	End, ///< End marker.
};

/** How a company ceased to exist, for the list of retired founders. The numeric values are saved: append only. */
enum class FounderExit : uint8_t {
	Merger, ///< Absorbed through a merger on the stock exchange; every shareholder, the founder included, was bought out.
	Acquisition, ///< Bought outside the exchange (upstream's bankruptcy sale); its shares became worthless.
	Bankruptcy, ///< Closed for bankruptcy; its shares became worthless.
	Closure, ///< Closed down otherwise (removed manually or for inactivity).

	End, ///< End marker.
};

/** The periods of the price history. */
enum class StockHistoryPeriod : uint8_t {
	Daily, ///< Daily closes of the last weeks.
	Monthly, ///< Monthly closes of the last years.
};

/** Who takes part in a cash flow of the stock exchange. */
enum class StockParty : uint8_t {
	Company, ///< A company's cash, booked through the corporate ledger.
	Founder, ///< The banked fortune of a company's founder, kept by the exchange itself.
	Public, ///< The anonymous investing public, outside the game economy.
	Fees, ///< Brokers and underwriters: fees leave the game economy.
};

/** One movement of money caused by the stock exchange. The amounts of one settlement sum to zero. */
struct StockCashFlow {
	StockParty party; ///< Who receives (positive amount) or pays (negative amount).
	CompanyID company; ///< The company for StockParty::Company, the founder's company for StockParty::Founder; otherwise invalid.
	LedgerCategory category; ///< Ledger category for StockParty::Company; ignored otherwise.
	Money amount; ///< Positive when the party receives money.
};

/** A holder's stake in an issuer crossed a threshold. */
struct StakeChange {
	CompanyID issuer; ///< The company whose shares are held.
	CompanyID holder; ///< The company holding them.
	StakeLevel before; ///< Level before the action.
	StakeLevel after; ///< Level after the action.
};

/**
 * Everything an executed action changed outside the exchange's own state: the cash flows the
 * shell books through the ledger (company flows) and the threshold crossings it announces.
 */
struct StockSettlement {
	std::vector<StockCashFlow> flows; ///< Every cash flow, including those of the public, the founders and the fees.
	std::vector<StakeChange> stake_changes; ///< Every threshold crossing.
};

/**
 * The full description of an action as the exchange would execute it now: whether it is allowed
 * and, if so, at which terms. Executing an action applies exactly its quote.
 */
struct StockQuote {
	StockRefusal refusal = StockRefusal::None; ///< Why the action is refused; StockRefusal::None when allowed.
	ShareCount shares{0}; ///< Shares issued, cancelled, traded or bought out; for a dividend the shares it is paid on.
	SharePrice price{0}; ///< Offer price of an issue, average price of a trade, buy-out price of a merger, dividend per share.
	Money value = 0; ///< Money for the shares before fees (for a dividend: one quarter's payout; for an injection: the amount paid in).
	Money fee = 0; ///< Broker or underwriting fee.
	Money cash = 0; ///< Change of the acting company's cash: positive when it receives money. For #StockRefusal::NotEnoughCash the (negative) amount it would need.
	SharePrice price_after{0}; ///< Market price of the issuer after the action.

	/**
	 * Check whether the action is allowed.
	 * @return True when nothing refuses it.
	 */
	constexpr bool IsAllowed() const { return this->refusal == StockRefusal::None; }

	/**
	 * Make the quote of a refused action.
	 * @param refusal Why the action is refused.
	 * @return The quote, with no terms.
	 */
	static constexpr StockQuote Refused(StockRefusal refusal)
	{
		StockQuote quote;
		quote.refusal = refusal;
		return quote;
	}
};

/** The amounts an action accepts right now; empty (min > max) when no amount is possible. */
struct StockRange {
	int64_t min = 1; ///< Smallest accepted amount.
	int64_t max = 0; ///< Largest accepted amount.
	StockRefusal refusal = StockRefusal::None; ///< Why no amount is possible; StockRefusal::None while the range is not empty.

	/**
	 * Check whether no amount is possible.
	 * @return True when the range is empty.
	 */
	constexpr bool IsEmpty() const { return this->min > this->max; }

	/**
	 * Make an empty range.
	 * @param refusal Why no amount is possible.
	 * @return The range.
	 */
	static constexpr StockRange Refused(StockRefusal refusal)
	{
		StockRange range;
		range.refusal = refusal;
		return range;
	}
};

/**
 * What an action would change, for an order dialog that shows its consequences before it is
 * confirmed: the quote and the shareholdings and fortunes the action would leave behind. The model
 * computes it by executing the action on a copy of itself, so it is exactly what the execution does.
 */
struct StockOrderPreview {
	StockQuote quote{}; ///< The terms, or why the action is refused; nothing below is filled in for a refused action.
	SharePrice settled_price_before{0}; ///< Capital actions: the issuer's settled price (its private value per share while unlisted) from the same fundamentals, before the action; compare it with #settled_price_after, not with a stored price, which may predate the fundamentals.
	SharePrice settled_price_after{0}; ///< Capital actions: the issuer's settled price once the action is in its books (its fair value afterwards, times the market sentiment); the founder's shares count at it.
	ShareCount total_shares_after{0}; ///< The issuer's shares outstanding afterwards.
	BasisPoints founder_stake_after{0}; ///< The issuer's founder's share of its shares afterwards.
	BasisPoints actor_stake_after{0}; ///< Trades: the trader's stake in the issuer afterwards.
	StakeLevel actor_level_after = StakeLevel::None; ///< Trades: the threshold level of that stake.
	Money fortune_after = 0; ///< Injections: the founder's fortune afterwards; mergers: the target's founder's fortune including the payout.
	Money founder_income = 0; ///< Dividends: what the founder's shares receive per quarter, into the fortune; mergers: the founder's payout.
	BasisPoints dividend_yield{0}; ///< Dividends: the annual yield at the current price.
	Money inherited_cash = 0; ///< Mergers: the target's cash, which passes to the acquirer; may be negative.
	Money inherited_loan = 0; ///< Mergers: the target's total debt (every bank's loan), which the acquirer takes over.
	Money target_cash_used = 0; ///< Mergers: the part of the buy-out (and of the banks' repayment) the target's own cash pays: the merger is one transaction (StockMergerRequest::target_cash). Also filled in for a merger refused for lack of cash.
	Money acquirer_cash_needed = 0; ///< Mergers: the part the acquirer's own cash must pay. Also filled in for a merger refused for lack of cash.
	std::vector<StakeChange> stake_changes{}; ///< Threshold crossings the action causes.
};

/**
 * What the stock exchange needs to know about a company from the game to value it. Gathered by
 * the shell (an O(vehicles) pass), so it is refreshed monthly and for every capital action. The
 * banks' balance sheet (credit_type.h) is built on the same gather.
 */
struct CompanyFundamentals {
	Money vehicle_value = 0; ///< What the company's vehicles would fetch if sold.
	Money cash = 0; ///< Cash at hand; may be negative.
	Money debt = 0; ///< Total debt: every bank's loan (upstream's, the Crown Savings Bank's, included), bonds and loans from other companies (GetCompanyTotalDebt()).
	Money receivables = 0; ///< Loans to other companies at what they are worth to the lender (GetCompanyLoanReceivablesValue()); part of the book value.
	std::array<Money, STOCK_PROFIT_QUARTERS> quarterly_profit{}; ///< Profit (income + expenses) of the last complete quarters; [0] is the most recent.
	uint8_t quarters = 0; ///< Number of complete quarters of accounts (may exceed #STOCK_PROFIT_QUARTERS).
	BasisPoints credit_adjustment{0}; ///< Adjustment of the earnings multiple for the company's credit rating (GetCompanyCreditValuationAdjustment()); 0 is neutral.
};

/**
 * A company's record of paying dividends, which moves its earnings multiple. The bonus grows with the
 * length of the record and with the share of the earnings it pays out (GetDividendRecordAdjustment()),
 * so only a real dividend, paid for years, earns it. A cut or a missed dividend ends the record; the
 * market's reaction to it is a change of the market sentiment, not a markdown of the multiple.
 */
struct DividendRecord {
	uint8_t streak = 0; ///< Consecutive quarters with a dividend that was neither cut nor missed.
	BasisPoints payout{0}; ///< Average share of the annual earnings the dividends of the streak paid out (annualised), at most 100 %.
	SharePrice last_paid{0}; ///< Dividend per share paid last time (kept over a miss, so resuming at the same level is no cut).

	/**
	 * Compare two records field by field.
	 * @param other The record to compare with.
	 * @return True when both are identical.
	 */
	constexpr bool operator==(const DividendRecord &other) const = default;
};

/** What a piece of news that moved the market sentiment was about. Saved: append only. */
enum class SentimentNewsKind : uint8_t {
	DividendRaised, ///< A dividend was started or raised, and the earnings cover it.
	DividendCut, ///< A dividend was cut or stopped.
	DividendMissed, ///< A declared dividend could not be paid.
	EarningsAboveTrend, ///< Quarterly earnings came in above the trend of the year before.
	EarningsBelowTrend, ///< Quarterly earnings came in below the trend of the year before.
	TakeoverSpeculation, ///< A company that could win control disclosed a larger stake.
	SpeculationFades, ///< A company that could win control reduced its stake.
	Takeover, ///< The company merged another one; markets doubt the price paid.

	End, ///< End marker.
};

/** One piece of news that moved a company's market sentiment, kept for a while to explain it. */
struct SentimentNews {
	SentimentNewsKind kind = SentimentNewsKind::End; ///< What it was about.
	BasisPoints impact{0}; ///< How much it moved the sentiment when it came out.
	uint8_t age_months = 0; ///< Months since it came out.
	CompanyID other = CompanyID::Invalid(); ///< The other company involved (the holder of a stake, the company taken over); otherwise invalid.

	/**
	 * Compare two pieces of news field by field.
	 * @param other The news to compare with.
	 * @return True when both are identical.
	 */
	constexpr bool operator==(const SentimentNews &other) const = default;
};

/**
 * The market's opinion of a listed company, on top of the exchange's fair value: the settled price is
 * the fair value times (1 + sentiment). Two parts: the mood, a slow random walk that reverts over
 * many years (noise of the market, calmer in an expansion than in a depression), and the news, which
 * readable events move and which fades within a year or two. Only the news part fades predictably,
 * and it is small against the broker fees, so buying below fair value is no sure gain.
 */
struct MarketSentiment {
	BasisPoints mood{0}; ///< The slow, random part.
	BasisPoints news{0}; ///< The part readable events moved; fades faster.
	BasisPoints month_ago{0}; ///< The whole sentiment at the end of the previous month, to show its trend.
	std::vector<SentimentNews> recent{}; ///< The latest news, newest first; at most #STOCK_SENTIMENT_NEWS_KEPT, none older than #STOCK_SENTIMENT_NEWS_MONTHS.

	/**
	 * Compare two sentiments field by field.
	 * @param other The sentiment to compare with.
	 * @return True when both are identical.
	 */
	bool operator==(const MarketSentiment &other) const = default;
};

/** How the market feels about a company, in words. Ordered from gloomy to enthusiastic. */
enum class SentimentLevel : uint8_t {
	Gloomy, ///< Well below fair value.
	Cool, ///< Below fair value.
	Neutral, ///< About at fair value.
	Warm, ///< Above fair value.
	Enthusiastic, ///< Well above fair value.
};

/** The exchange's valuation of a company. */
struct Valuation {
	Money book_value = 0; ///< Vehicles at sale value + cash - total debt + shareholdings at fair value + loans to other companies at what they are worth (the balance sheet's net assets); may be negative.
	Money annual_earnings = 0; ///< Trailing year of profit the valuation uses (corrected by the exchange's profit adjustments); may be negative.
	BasisPoints multiple{0}; ///< Price/earnings multiple applied to the earnings, after all adjustments.
	Money fair_equity = 0; ///< Fair value of all shares together; never negative.
	SharePrice fair_value{0}; ///< Fair value per share; at least the lowest share price.

	/**
	 * Compare two valuations field by field.
	 * @param other The valuation to compare with.
	 * @return True when both are identical.
	 */
	constexpr bool operator==(const Valuation &other) const = default;
};

/** A founder whose company ceased to exist, kept for the league table. */
struct RetiredFounder {
	CompanyID company = CompanyID::Invalid(); ///< The former company's ID; it may be reused by a new company.
	std::string company_name{}; ///< Custom company name, if the player set one.
	StringID company_name_1 = INVALID_STRING_ID; ///< Generated company name (see CompanyProperties::name_1).
	uint32_t company_name_2 = 0; ///< Parameter of #company_name_1.
	std::string president_name{}; ///< Custom name of the founder, if the player set one.
	StringID president_name_1 = INVALID_STRING_ID; ///< Generated founder name (see CompanyProperties::president_name_1).
	uint32_t president_name_2 = 0; ///< Parameter of #president_name_1.
	Colours colour = COLOUR_BEGIN; ///< The company's colour.
	Money net_worth = 0; ///< The founder's final net worth.
	TimerGameCalendar::Year year{}; ///< Calendar year in which the company ceased to exist.
	FounderExit exit = FounderExit::Closure; ///< How it ended.
};

/** Shares of one issuer held by each company, indexed by the holder. */
using CompanyShares = TypedIndexContainer<std::array<ShareCount, MAX_COMPANIES>, CompanyID>;

/** A price per company, indexed by the company. */
using CompanyPrices = TypedIndexContainer<std::array<SharePrice, MAX_COMPANIES>, CompanyID>;

/** Stake level of every company in one issuer, indexed by the holder. */
using StakeLevels = TypedIndexContainer<std::array<StakeLevel, MAX_COMPANIES>, CompanyID>;

#endif /* STOCK_TYPE_H */
