/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file stock_market.h The stock exchange as a self-contained domain model.
 *
 * #StockMarket holds the share registry of every company, the market prices, the founders'
 * fortunes and the retired founders. It knows nothing of the game: whatever it needs from the
 * game (a company's fundamentals and cash, the market multiple, random numbers) is passed in, and
 * every action returns a #StockSettlement with the cash flows the caller books for the companies.
 * The model applies its own part of every flow (shares, prices, fortunes) itself.
 *
 * Every action comes as a pair: Quote...() checks and prices it without changing anything, and
 * Execute...() applies exactly that quote. A command's test run is the quote; its execution the
 * execution of the same request, so the test run always predicts the result.
 */

#ifndef STOCK_MARKET_H
#define STOCK_MARKET_H

#include "corporate_company_state.h"
#include "stock_calc.h"

/** Shares of one issuer held by each company, indexed by the holder. */
using CompanyShares = TypedIndexContainer<std::array<ShareCount, MAX_COMPANIES>, CompanyID>;

/** A price per company, indexed by the company. */
using CompanyPrices = TypedIndexContainer<std::array<SharePrice, MAX_COMPANIES>, CompanyID>;

/** Stake level of every company in one issuer, indexed by the holder. */
using StakeLevels = TypedIndexContainer<std::array<StakeLevel, MAX_COMPANIES>, CompanyID>;

/**
 * One company as the stock exchange sees it. Every company is an issuer: founded with founder
 * shares only and unlisted; an IPO lists it, after which the public and other companies hold
 * shares too. Invariant: founder + public + all holdings = total, every part non-negative, and a
 * company never holds its own shares.
 */
struct StockIssuer {
	bool listed = false; ///< Whether the shares are listed (and so traded) on the exchange.
	ShareCount total_shares = STOCK_FOUNDER_SHARES; ///< Shares outstanding.
	ShareCount founder_shares = STOCK_FOUNDER_SHARES; ///< Shares of the founder; never sold.
	ShareCount public_shares{0}; ///< Shares held by the public: the float.
	CompanyShares holdings{}; ///< Shares held by other companies, by holder.

	MarketSentiment sentiment{}; ///< Listed only: the market's opinion on top of the fair value; neutral at the IPO.
	CompanyPrices pressure{}; ///< Listed only: each trader's price impact in these shares this month (the issuer's own entry: its buybacks); renewed monthly.
	SharePrice previous_close{0}; ///< Listed only: settled price at the end of the previous economy day; zero before the first one.
	Valuation valuation{}; ///< Valuation of the last revaluation (monthly, quarterly and after every action of the exchange).

	SharePrice dividend_per_share{0}; ///< Dividend per share the company declared; paid every quarter.
	DividendRecord dividend_record{}; ///< Record of paying dividends.
	/**
	 * Retained earnings: every complete quarter's profit since the company was founded, less every
	 * dividend it paid; negative after losses. Dividends are paid out of it only, so capital raised
	 * (issues, injections) and borrowed money can never be paid out as dividends.
	 */
	Money retained_earnings = 0;

	ShareCount issued_this_year{0}; ///< New shares issued this economy year (IPO and follow-on issues).
	ShareCount issue_allowance_base = STOCK_FOUNDER_SHARES; ///< Shares outstanding at the start of the economy year (or at the IPO); the issue allowance is a share of it.
	uint8_t months_since_issue = UINT8_MAX; ///< Months since the last issue or IPO (saturating).
	uint8_t months_since_buyback = UINT8_MAX; ///< Months since the last buyback (saturating).
	CompanyShares traded_this_month{}; ///< Shares of this issuer each company bought and sold this month; the issuer's own entry counts its buybacks.

	/**
	 * Corrections of upstream's quarterly profit for valuations, per quarter ([0] the current quarter,
	 * [1] the last complete one): minus the operating flows the exchange booked for this company
	 * (dividends received, fees), plus the profits of companies it absorbed in a merger.
	 */
	std::array<Money, STOCK_PROFIT_QUARTERS + 1> profit_adjustments{};

	Money fortune = 0; ///< The founder's banked fortune.

	std::vector<SharePrice> daily_closes{}; ///< Settled price at the end of each of the last #STOCK_HISTORY_DAYS days, oldest first.
	std::vector<SharePrice> monthly_closes{}; ///< Settled price at the end of each of the last #STOCK_HISTORY_MONTHS months, oldest first.

	SharePrice bid_price{0}; ///< Listed only: the price of the best open tender offer for the company; zero without one (tender_book.h).
	BasisPoints bid_weight{0}; ///< Listed only: how far towards #bid_price the market prices the shares while the offer is open (GetBidSupportWeight()).

	/**
	 * Get the market sentiment.
	 * @return The whole sentiment; neutral while unlisted.
	 */
	BasisPoints GetSentiment() const { return this->listed ? GetTotalSentiment(this->sentiment) : BASIS_POINTS_NONE; }

	/**
	 * Get the price of the company's shares without any tender offer: the price the founder's score
	 * counts, and what an offer's premium is measured against. A founder's shares never tender, so an
	 * offer's premium is no part of the founder's worth.
	 * @return The fair value times the sentiment when listed (GetSettledPrice()), the private value per share (GetPrivateValuePerShare()) otherwise.
	 */
	SharePrice GetUndisturbedPrice() const { return this->listed ? ::GetSettledPrice(this->valuation.fair_value, this->GetSentiment()) : GetPrivateValuePerShare(this->valuation, this->total_shares); }

	/**
	 * Get the settled price: the one price of the company's shares the exchange shows, trades and values
	 * holdings at. Trades do not move it (a trader's impact is that trader's own), so neither a buyback nor
	 * a friend's purchase lifts it. While a tender offer is open the market prices the shares part of the
	 * way towards the offer's price (GetBidSupportedPrice()); the founder's score counts the undisturbed
	 * price (GetUndisturbedPrice()).
	 * @return The undisturbed price, moved towards the best open offer's price.
	 */
	SharePrice GetSettledPrice() const { return this->listed ? GetBidSupportedPrice(this->GetUndisturbedPrice(), this->bid_price, this->bid_weight) : this->GetUndisturbedPrice(); }

	ShareCount GetSharesHeldByCompanies() const;
};

/** A capital action of a company on its own shares, with everything the model needs to price it. */
struct StockCapitalRequest {
	CompanyID company = CompanyID::Invalid(); ///< The acting company.
	StockCapitalAction action = StockCapitalAction::End; ///< The action.
	int64_t amount = 0; ///< Shares (IPO, issue, buyback), money (injection) or #SharePrice units per share (dividend).
	CompanyFundamentals fundamentals{}; ///< The company's fundamentals now.
	Money available_cash = 0; ///< Cash the company may spend.
	BasisPoints market_multiple{0}; ///< Price/earnings multiple of the market.
	bool in_arrears = false; ///< Whether the company is in arrears with a bank: it may then declare no dividend.
	CourtRestriction court = CourtRestriction::None; ///< An insolvency court order: on probation no dividend or buyback, in proceedings nothing.
	bool in_tender = false; ///< Whether a tender offer for the company is open: it issues no shares meanwhile (an issue would frustrate the offer).
};

/** A trade of a company in another company's shares. */
struct StockTradeRequest {
	CompanyID trader = CompanyID::Invalid(); ///< The trading company.
	StockTradeAction action = StockTradeAction::End; ///< Buy or sell.
	CompanyID issuer = CompanyID::Invalid(); ///< The company whose shares are traded.
	ShareCount shares{0}; ///< Number of shares.
	Money available_cash = 0; ///< Cash the trader may spend.
	ShareCount pledged{0}; ///< Shares of the issuer the trader has pledged as security; they cannot be sold.
	CourtRestriction trader_court = CourtRestriction::None; ///< The trader's insolvency court order: in proceedings it does not trade.
	bool issuer_suspended = false; ///< Whether the issuer is in insolvency proceedings: its shares are not traded meanwhile.
	bool issuer_in_tender = false; ///< Whether a tender offer for the issuer is open: companies tender or wait, they do not trade its shares meanwhile.
	bool forced = false; ///< A sale the insolvency rules order to pay overdue debts: not limited by the monthly volume.
};

/** A merger of a target into its controlling shareholder. */
struct StockMergerRequest {
	CompanyID acquirer = CompanyID::Invalid(); ///< The controlling shareholder.
	CompanyID target = CompanyID::Invalid(); ///< The company to absorb.
	CompanyFundamentals target_fundamentals{}; ///< The target's fundamentals now.
	Money available_cash = 0; ///< Cash the acquirer may spend.
	BasisPoints market_multiple{0}; ///< Price/earnings multiple of the market.
	ShareCount acquirer_pledged{0}; ///< Shares of the target the acquirer has pledged where the merger cannot settle the pledge (to a lending company, or seized): the merger would cancel them, so it is refused.
	Money pledge_repayment = 0; ///< What the merger repays the banks holding the target's shares the acquirer pledged, so that the merged company's limits cover what remains (GetMergerPledgeTerms()).
	CourtRestriction acquirer_court = CourtRestriction::None; ///< The acquirer's insolvency court order: on probation or in proceedings it merges nothing.
	bool target_suspended = false; ///< Whether the target is in insolvency proceedings: the court, not a shareholder, decides its fate meanwhile.
	bool target_in_tender = false; ///< Whether a tender offer for the target is open: the contest is decided first.
	/**
	 * The target's own cash it may spend: its cash less what it holds in escrow for its own tender offers. The
	 * merger is one transaction and the acquirer controls that cash already, so it pays for the buy-out (and the
	 * banks' repayment) as much as the acquirer's own; the shell moves it first. Negative for an overdraft, which
	 * the acquirer's cash must cover as well: the merged company must not end up spending what it does not have.
	 */
	Money target_cash = 0;
};

/** New shares a court issues to one creditor in a restructuring. */
struct CreditorShareAllocation {
	CompanyID holder = CompanyID::Invalid(); ///< The creditor company receiving them as a holding; CompanyID::Invalid() for the public float (a bank's or the bondholders' shares).
	ShareCount shares{0}; ///< The new shares.
};

/** What a quarter's dividend of a company came to. */
struct DividendResult {
	bool declared = false; ///< Whether the company declared a dividend.
	bool paid = false; ///< Whether it was paid; false for a missed dividend.
	bool covered_by_profits = false; ///< Whether the retained earnings covered it; a missed dividend they covered was missed for lack of cash or for arrears.
	bool in_arrears = false; ///< Whether the company was in arrears with a bank, which stops every dividend.
	bool court_order = false; ///< Whether an insolvency court order (probation, proceedings) stopped it.
	Money total = 0; ///< Total payout, paid or not.
	Money founder = 0; ///< The founder's part of a paid dividend, banked into the fortune.
	StockSettlement settlement{}; ///< The payments, when paid.
};

/** The stock exchange: share registry, prices, fortunes and retired founders. */
class StockMarket {
public:
	CompanyStateTable<StockIssuer> issuers; ///< Every company. Change only through the operations below; the savegame code loads it directly.
	std::vector<RetiredFounder> retired_founders; ///< Founders whose companies ceased to exist, in the order they retired.

	void Clear();
	void AddCompany(CompanyID company);
	bool HasCompany(CompanyID company) const;
	const StockIssuer &Get(CompanyID company) const;

	Valuation Value(CompanyID company, const CompanyFundamentals &fundamentals, BasisPoints market_multiple) const;
	void Revalue(CompanyID company, const CompanyFundamentals &fundamentals, BasisPoints market_multiple);
	Money GetHoldingsFairValue(CompanyID holder) const;
	Money GetHoldingsMarketValue(CompanyID holder) const;
	Money GetFounderNetWorth(CompanyID company) const;
	Money GetFounderStakeValue(CompanyID company) const;

	StockQuote QuoteCapitalAction(const StockCapitalRequest &request) const;
	StockSettlement ExecuteCapitalAction(const StockCapitalRequest &request);
	StockRange GetCapitalActionRange(const StockCapitalRequest &request) const;
	StockOrderPreview PreviewCapitalAction(const StockCapitalRequest &request) const;

	StockQuote QuoteTrade(const StockTradeRequest &request) const;
	StockSettlement ExecuteTrade(const StockTradeRequest &request);
	StockRange GetTradeRange(const StockTradeRequest &request) const;
	StockOrderPreview PreviewTrade(const StockTradeRequest &request) const;

	StockQuote QuoteMerger(const StockMergerRequest &request) const;
	StockSettlement ExecuteMerger(const StockMergerRequest &request, const RetiredFounder &identity);
	StockOrderPreview PreviewMerger(const StockMergerRequest &request) const;
	static Money GetMergerTargetCashUsed(const StockMergerRequest &request, const StockQuote &quote);
	static Money GetMergerCashNeeded(const StockMergerRequest &request, const StockQuote &quote);
	Money EstimateStakeCost(CompanyID trader, CompanyID issuer, ShareCount shares) const;

	void AdvanceDay(CompanyID company, BasisPoints noise);
	void AdvanceMonth();
	void ShiftQuarter();
	void RetainQuarterProfit(CompanyID company, Money profit);
	DividendResult PayDividend(CompanyID company, Money available_cash, bool in_arrears, bool court_order = false);
	void ReactToResults(CompanyID company, const CompanyFundamentals &fundamentals);
	void StartYear();

	StockSettlement TransferShares(CompanyID issuer, CompanyID from, CompanyID to, ShareCount shares);
	StockSettlement ExecuteTenderPurchase(CompanyID issuer, CompanyID bidder, SharePrice price, ShareCount from_public, const CompanyShares &from_holders);
	void SetBidSupport(CompanyID company, SharePrice price, BasisPoints weight);
	StockSettlement IssueToCreditors(CompanyID company, const std::vector<CreditorShareAllocation> &allocations);
	StockSettlement PayResidual(CompanyID company, Money amount, LedgerCategory category);
	StockSettlement TakeFromFortune(CompanyID company, Money amount, LedgerCategory category);
	Money GetSignedFairEquity(CompanyID company, const CompanyFundamentals &fundamentals, BasisPoints market_multiple) const;
	StockSettlement SettleAcquisition(CompanyID absorbed, CompanyID acquirer, const RetiredFounder &identity);
	void RemoveCompany(CompanyID company, const RetiredFounder &identity);

	uint RepairOrphanedHoldings();
	std::optional<std::string> FindInconsistency() const;
	void SetRetainedEarnings(CompanyID company, Money retained_earnings);

private:
	/** A payment to one party when a company buys out its shareholders or pays a dividend. */
	struct Payout {
		StockParty party; ///< The public, the founder or a company.
		CompanyID company; ///< The holder for StockParty::Company.
		ShareCount shares; ///< The shares paid for.
		Money amount; ///< The amount.
	};

	StockIssuer &GetMutable(CompanyID company);
	void BookCompanyFlow(StockSettlement &settlement, CompanyID company, LedgerCategory category, Money amount);
	void ReportStakeChanges(CompanyID issuer_id, const StakeLevels &before, StockSettlement &settlement, CompanyID ignored_holder = CompanyID::Invalid());
	SharePrice GetFreshSettledPrice(const StockIssuer &issuer, const Valuation &valuation) const;
	void DescribeCapitalActionAfter(const StockCapitalRequest &request, const StockQuote &quote, StockMarket &after, StockOrderPreview &preview) const;

	StockQuote QuoteIpo(const StockCapitalRequest &request) const;
	StockQuote QuoteIssue(const StockCapitalRequest &request) const;
	StockQuote QuoteBuyback(const StockCapitalRequest &request) const;
	StockQuote QuoteInjection(const StockCapitalRequest &request) const;
	StockQuote QuoteDividendChange(const StockCapitalRequest &request) const;

	void ExecuteIssue(const StockCapitalRequest &request, const StockQuote &quote, StockSettlement &settlement);
	void ExecuteBuyback(const StockCapitalRequest &request, const StockQuote &quote, StockSettlement &settlement);
	void ExecuteInjection(const StockCapitalRequest &request, const StockQuote &quote, StockSettlement &settlement);

	std::vector<Payout> GetPayouts(CompanyID issuer, CompanyID excluded_holder, SharePrice price_per_share, Rounding rounding) const;
	void AbsorbProfitHistory(CompanyID target, CompanyID acquirer, const CompanyFundamentals &target_fundamentals);
	void Retire(CompanyID company, const RetiredFounder &identity);
	void TransferPortfolio(CompanyID from, CompanyID to, StockSettlement &settlement);
	void ReturnPortfolioToPublic(CompanyID company);
	void RemoveIssuer(CompanyID company);
};

#endif /* STOCK_MARKET_H */
