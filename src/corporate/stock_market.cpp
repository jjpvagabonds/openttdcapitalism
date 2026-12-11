/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file stock_market.cpp The stock exchange as a self-contained domain model: registry, actions, periodic steps and removal of companies. */

#include "../stdafx.h"
#include "ledger_calc.h"
#include "stock_market.h"

#include "../safeguards.h"

/**
 * Get the stake level of every holder of an issuer.
 * @param issuer The issuer.
 * @return The levels.
 */
static StakeLevels GetStakeLevels(const StockIssuer &issuer)
{
	StakeLevels levels{};
	for (CompanyID holder = CompanyID::Begin(); holder < MAX_COMPANIES; ++holder) {
		levels[holder] = GetStakeLevel(issuer.holdings[holder], issuer.total_shares);
	}
	return levels;
}

/**
 * Add a cash flow of a party other than a company to a settlement.
 * @param settlement The settlement.
 * @param party The public, a founder or the fees.
 * @param company The founder's company for StockParty::Founder; otherwise invalid.
 * @param amount Positive when the party receives money; nothing is added for zero.
 */
static void AddFlow(StockSettlement &settlement, StockParty party, CompanyID company, Money amount)
{
	assert(party != StockParty::Company);
	if (amount == 0) return;
	settlement.flows.push_back({party, company, LedgerCategory::End, amount});
}

/**
 * Find the amounts in a range an action accepts, assuming the accepted amounts are a prefix of the range.
 * @param lo The smallest candidate amount.
 * @param hi The largest candidate amount.
 * @param refusal_of Returns why the action refuses an amount; StockRefusal::None when it accepts it.
 * @return The accepted range; empty, with the reason the smallest candidate is refused, when no amount is accepted.
 */
template <typename TRefusalOf>
static StockRange FindAcceptedRange(int64_t lo, int64_t hi, TRefusalOf &&refusal_of)
{
	/* The smallest candidate is quoted even when there are no candidates: its refusal says why. */
	const StockRefusal lowest = refusal_of(lo);
	if (lowest != StockRefusal::None) return StockRange::Refused(lowest);
	if (lo > hi) return StockRange::Refused(StockRefusal::InvalidAmount);
	auto accepts = [&](int64_t amount) { return refusal_of(amount) == StockRefusal::None; };
	if (accepts(hi)) return {lo, hi};
	/* Invariant: lo is accepted, hi is refused. */
	while (hi - lo > 1) {
		const int64_t mid = lo + (hi - lo) / 2;
		if (accepts(mid)) {
			lo = mid;
		} else {
			hi = mid;
		}
	}
	return {lo, lo};
}

/**
 * Get the fair value per share of a company's equity once an amount of money has moved in or out
 * and its shares outstanding have changed; the earnings value does not change with cash.
 * @param valuation The company's valuation before.
 * @param cash_change The change of its cash: positive when it receives money.
 * @param shares_after Its shares outstanding afterwards; must be positive.
 * @return The fair value per share afterwards, within the bounds of the exchange.
 */
static SharePrice GetFairValueAfter(const Valuation &valuation, Money cash_change, ShareCount shares_after)
{
	return ClampSharePrice(GetPricePerShare(std::max<Money>(valuation.fair_equity + cash_change, 0), shares_after, Rounding::Down));
}

/**
 * Count the shares of an issuer held by other companies.
 * @return The sum of all holdings.
 */
ShareCount StockIssuer::GetSharesHeldByCompanies() const
{
	ShareCount held{0};
	for (const ShareCount &shares : this->holdings) held += shares;
	return held;
}

/** Drop the whole market. */
void StockMarket::Clear()
{
	this->issuers.ResetAll();
	this->retired_founders.clear();
}

/**
 * Register a newly founded company: unlisted, with founder shares only, no fortune and no retained earnings.
 * @param company The company; it must not be registered yet.
 */
void StockMarket::AddCompany(CompanyID company)
{
	this->issuers.Create(company);
}

/**
 * Check whether a company is registered.
 * @param company The company.
 * @return True when the market knows it.
 */
bool StockMarket::HasCompany(CompanyID company) const
{
	return this->issuers.Has(company);
}

/**
 * Get a registered company.
 * @param company The company; must be registered.
 * @return Its state.
 */
const StockIssuer &StockMarket::Get(CompanyID company) const
{
	return this->issuers.Get(company);
}

/**
 * Get a registered company for changing it.
 * @param company The company; must be registered.
 * @return Its state.
 */
StockIssuer &StockMarket::GetMutable(CompanyID company)
{
	return this->issuers.Get(company);
}

/**
 * Add a cash flow of a company to a settlement. Operating flows (fees, dividends received) are
 * also taken out of the company's profit for valuations (see StockIssuer::profit_adjustments).
 * @param settlement The settlement.
 * @param company The company; must be registered.
 * @param category Ledger category of the flow.
 * @param amount Positive when the company receives money; nothing is added for zero.
 */
void StockMarket::BookCompanyFlow(StockSettlement &settlement, CompanyID company, LedgerCategory category, Money amount)
{
	if (amount == 0) return;
	settlement.flows.push_back({StockParty::Company, company, category, amount});
	if (IsOperatingLedgerCategory(category)) this->GetMutable(company).profit_adjustments[0] -= amount;
}

/**
 * Record every threshold crossing in an issuer since a snapshot of its stake levels, and let the
 * market speculate about the holders that could win control. Passive crossings count too: an issue
 * dilutes every holder, a buyback concentrates them.
 * @param issuer_id The issuer.
 * @param before Stake levels before the action.
 * @param settlement The settlement to add the crossings to.
 * @param ignored_holder A holder whose crossings are not reported (a company being absorbed).
 */
void StockMarket::ReportStakeChanges(CompanyID issuer_id, const StakeLevels &before, StockSettlement &settlement, CompanyID ignored_holder)
{
	StockIssuer &issuer = this->GetMutable(issuer_id);
	const StakeLevels after = GetStakeLevels(issuer);
	for (CompanyID holder = CompanyID::Begin(); holder < MAX_COMPANIES; ++holder) {
		if (holder == ignored_holder || before[holder] == after[holder]) continue;
		settlement.stake_changes.push_back({issuer_id, holder, before[holder], after[holder]});
		if (!issuer.listed) continue;
		const bool could_win = CouldWinControl(issuer.holdings[holder], issuer.public_shares, issuer.total_shares);
		const std::optional<SentimentNews> news = GetStakeNews(before[holder], after[holder], could_win, holder);
		if (news.has_value()) RecordSentimentNews(issuer.sentiment, *news);
	}
}

/**
 * Value a company from its fundamentals; its shareholdings count at the stored fair values of
 * their issuers, so no market price enters a valuation, and cross-holdings do not recurse. Loans to
 * other companies count at what they are worth to the lender (CompanyFundamentals::receivables).
 * @param company The company; must be registered.
 * @param fundamentals The company's fundamentals.
 * @param market_multiple Price/earnings multiple of the market.
 * @return The valuation.
 */
Valuation StockMarket::Value(CompanyID company, const CompanyFundamentals &fundamentals, BasisPoints market_multiple) const
{
	const StockIssuer &issuer = this->Get(company);
	ValuationInputs inputs;
	inputs.book_value = fundamentals.vehicle_value + fundamentals.cash - fundamentals.debt + fundamentals.receivables + this->GetHoldingsFairValue(company);
	inputs.earnings = GetValuationEarnings(fundamentals, issuer.profit_adjustments);
	inputs.market_multiple = market_multiple;
	inputs.dividend_record = issuer.dividend_record;
	inputs.credit_adjustment = fundamentals.credit_adjustment;
	inputs.shares = issuer.total_shares;
	return ValueCompany(inputs);
}

/**
 * Value a company and store the valuation. The settled price follows it at once.
 * @param company The company; must be registered.
 * @param fundamentals The company's fundamentals.
 * @param market_multiple Price/earnings multiple of the market.
 */
void StockMarket::Revalue(CompanyID company, const CompanyFundamentals &fundamentals, BasisPoints market_multiple)
{
	this->GetMutable(company).valuation = this->Value(company, fundamentals, market_multiple);
}

/**
 * Get the settled price of a company valued afresh for a capital action: the fresh fair value times the
 * market sentiment, moved towards an open tender offer's price as the market prices it
 * (GetBidSupportedPrice()): a buyback or a founder's injection during an offer pays what the offer lifted.
 * @param issuer The company.
 * @param valuation Its fresh valuation.
 * @return The settled price; for an unlisted company the fair value.
 */
SharePrice StockMarket::GetFreshSettledPrice(const StockIssuer &issuer, const Valuation &valuation) const
{
	const SharePrice undisturbed = GetSettledPrice(valuation.fair_value, issuer.GetSentiment());
	return issuer.listed ? GetBidSupportedPrice(undisturbed, issuer.bid_price, issuer.bid_weight) : undisturbed;
}

/**
 * Get the value of a company's shareholdings at the fair values of their issuers, as valuations count them.
 * @param holder The holding company.
 * @return The value.
 */
Money StockMarket::GetHoldingsFairValue(CompanyID holder) const
{
	Money value = 0;
	for (CompanyID id = CompanyID::Begin(); id < MAX_COMPANIES; ++id) {
		if (id == holder || !this->HasCompany(id)) continue;
		const StockIssuer &issuer = this->Get(id);
		value += GetSharesValue(issuer.holdings[holder], issuer.valuation.fair_value, Rounding::Down);
	}
	return value;
}

/**
 * Get the value of a company's shareholdings at the settled prices of their issuers, as upstream's company value counts them.
 * @param holder The holding company.
 * @return The value.
 */
Money StockMarket::GetHoldingsMarketValue(CompanyID holder) const
{
	Money value = 0;
	for (CompanyID id = CompanyID::Begin(); id < MAX_COMPANIES; ++id) {
		if (id == holder || !this->HasCompany(id)) continue;
		const StockIssuer &issuer = this->Get(id);
		if (issuer.holdings[holder] > 0) value += GetSharesValue(issuer.holdings[holder], issuer.GetSettledPrice(), Rounding::Down);
	}
	return value;
}

/**
 * Get the net worth of a company's founder, the score: fortune plus founder shares at the price without
 * any tender offer (StockIssuer::GetUndisturbedPrice()): the founder's shares never tender, so an offer's
 * premium is no part of the founder's worth, and a friend's bid cannot lift a score.
 * @param company The company; must be registered.
 * @return The net worth.
 */
Money StockMarket::GetFounderNetWorth(CompanyID company) const
{
	const StockIssuer &issuer = this->Get(company);
	return ::GetFounderNetWorth(issuer.fortune, issuer.founder_shares, issuer.GetUndisturbedPrice());
}

/**
 * Get the value of a company's founder shares: the part of the founder's net worth that is not banked.
 * @param company The company; must be registered.
 * @return Founder shares at the price without any tender offer.
 */
Money StockMarket::GetFounderStakeValue(CompanyID company) const
{
	const StockIssuer &issuer = this->Get(company);
	return ::GetFounderStakeValue(issuer.founder_shares, issuer.GetUndisturbedPrice());
}

/**
 * Check and price a capital action of a company on its own shares.
 * @param request The action.
 * @return The quote.
 */
StockQuote StockMarket::QuoteCapitalAction(const StockCapitalRequest &request) const
{
	if (!this->HasCompany(request.company)) return StockQuote::Refused(StockRefusal::InvalidCompany);
	switch (request.action) {
		case StockCapitalAction::Ipo: return this->QuoteIpo(request);
		case StockCapitalAction::Issue: return this->QuoteIssue(request);
		case StockCapitalAction::Buyback: return this->QuoteBuyback(request);
		case StockCapitalAction::InjectFortune: return this->QuoteInjection(request);
		case StockCapitalAction::SetDividend: return this->QuoteDividendChange(request);
		default: return StockQuote::Refused(StockRefusal::InvalidAction);
	}
}

/**
 * Quote an IPO: new shares sold to the public at the fair value less #STOCK_IPO_DISCOUNT, less the
 * underwriting fee. The market's sentiment starts neutral, so the shares open at the fair value of
 * the listed company (its proceeds included): the public that bought at the offer price gains the
 * discount, and a rival buying after the listing pays the market value.
 * @param request The action; the amount is the number of new shares.
 * @return The quote; StockQuote::price_after is the opening price.
 */
StockQuote StockMarket::QuoteIpo(const StockCapitalRequest &request) const
{
	const StockIssuer &issuer = this->Get(request.company);
	if (request.court == CourtRestriction::Proceedings) return StockQuote::Refused(StockRefusal::CourtOrder);
	if (issuer.listed) return StockQuote::Refused(StockRefusal::AlreadyListed);
	if (request.fundamentals.quarters < STOCK_IPO_MIN_QUARTERS) return StockQuote::Refused(StockRefusal::AccountsTooShort);

	const Valuation valuation = this->Value(request.company, request.fundamentals, request.market_multiple);
	if (valuation.book_value <= 0) return StockQuote::Refused(StockRefusal::BookValueNotPositive);

	const ShareCount shares{request.amount};
	if (shares < GetMinIpoShares(issuer.total_shares) || shares > GetMaxIpoShares(issuer.total_shares)) return StockQuote::Refused(StockRefusal::IpoSizeOutOfRange);
	if (shares > STOCK_MAX_TOTAL_SHARES - issuer.total_shares) return StockQuote::Refused(StockRefusal::TooManyShares);

	const IssueTerms terms = PriceIssue(GetIssueReferencePrice(valuation.fair_value, BASIS_POINTS_NONE), STOCK_IPO_DISCOUNT, shares);
	StockQuote quote;
	quote.shares = shares;
	quote.price = terms.price;
	quote.value = terms.gross;
	quote.fee = terms.fee;
	quote.cash = terms.gross - terms.fee;
	quote.price_after = GetFairValueAfter(valuation, quote.cash, issuer.total_shares + shares);
	return quote;
}

/**
 * Quote a follow-on issue: new shares sold to the public at a discount, growing with the size, to
 * the fair value, or to the settled price where the market is cool (GetIssueReferencePrice()).
 * @param request The action; the amount is the number of new shares.
 * @return The quote; StockQuote::price_after is the settled price afterwards.
 */
StockQuote StockMarket::QuoteIssue(const StockCapitalRequest &request) const
{
	const StockIssuer &issuer = this->Get(request.company);
	if (request.court == CourtRestriction::Proceedings) return StockQuote::Refused(StockRefusal::CourtOrder);
	if (!issuer.listed) return StockQuote::Refused(StockRefusal::NotListed);
	/* New shares sold while a tender offer is open would frustrate it: the offer's shareholders decide first. */
	if (request.in_tender) return StockQuote::Refused(StockRefusal::TenderOpen);
	if (issuer.months_since_buyback < STOCK_CAPITAL_COOLING_OFF_MONTHS) return StockQuote::Refused(StockRefusal::CapitalCoolingOff);

	const ShareCount shares{request.amount};
	if (shares <= 0) return StockQuote::Refused(StockRefusal::InvalidAmount);
	if (shares > GetIssueAllowance(issuer.issue_allowance_base, issuer.issued_this_year)) return StockQuote::Refused(StockRefusal::IssueAllowanceExceeded);
	if (shares > STOCK_MAX_TOTAL_SHARES - issuer.total_shares) return StockQuote::Refused(StockRefusal::TooManyShares);

	const Valuation valuation = this->Value(request.company, request.fundamentals, request.market_multiple);
	const IssueTerms terms = PriceIssue(GetIssueReferencePrice(valuation.fair_value, issuer.GetSentiment()), GetIssueDiscount(shares, issuer.total_shares), shares);
	StockQuote quote;
	quote.shares = shares;
	quote.price = terms.price;
	quote.value = terms.gross;
	quote.fee = terms.fee;
	quote.cash = terms.gross - terms.fee;
	quote.price_after = GetSettledPrice(GetFairValueAfter(valuation, quote.cash, issuer.total_shares + shares), issuer.GetSentiment());
	return quote;
}

/**
 * Quote a buyback: shares bought from the float at the settled price plus the company's own price
 * impact, but never below fair value, and cancelled.
 * @param request The action; the amount is the number of shares.
 * @return The quote; StockQuote::price_after is the settled price afterwards.
 */
StockQuote StockMarket::QuoteBuyback(const StockCapitalRequest &request) const
{
	const StockIssuer &issuer = this->Get(request.company);
	/* Cash belongs to the creditors before the shareholders while a court order runs. */
	if (request.court != CourtRestriction::None) return StockQuote::Refused(StockRefusal::CourtOrder);
	if (!issuer.listed) return StockQuote::Refused(StockRefusal::NotListed);
	if (issuer.months_since_issue < STOCK_CAPITAL_COOLING_OFF_MONTHS) return StockQuote::Refused(StockRefusal::CapitalCoolingOff);

	const ShareCount shares{request.amount};
	if (shares <= 0) return StockQuote::Refused(StockRefusal::InvalidAmount);
	if (shares > issuer.public_shares) return StockQuote::Refused(StockRefusal::NotEnoughFloat);
	if (shares > GetMonthlyVolumeCap(issuer.total_shares) - issuer.traded_this_month[request.company]) return StockQuote::Refused(StockRefusal::MonthlyVolumeExceeded);

	/* The founder's shares are never bought back, so shares remain outstanding. */
	const Valuation valuation = this->Value(request.company, request.fundamentals, request.market_multiple);
	const TradeExecution execution = ExecuteAgainstFloat(this->GetFreshSettledPrice(issuer, valuation), issuer.pressure[request.company], shares, issuer.public_shares, StockTradeAction::Buy);
	StockQuote quote;
	quote.shares = shares;
	quote.price = GetBuybackPrice(execution, valuation.fair_value);
	quote.value = GetSharesValue(shares, quote.price, Rounding::Up);
	quote.fee = ApplyBasisPoints(quote.value, STOCK_BROKER_FEE, Rounding::Up);
	quote.cash = -(quote.value + quote.fee);
	quote.price_after = GetSettledPrice(GetFairValueAfter(valuation, quote.cash, issuer.total_shares - shares), issuer.GetSentiment());
	if (request.available_cash < quote.value + quote.fee) quote.refusal = StockRefusal::NotEnoughCash;
	return quote;
}

/**
 * Quote a founder capital injection: banked fortune paid into the company. A listed company
 * issues new founder shares for it at the settled price or the fair value, whichever is higher
 * (so a cool market gains the founder nothing); an unlisted company belongs to its founder
 * entirely and issues none.
 * @param request The action; the amount is the money injected.
 * @return The quote.
 */
StockQuote StockMarket::QuoteInjection(const StockCapitalRequest &request) const
{
	const StockIssuer &issuer = this->Get(request.company);
	const Money amount{request.amount};
	if (amount <= 0) return StockQuote::Refused(StockRefusal::InvalidAmount);
	if (amount > issuer.fortune) return StockQuote::Refused(StockRefusal::NotEnoughFortune);

	StockQuote quote;
	quote.value = amount;
	if (issuer.listed) {
		const Valuation valuation = this->Value(request.company, request.fundamentals, request.market_multiple);
		quote.price = std::max(this->GetFreshSettledPrice(issuer, valuation), valuation.fair_value);
		quote.shares = ShareCount{MulDivSaturating(static_cast<int64_t>(amount), SHARE_PRICE_SCALE, quote.price.base(), Rounding::Down)};
		if (quote.shares <= 0) return StockQuote::Refused(StockRefusal::AmountTooSmall);
		if (quote.shares > STOCK_MAX_TOTAL_SHARES - issuer.total_shares) return StockQuote::Refused(StockRefusal::TooManyShares);
		/* Whole shares only: the founder pays for the shares received, never more than offered. */
		quote.value = GetSharesValue(quote.shares, quote.price, Rounding::Up);
		quote.price_after = GetSettledPrice(GetFairValueAfter(valuation, quote.value, issuer.total_shares + quote.shares), issuer.GetSentiment());
	}
	quote.cash = quote.value;
	return quote;
}

/**
 * Quote a change of the declared dividend. Dividends are paid out of profits: one quarter of the
 * dividend must not exceed the retained earnings, so neither borrowed money nor capital raised by
 * an issue or an injection can ever be paid out. A company in arrears with a bank may only stop its
 * dividend. Whether the cash pays for it is decided every quarter; a dividend the cash or the
 * profits no longer cover then is missed.
 * @param request The action; the amount is the dividend per share in #SharePrice units.
 * @return The quote; StockQuote::value is one quarter's payout at the current number of shares.
 */
StockQuote StockMarket::QuoteDividendChange(const StockCapitalRequest &request) const
{
	const StockIssuer &issuer = this->Get(request.company);
	const SharePrice dividend{request.amount};
	if (dividend < 0) return StockQuote::Refused(StockRefusal::InvalidAmount);
	if (dividend > STOCK_MAX_PRICE) return StockQuote::Refused(StockRefusal::DividendTooHigh);

	StockQuote quote;
	quote.shares = issuer.total_shares;
	quote.price = dividend;
	quote.value = GetDividendPayout(issuer.total_shares, dividend);
	quote.price_after = issuer.GetSettledPrice();
	if (quote.value > std::max<Money>(issuer.retained_earnings, 0)) quote.refusal = StockRefusal::DividendNotCovered;
	if (dividend > 0 && request.in_arrears) quote.refusal = StockRefusal::InArrears;
	if (dividend > 0 && request.court != CourtRestriction::None) quote.refusal = StockRefusal::CourtOrder;
	return quote;
}

/**
 * Execute a capital action exactly as quoted.
 * @param request The action; it must be allowed.
 * @return What it changed outside the market.
 */
StockSettlement StockMarket::ExecuteCapitalAction(const StockCapitalRequest &request)
{
	const StockQuote quote = this->QuoteCapitalAction(request);
	StockSettlement settlement;
	assert(quote.IsAllowed());
	if (!quote.IsAllowed()) return settlement; // Asserts are off in release builds; never execute a refused action.

	switch (request.action) {
		case StockCapitalAction::Ipo:
		case StockCapitalAction::Issue: this->ExecuteIssue(request, quote, settlement); break;
		case StockCapitalAction::Buyback: this->ExecuteBuyback(request, quote, settlement); break;
		case StockCapitalAction::InjectFortune: this->ExecuteInjection(request, quote, settlement); break;
		case StockCapitalAction::SetDividend: this->GetMutable(request.company).dividend_per_share = quote.price; break;
		default: NOT_REACHED();
	}
	return settlement;
}

/**
 * Execute an IPO or a follow-on issue.
 * @param request The action.
 * @param quote Its quote.
 * @param settlement The settlement to fill.
 */
void StockMarket::ExecuteIssue(const StockCapitalRequest &request, const StockQuote &quote, StockSettlement &settlement)
{
	StockIssuer &issuer = this->GetMutable(request.company);
	const StakeLevels before = GetStakeLevels(issuer);

	const bool ipo = request.action == StockCapitalAction::Ipo;
	if (ipo) {
		/* The market has no opinion of a new listing yet: it trades at its fair value. */
		issuer.listed = true;
		issuer.sentiment = {};
		issuer.pressure.fill(SharePrice{0});
		issuer.previous_close = SharePrice{0};
		issuer.daily_closes.clear();
		issuer.monthly_closes.clear();
	}
	issuer.public_shares += quote.shares;
	issuer.total_shares += quote.shares;
	issuer.issued_this_year += quote.shares;
	if (ipo) issuer.issue_allowance_base = issuer.total_shares;
	issuer.months_since_issue = 0;

	this->BookCompanyFlow(settlement, request.company, LedgerCategory::ShareIssue, quote.value);
	this->BookCompanyFlow(settlement, request.company, LedgerCategory::UnderwritingFees, -quote.fee);
	AddFlow(settlement, StockParty::Public, CompanyID::Invalid(), -quote.value);
	AddFlow(settlement, StockParty::Fees, CompanyID::Invalid(), quote.fee);
	this->ReportStakeChanges(request.company, before, settlement);
}

/**
 * Execute a buyback.
 * @param request The action.
 * @param quote Its quote.
 * @param settlement The settlement to fill.
 */
void StockMarket::ExecuteBuyback(const StockCapitalRequest &request, const StockQuote &quote, StockSettlement &settlement)
{
	StockIssuer &issuer = this->GetMutable(request.company);
	const StakeLevels before = GetStakeLevels(issuer);

	const Valuation valuation = this->Value(request.company, request.fundamentals, request.market_multiple);
	const TradeExecution execution = ExecuteAgainstFloat(this->GetFreshSettledPrice(issuer, valuation), issuer.pressure[request.company], quote.shares, issuer.public_shares, StockTradeAction::Buy);
	issuer.public_shares -= quote.shares;
	issuer.total_shares -= quote.shares;
	issuer.pressure[request.company] = execution.order_pressure;
	issuer.traded_this_month[request.company] += quote.shares;
	issuer.months_since_buyback = 0;

	this->BookCompanyFlow(settlement, request.company, LedgerCategory::ShareIssue, -quote.value);
	this->BookCompanyFlow(settlement, request.company, LedgerCategory::BrokerFees, -quote.fee);
	AddFlow(settlement, StockParty::Public, CompanyID::Invalid(), quote.value);
	AddFlow(settlement, StockParty::Fees, CompanyID::Invalid(), quote.fee);
	this->ReportStakeChanges(request.company, before, settlement);
}

/**
 * Execute a founder capital injection.
 * @param request The action.
 * @param quote Its quote.
 * @param settlement The settlement to fill.
 */
void StockMarket::ExecuteInjection(const StockCapitalRequest &request, const StockQuote &quote, StockSettlement &settlement)
{
	StockIssuer &issuer = this->GetMutable(request.company);
	const StakeLevels before = GetStakeLevels(issuer);

	issuer.fortune -= quote.value;
	issuer.founder_shares += quote.shares;
	issuer.total_shares += quote.shares;

	this->BookCompanyFlow(settlement, request.company, LedgerCategory::ShareIssue, quote.value);
	AddFlow(settlement, StockParty::Founder, request.company, -quote.value);
	this->ReportStakeChanges(request.company, before, settlement);
}

/**
 * Get the accepted amounts of a capital action. For StockCapitalAction::SetDividend the range ends
 * at the largest dividend the retained earnings pay for one quarter; whether the cash pays for it
 * is decided every quarter.
 * @param request The action; its amount is ignored.
 * @return The range; empty when the action is not possible at all.
 */
StockRange StockMarket::GetCapitalActionRange(const StockCapitalRequest &request) const
{
	if (!this->HasCompany(request.company)) return StockRange::Refused(StockRefusal::InvalidCompany);
	const StockIssuer &issuer = this->Get(request.company);

	StockCapitalRequest probe = request;
	auto refusal_of = [&](int64_t amount) {
		probe.amount = amount;
		return this->QuoteCapitalAction(probe).refusal;
	};

	switch (request.action) {
		case StockCapitalAction::Ipo:
			return FindAcceptedRange(GetMinIpoShares(issuer.total_shares).base(), GetMaxIpoShares(issuer.total_shares).base(), refusal_of);

		case StockCapitalAction::Issue:
			return FindAcceptedRange(1, GetIssueAllowance(issuer.issue_allowance_base, issuer.issued_this_year).base(), refusal_of);

		case StockCapitalAction::Buyback: {
			const ShareCount volume_left = GetMonthlyVolumeCap(issuer.total_shares) - issuer.traded_this_month[request.company];
			return FindAcceptedRange(1, std::min(issuer.public_shares, volume_left).base(), refusal_of);
		}

		case StockCapitalAction::InjectFortune: {
			int64_t smallest = 1;
			if (issuer.listed) {
				const Valuation valuation = this->Value(request.company, request.fundamentals, request.market_multiple);
				const SharePrice price = std::max(this->GetFreshSettledPrice(issuer, valuation), valuation.fair_value);
				smallest = static_cast<int64_t>(GetSharesValue(ShareCount{1}, price, Rounding::Up));
			}
			return FindAcceptedRange(smallest, static_cast<int64_t>(issuer.fortune), refusal_of);
		}

		case StockCapitalAction::SetDividend:
			if (request.in_arrears || request.court != CourtRestriction::None) return {0, 0};
			return {0, GetLargestDividendCovered(issuer.retained_earnings, issuer.total_shares).base()};

		default:
			return StockRange::Refused(StockRefusal::InvalidAction);
	}
}

/**
 * Check and price a trade of a company in another company's shares, against the public float, at
 * the settled price plus the trader's own price impact this month.
 * @param request The trade.
 * @return The quote; StockQuote::price is the average price, StockQuote::price_after the trader's price for its next trade this month.
 */
StockQuote StockMarket::QuoteTrade(const StockTradeRequest &request) const
{
	if (!this->HasCompany(request.trader) || !this->HasCompany(request.issuer)) return StockQuote::Refused(StockRefusal::InvalidCompany);
	if (request.trader == request.issuer) return StockQuote::Refused(StockRefusal::OwnShares);
	if (request.trader_court == CourtRestriction::Proceedings) return StockQuote::Refused(StockRefusal::CourtOrder);
	if (request.issuer_suspended) return StockQuote::Refused(StockRefusal::TradingSuspended);
	if (request.issuer_in_tender) return StockQuote::Refused(StockRefusal::TenderOpen);
	const StockIssuer &issuer = this->Get(request.issuer);
	if (!issuer.listed) return StockQuote::Refused(StockRefusal::NotListed);
	if (request.action != StockTradeAction::Buy && request.action != StockTradeAction::Sell) return StockQuote::Refused(StockRefusal::InvalidAction);
	const bool forced = request.forced && request.action == StockTradeAction::Sell;

	const bool buy = request.action == StockTradeAction::Buy;
	const ShareCount shares = request.shares;
	if (shares <= 0) return StockQuote::Refused(StockRefusal::InvalidAmount);
	if (buy && shares > issuer.public_shares) return StockQuote::Refused(StockRefusal::NotEnoughFloat);
	if (!buy && shares > issuer.holdings[request.trader]) return StockQuote::Refused(StockRefusal::NotEnoughShares);
	if (!buy && shares > issuer.holdings[request.trader] - request.pledged) return StockQuote::Refused(StockRefusal::Pledged);
	if (!forced && shares > GetMonthlyVolumeCap(issuer.total_shares) - issuer.traded_this_month[request.trader]) return StockQuote::Refused(StockRefusal::MonthlyVolumeExceeded);

	const TradeExecution execution = ExecuteAgainstFloat(issuer.GetSettledPrice(), issuer.pressure[request.trader], shares, issuer.public_shares, request.action);
	StockQuote quote;
	quote.shares = shares;
	quote.price = execution.average_price;
	quote.value = execution.value;
	quote.fee = execution.fee;
	quote.cash = buy ? -(execution.value + execution.fee) : execution.value - execution.fee;
	quote.price_after = execution.after;
	if (buy && request.available_cash < execution.value + execution.fee) quote.refusal = StockRefusal::NotEnoughCash;
	return quote;
}

/**
 * Execute a trade exactly as quoted.
 * @param request The trade; it must be allowed.
 * @return What it changed outside the market.
 */
StockSettlement StockMarket::ExecuteTrade(const StockTradeRequest &request)
{
	const StockQuote quote = this->QuoteTrade(request);
	StockSettlement settlement;
	assert(quote.IsAllowed());
	if (!quote.IsAllowed()) return settlement;

	StockIssuer &issuer = this->GetMutable(request.issuer);
	const StakeLevels before = GetStakeLevels(issuer);
	const TradeExecution execution = ExecuteAgainstFloat(issuer.GetSettledPrice(), issuer.pressure[request.trader], quote.shares, issuer.public_shares, request.action);

	const bool buy = request.action == StockTradeAction::Buy;
	if (buy) {
		issuer.public_shares -= quote.shares;
		issuer.holdings[request.trader] += quote.shares;
	} else {
		issuer.public_shares += quote.shares;
		issuer.holdings[request.trader] -= quote.shares;
	}
	issuer.pressure[request.trader] = execution.order_pressure;
	issuer.traded_this_month[request.trader] += quote.shares;

	this->BookCompanyFlow(settlement, request.trader, LedgerCategory::ShareTrading, buy ? -quote.value : quote.value);
	this->BookCompanyFlow(settlement, request.trader, LedgerCategory::BrokerFees, -quote.fee);
	AddFlow(settlement, StockParty::Public, CompanyID::Invalid(), buy ? quote.value : -quote.value);
	AddFlow(settlement, StockParty::Fees, CompanyID::Invalid(), quote.fee);
	this->ReportStakeChanges(request.issuer, before, settlement);
	return settlement;
}

/**
 * Get the accepted share counts of a trade: up to the float (or the holding), the monthly volume left and what the cash pays for.
 * @param request The trade; its share count is ignored.
 * @return The range; empty when the trade is not possible at all.
 */
StockRange StockMarket::GetTradeRange(const StockTradeRequest &request) const
{
	if (!this->HasCompany(request.trader) || !this->HasCompany(request.issuer)) return StockRange::Refused(StockRefusal::InvalidCompany);
	if (request.trader == request.issuer) return StockRange::Refused(StockRefusal::OwnShares);
	if (request.trader_court == CourtRestriction::Proceedings) return StockRange::Refused(StockRefusal::CourtOrder);
	if (request.issuer_suspended) return StockRange::Refused(StockRefusal::TradingSuspended);
	if (request.issuer_in_tender) return StockRange::Refused(StockRefusal::TenderOpen);
	const StockIssuer &issuer = this->Get(request.issuer);
	if (request.action == StockTradeAction::Sell && issuer.holdings[request.trader] > 0 && issuer.holdings[request.trader] <= request.pledged) return StockRange::Refused(StockRefusal::Pledged);
	const ShareCount free_holding = std::max(issuer.holdings[request.trader] - request.pledged, ShareCount{0});
	const ShareCount available = request.action == StockTradeAction::Buy ? issuer.public_shares : free_holding;
	const ShareCount volume_left = GetMonthlyVolumeCap(issuer.total_shares) - issuer.traded_this_month[request.trader];

	StockTradeRequest probe = request;
	return FindAcceptedRange(1, std::min(available, volume_left).base(), [&](int64_t shares) {
		probe.shares = ShareCount{shares};
		return this->QuoteTrade(probe).refusal;
	});
}

/**
 * Estimate what buying more shares of an issuer costs a trader at today's settled price, one monthly
 * volume at a time: the trader's own price impact builds up within a month and starts afresh in the
 * next, as the exchange's trades do; the float shrinks with every purchase. A director sizes a raid
 * with it; nothing about the price is re-derived outside the exchange.
 * @param trader The buyer.
 * @param issuer The issuer; must be listed.
 * @param shares The shares to buy.
 * @return The estimated cost with fees; saturated when the float does not hold that many shares.
 */
Money StockMarket::EstimateStakeCost(CompanyID trader, CompanyID issuer, ShareCount shares) const
{
	if (shares <= 0 || !this->HasCompany(issuer)) return 0;
	const StockIssuer &target = this->Get(issuer);
	if (shares > target.public_shares) return std::numeric_limits<int64_t>::max();
	const ShareCount cap = GetMonthlyVolumeCap(target.total_shares);
	if (cap <= 0) return std::numeric_limits<int64_t>::max();

	const SharePrice settled = target.GetSettledPrice();
	ShareCount float_shares = target.public_shares;
	ShareCount volume = this->HasCompany(trader) ? target.traded_this_month[trader] : ShareCount{0};
	SharePrice pressure = this->HasCompany(trader) ? target.pressure[trader] : SharePrice{0};
	Money cost = 0;
	for (ShareCount left = shares; left > 0;) {
		const ShareCount room = cap - volume;
		if (room > 0) {
			const ShareCount batch = std::min(left, room);
			const TradeExecution execution = ExecuteAgainstFloat(settled, pressure, batch, float_shares, StockTradeAction::Buy);
			cost += execution.value + execution.fee;
			float_shares -= batch;
			left -= batch;
		}
		/* The next month: the volume and the trader's impact are renewed. */
		volume = ShareCount{0};
		pressure = SharePrice{0};
	}
	return cost;
}

/**
 * Get what an issuer's holders receive for their shares at a price, one entry per holder.
 * @param issuer_id The issuer.
 * @param excluded_holder A company that receives nothing (the acquirer in a merger), or invalid.
 * @param price_per_share The price per share.
 * @param rounding How each holder's amount is rounded.
 * @return The payouts: founder, public, then companies in index order.
 */
std::vector<StockMarket::Payout> StockMarket::GetPayouts(CompanyID issuer_id, CompanyID excluded_holder, SharePrice price_per_share, Rounding rounding) const
{
	const StockIssuer &issuer = this->Get(issuer_id);
	std::vector<Payout> payouts;
	auto add = [&](StockParty party, CompanyID company, ShareCount shares) {
		if (shares > 0) payouts.push_back({party, company, shares, GetSharesValue(shares, price_per_share, rounding)});
	};
	add(StockParty::Founder, issuer_id, issuer.founder_shares);
	add(StockParty::Public, CompanyID::Invalid(), issuer.public_shares);
	for (CompanyID holder = CompanyID::Begin(); holder < MAX_COMPANIES; ++holder) {
		if (holder != excluded_holder) add(StockParty::Company, holder, issuer.holdings[holder]);
	}
	return payouts;
}

/**
 * Check and price a merger: the acquirer, holding more than half of the target, buys out every
 * other share (public, other companies and the founder) at the merger price.
 * @param request The merger.
 * @return The quote; StockQuote::shares are the shares bought out, StockQuote::value the total payout.
 */
StockQuote StockMarket::QuoteMerger(const StockMergerRequest &request) const
{
	if (!this->HasCompany(request.acquirer) || !this->HasCompany(request.target)) return StockQuote::Refused(StockRefusal::InvalidCompany);
	if (request.acquirer == request.target) return StockQuote::Refused(StockRefusal::OwnShares);
	if (request.acquirer_court != CourtRestriction::None) return StockQuote::Refused(StockRefusal::CourtOrder);
	if (request.acquirer_in_arrears) return StockQuote::Refused(StockRefusal::MergerInArrears);
	if (request.target_suspended) return StockQuote::Refused(StockRefusal::TradingSuspended);
	if (request.target_in_tender) return StockQuote::Refused(StockRefusal::TenderOpen);
	const StockIssuer &target = this->Get(request.target);
	if (!target.listed) return StockQuote::Refused(StockRefusal::NotListed);
	if (!HasMergerControl(target.holdings[request.acquirer], target.total_shares)) return StockQuote::Refused(StockRefusal::NoControl);
	if (request.acquirer_pledged > 0) return StockQuote::Refused(StockRefusal::Pledged);

	const Valuation valuation = this->Value(request.target, request.target_fundamentals, request.market_multiple);
	StockQuote quote;
	quote.price = GetMergerPrice(this->GetFreshSettledPrice(target, valuation), valuation.fair_value);
	for (const Payout &payout : this->GetPayouts(request.target, request.acquirer, quote.price, Rounding::Up)) {
		quote.shares += payout.shares;
		quote.value += payout.amount;
	}
	/* The target's shares the acquirer pledged to banks cease to exist: what the merged company's limits do not cover is repaid with the merger. */
	quote.cash = -(quote.value + request.pledge_repayment);
	quote.price_after = quote.price;
	if (GetMergerCashNeeded(request, quote) > request.available_cash) quote.refusal = StockRefusal::NotEnoughCash;
	return quote;
}

/**
 * Get the part of the target's own cash a merger spends: the merger is one transaction, so the target's cash
 * that is not held in escrow pays for the buy-out and the banks' repayment first (StockMergerRequest::target_cash).
 * @param request The merger.
 * @param quote Its quote (the buy-out and the repayment: StockQuote::cash).
 * @return The target's cash used; never more than it has nor than the merger costs.
 */
Money StockMarket::GetMergerTargetCashUsed(const StockMergerRequest &request, const StockQuote &quote)
{
	return std::clamp<Money>(-quote.cash, 0, std::max<Money>(request.target_cash, 0));
}

/**
 * Get the cash the acquirer itself must bring to a merger: the part of the buy-out and the banks' repayment
 * the target's own cash does not pay (GetMergerTargetCashUsed()), and the target's overdraft, which the merged
 * company takes over.
 * @param request The merger.
 * @param quote Its quote.
 * @return The acquirer's part; never negative.
 */
Money StockMarket::GetMergerCashNeeded(const StockMergerRequest &request, const StockQuote &quote)
{
	return std::max<Money>(-quote.cash - GetMergerTargetCashUsed(request, quote), 0) + std::max<Money>(-request.target_cash, 0);
}

/**
 * Execute a merger as quoted: pay out every other shareholder (the founder into the fortune),
 * retire the target's founder, hand the target's own shareholdings to the acquirer (cancelling the
 * acquirer's own shares among them) and remove the target from the market. Markets doubt the
 * price an acquirer paid: a listed acquirer's sentiment cools. Absorbing the target's assets, cash
 * and debts is the caller's business.
 * @param request The merger; it must be allowed.
 * @param identity Name, colour, year and exit of the target's founder; the net worth is filled in.
 * @return What it changed outside the market.
 */
StockSettlement StockMarket::ExecuteMerger(const StockMergerRequest &request, const RetiredFounder &identity)
{
	const StockQuote quote = this->QuoteMerger(request);
	StockSettlement settlement;
	assert(quote.IsAllowed());
	if (!quote.IsAllowed()) return settlement;

	this->BookCompanyFlow(settlement, request.acquirer, LedgerCategory::Mergers, -quote.value);
	for (const Payout &payout : this->GetPayouts(request.target, request.acquirer, quote.price, Rounding::Up)) {
		switch (payout.party) {
			case StockParty::Founder:
				this->GetMutable(request.target).fortune += payout.amount;
				AddFlow(settlement, StockParty::Founder, request.target, payout.amount);
				break;
			case StockParty::Public:
				AddFlow(settlement, StockParty::Public, CompanyID::Invalid(), payout.amount);
				break;
			case StockParty::Company:
				this->BookCompanyFlow(settlement, payout.company, LedgerCategory::Mergers, payout.amount);
				break;
			default: NOT_REACHED();
		}
	}

	this->AbsorbProfitHistory(request.target, request.acquirer, request.target_fundamentals);
	this->Retire(request.target, identity);
	this->TransferPortfolio(request.target, request.acquirer, settlement);
	this->RemoveIssuer(request.target);

	StockIssuer &acquirer = this->GetMutable(request.acquirer);
	if (acquirer.listed) RecordSentimentNews(acquirer.sentiment, {SentimentNewsKind::Takeover, BasisPoints{-STOCK_SENTIMENT_TAKEOVER.base()}, 0, request.target});
	return settlement;
}

/**
 * Fill in the shareholdings an action leaves behind in an issuer.
 * @param issuer The issuer after the action.
 * @param preview The preview to fill.
 */
static void DescribeShareholdingsAfter(const StockIssuer &issuer, StockOrderPreview &preview)
{
	preview.total_shares_after = issuer.total_shares;
	preview.founder_stake_after = GetStakeShare(issuer.founder_shares, issuer.total_shares);
	preview.fortune_after = issuer.fortune;
}

/**
 * Fill in what a capital action executed on a copy of the market leaves behind: the shareholdings,
 * and the settled price once the action's cash is in the books (as the shell values the company
 * after every action).
 * @param request The action.
 * @param quote Its quote.
 * @param after The copy of the market the action was executed on.
 * @param preview The preview to fill.
 */
void StockMarket::DescribeCapitalActionAfter(const StockCapitalRequest &request, const StockQuote &quote, StockMarket &after, StockOrderPreview &preview) const
{
	CompanyFundamentals fundamentals = request.fundamentals;
	fundamentals.cash += quote.cash;
	after.Revalue(request.company, fundamentals, request.market_multiple);
	const StockIssuer &issuer = after.Get(request.company);
	DescribeShareholdingsAfter(issuer, preview);
	preview.settled_price_after = issuer.GetSettledPrice();
}

/**
 * Preview a capital action: its quote, and what executing it on a copy of the market leaves behind.
 * @param request The action.
 * @return The preview; only the quote for a refused action.
 */
StockOrderPreview StockMarket::PreviewCapitalAction(const StockCapitalRequest &request) const
{
	StockOrderPreview preview;
	preview.quote = this->QuoteCapitalAction(request);
	if (!preview.quote.IsAllowed()) return preview;

	/* The price before, on the request's fundamentals: the stored valuation may be older. */
	StockIssuer before = this->Get(request.company);
	before.valuation = this->Value(request.company, request.fundamentals, request.market_multiple);
	preview.settled_price_before = before.GetSettledPrice();

	StockMarket after = *this;
	preview.stake_changes = after.ExecuteCapitalAction(request).stake_changes;
	this->DescribeCapitalActionAfter(request, preview.quote, after, preview);
	if (request.action == StockCapitalAction::SetDividend) {
		const StockIssuer &issuer = after.Get(request.company);
		preview.founder_income = GetDividendPayout(issuer.founder_shares, issuer.dividend_per_share);
		preview.dividend_yield = GetDividendYield(issuer.dividend_per_share, issuer.GetSettledPrice());
	}
	return preview;
}

/**
 * Preview a trade: its quote, and the trader's stake after executing it on a copy of the market.
 * @param request The trade.
 * @return The preview; only the quote for a refused trade.
 */
StockOrderPreview StockMarket::PreviewTrade(const StockTradeRequest &request) const
{
	StockOrderPreview preview;
	preview.quote = this->QuoteTrade(request);
	if (!preview.quote.IsAllowed()) return preview;

	StockMarket after = *this;
	preview.stake_changes = after.ExecuteTrade(request).stake_changes;
	const StockIssuer &issuer = after.Get(request.issuer);
	DescribeShareholdingsAfter(issuer, preview);
	preview.settled_price_after = issuer.GetSettledPrice();
	preview.actor_stake_after = GetStakeShare(issuer.holdings[request.trader], issuer.total_shares);
	preview.actor_level_after = GetStakeLevel(issuer.holdings[request.trader], issuer.total_shares);
	return preview;
}

/**
 * Preview a merger: its quote, the founder's payout, and the cash and loan that pass to the acquirer.
 * @param request The merger.
 * @return The preview; only the quote for a refused merger.
 */
StockOrderPreview StockMarket::PreviewMerger(const StockMergerRequest &request) const
{
	StockOrderPreview preview;
	preview.quote = this->QuoteMerger(request);
	/* Who pays what, also when the cash does not suffice: the dialog says how much the acquirer itself must bring. */
	if (preview.quote.IsAllowed() || preview.quote.refusal == StockRefusal::NotEnoughCash) {
		preview.target_cash_used = GetMergerTargetCashUsed(request, preview.quote);
		preview.acquirer_cash_needed = GetMergerCashNeeded(request, preview.quote);
	}
	if (!preview.quote.IsAllowed()) return preview;

	StockMarket after = *this;
	const StockSettlement settlement = after.ExecuteMerger(request, RetiredFounder{});
	preview.stake_changes = settlement.stake_changes;
	for (const StockCashFlow &flow : settlement.flows) {
		if (flow.party == StockParty::Founder && flow.company == request.target) preview.founder_income += flow.amount;
	}
	preview.fortune_after = this->Get(request.target).fortune + preview.founder_income;
	preview.inherited_cash = request.target_fundamentals.cash;
	preview.inherited_loan = request.target_fundamentals.debt;
	return preview;
}

/**
 * Carry an absorbed company's profit history over to the acquirer's valuations, so the acquirer
 * is valued on the earnings of the combined business instead of losing the target's earnings for
 * the year it takes until upstream's accounts include them. The target's retained earnings do not
 * pass: the acquirer bought them with the merger, it did not earn them.
 * @param target The absorbed company; must be registered.
 * @param acquirer The acquirer; must be registered.
 * @param target_fundamentals The absorbed company's fundamentals.
 */
void StockMarket::AbsorbProfitHistory(CompanyID target, CompanyID acquirer, const CompanyFundamentals &target_fundamentals)
{
	const auto &absorbed = this->Get(target).profit_adjustments;
	auto &adjustments = this->GetMutable(acquirer).profit_adjustments;
	const size_t known = std::min<size_t>(target_fundamentals.quarters, STOCK_PROFIT_QUARTERS);
	for (size_t quarter = 0; quarter < known; quarter++) {
		adjustments[quarter + 1] += target_fundamentals.quarterly_profit[quarter] + absorbed[quarter + 1];
	}
}

/**
 * Let a day pass for a listed company: record yesterday's close and move the mood of the market by
 * the day's random move.
 * @param company The company; must be registered. Nothing happens unless it is listed.
 * @param noise The random move of the day.
 */
void StockMarket::AdvanceDay(CompanyID company, BasisPoints noise)
{
	StockIssuer &issuer = this->GetMutable(company);
	if (!issuer.listed) return;

	const SharePrice close = issuer.GetSettledPrice();
	issuer.previous_close = close;
	AppendPriceSample(issuer.daily_closes, close, STOCK_HISTORY_DAYS);
	issuer.sentiment.mood = MoveSentimentPart(issuer.sentiment.mood, noise, STOCK_SENTIMENT_MOOD_MAX);
}

/**
 * Let a month pass: record the monthly closes, make every trader's monthly volume available again
 * (and forget its price impact), age the cooling-off between issues and buybacks and let the market
 * sentiment fade. Run after the day's AdvanceDay().
 */
void StockMarket::AdvanceMonth()
{
	for (CompanyID id = CompanyID::Begin(); id < MAX_COMPANIES; ++id) {
		if (!this->HasCompany(id)) continue;
		StockIssuer &issuer = this->GetMutable(id);
		if (issuer.listed) {
			AppendPriceSample(issuer.monthly_closes, issuer.previous_close, STOCK_HISTORY_MONTHS);
			AdvanceSentimentMonth(issuer.sentiment);
		}
		issuer.traded_this_month.fill(ShareCount{0});
		issuer.pressure.fill(SharePrice{0});
		if (issuer.months_since_issue < UINT8_MAX) issuer.months_since_issue++;
		if (issuer.months_since_buyback < UINT8_MAX) issuer.months_since_buyback++;
	}
}

/** Start a new quarter of profit adjustments, in step with upstream's quarterly accounts. */
void StockMarket::ShiftQuarter()
{
	for (CompanyID id = CompanyID::Begin(); id < MAX_COMPANIES; ++id) {
		if (!this->HasCompany(id)) continue;
		auto &quarters = this->GetMutable(id).profit_adjustments;
		std::copy_backward(quarters.begin(), quarters.end() - 1, quarters.end());
		quarters[0] = 0;
	}
}

/**
 * Add a quarter's profit to a company's retained earnings, when upstream closes the quarter. The
 * profit is upstream's (income less running costs, property maintenance and interest, with the
 * exchange's own operating flows: dividends received, fees), the money the company earned; a loss
 * reduces the retained earnings.
 * @param company The company; must be registered.
 * @param profit The profit of the quarter that just ended.
 */
void StockMarket::RetainQuarterProfit(CompanyID company, Money profit)
{
	this->GetMutable(company).retained_earnings += profit;
}

/**
 * Charge a loss the ledger books as capital to a company's retained earnings at once: the money left
 * the company for good (a fee, a premium, a penalty), so dividends must not pay it out as profit.
 * @param company The company; must be registered.
 * @param loss The loss; zero or more.
 */
void StockMarket::ChargeRetainedEarnings(CompanyID company, Money loss)
{
	this->GetMutable(company).retained_earnings -= std::max<Money>(loss, 0);
}

/**
 * Pay a company's quarterly dividend to every share: the founder's part into the fortune, the
 * public's part out of the economy, other companies' part as their operating income. A dividend is
 * paid only when both the cash and the retained earnings cover it and the company is not in arrears
 * with a bank; otherwise it is missed. A listed company's market reacts to the dividend
 * (GetDividendNews()), and the record counts it.
 * @param company The company; must be registered.
 * @param available_cash Cash the company may spend.
 * @param in_arrears Whether the company is in arrears with a bank: a company that does not pay its lenders pays no dividend.
 * @param court_order Whether an insolvency court order (probation, proceedings) stops its dividends.
 * @return What the dividend came to.
 */
DividendResult StockMarket::PayDividend(CompanyID company, Money available_cash, bool in_arrears, bool court_order)
{
	StockIssuer &issuer = this->GetMutable(company);
	const SharePrice dividend = issuer.dividend_per_share;
	const SharePrice price = std::max(issuer.GetSettledPrice(), STOCK_MIN_PRICE);

	DividendResult result;
	result.declared = dividend > 0;
	if (result.declared) {
		for (const Payout &payout : this->GetPayouts(company, CompanyID::Invalid(), dividend, Rounding::Down)) result.total += payout.amount;
		result.covered_by_profits = issuer.retained_earnings >= result.total;
		result.in_arrears = in_arrears;
		result.court_order = court_order;
		result.paid = result.covered_by_profits && !in_arrears && !court_order && available_cash >= result.total;
	}

	const bool covered = IsDividendCoveredByEarnings(dividend, issuer.total_shares, issuer.valuation.annual_earnings);
	const std::optional<SentimentNews> news = GetDividendNews(issuer.dividend_record.last_paid, dividend, result.paid, price, covered);
	if (news.has_value() && issuer.listed) RecordSentimentNews(issuer.sentiment, *news);
	const BasisPoints payout_ratio = GetDividendPayoutRatio(dividend, issuer.total_shares, issuer.valuation.annual_earnings);
	issuer.dividend_record = UpdateDividendRecord(issuer.dividend_record, dividend, result.paid, payout_ratio);
	if (!result.paid) return result;

	issuer.retained_earnings -= result.total;
	this->BookCompanyFlow(result.settlement, company, LedgerCategory::DividendsPaid, -result.total);
	for (const Payout &payout : this->GetPayouts(company, CompanyID::Invalid(), dividend, Rounding::Down)) {
		switch (payout.party) {
			case StockParty::Founder:
				issuer.fortune += payout.amount;
				result.founder += payout.amount;
				AddFlow(result.settlement, StockParty::Founder, company, payout.amount);
				break;
			case StockParty::Public:
				AddFlow(result.settlement, StockParty::Public, CompanyID::Invalid(), payout.amount);
				break;
			case StockParty::Company:
				this->BookCompanyFlow(result.settlement, payout.company, LedgerCategory::DividendsReceived, payout.amount);
				break;
			default: NOT_REACHED();
		}
	}
	return result;
}

/**
 * Let the market react to a listed company's quarterly results: an earnings surprise against the
 * trend moves the sentiment (GetEarningsNews()). The fair value itself, and with it the settled
 * price, has moved with the quarter's valuation already.
 * @param company The company; must be registered. Nothing happens unless it is listed.
 * @param fundamentals Its fundamentals, with the quarter that just ended as the most recent.
 */
void StockMarket::ReactToResults(CompanyID company, const CompanyFundamentals &fundamentals)
{
	StockIssuer &issuer = this->GetMutable(company);
	if (!issuer.listed) return;
	const std::optional<EarningsSurprise> surprise = GetEarningsSurprise(fundamentals, issuer.profit_adjustments);
	if (!surprise.has_value()) return;
	const std::optional<SentimentNews> news = GetEarningsNews(*surprise);
	if (news.has_value()) RecordSentimentNews(issuer.sentiment, *news);
}

/** Start a new economy year: the issue allowance is renewed. */
void StockMarket::StartYear()
{
	for (CompanyID id = CompanyID::Begin(); id < MAX_COMPANIES; ++id) {
		if (!this->HasCompany(id)) continue;
		StockIssuer &issuer = this->GetMutable(id);
		issuer.issued_this_year = ShareCount{0};
		issuer.issue_allowance_base = issuer.total_shares;
	}
}

/**
 * Move shares of an issuer from one holder to another, or to the public float, outside the market: a
 * seized pledge sold by auction or kept by a lending company. No price is paid here (the debt market
 * settles the money) and the traders' monthly volumes are not touched: an auction is announced and
 * open for a month, which gives the warning the volume cap gives for trades. Threshold crossings are
 * reported as for any trade.
 * @param issuer The company whose shares move; must be registered.
 * @param from The holder giving them up; must hold them.
 * @param to The company receiving them (not the issuer itself), or CompanyID::Invalid() for the public.
 * @param shares The number of shares; positive.
 * @return The threshold crossings.
 */
StockSettlement StockMarket::TransferShares(CompanyID issuer, CompanyID from, CompanyID to, ShareCount shares)
{
	StockSettlement settlement;
	StockIssuer &target = this->GetMutable(issuer);
	assert(shares > 0 && from != issuer && to != issuer && target.holdings[from] >= shares);
	if (shares <= 0 || from == issuer || to == issuer || target.holdings[from] < shares) return settlement;
	const StakeLevels before = GetStakeLevels(target);
	target.holdings[from] -= shares;
	if (to == CompanyID::Invalid()) {
		target.public_shares += shares;
	} else {
		target.holdings[to] += shares;
	}
	this->ReportStakeChanges(issuer, before, settlement);
	return settlement;
}

/**
 * Buy shares of an issuer for a tender offer at its close: from the public float and from the holders
 * that tendered, at the offer's price, outside the market. The traders' monthly volumes and price
 * impacts are not touched and no broker fee is charged: the offer was announced and open for months,
 * which gives the warning the volume cap gives. Threshold crossings are reported as for any trade.
 * @param issuer The company whose shares are bought; must be registered and listed.
 * @param bidder The buyer; must be registered and not the issuer.
 * @param price The offer's price per share.
 * @param from_public Shares bought from the public float.
 * @param from_holders Shares bought from each other company; never from the bidder or the issuer.
 * @return The payments (the bidder pays every seller, rounded down per seller) and the threshold crossings.
 */
StockSettlement StockMarket::ExecuteTenderPurchase(CompanyID issuer, CompanyID bidder, SharePrice price, ShareCount from_public, const CompanyShares &from_holders)
{
	StockSettlement settlement;
	StockIssuer &target = this->GetMutable(issuer);
	assert(bidder != issuer && from_public >= 0 && from_public <= target.public_shares);
	if (bidder == issuer || from_public < 0 || from_public > target.public_shares) return settlement;
	const StakeLevels before = GetStakeLevels(target);

	Money paid = 0;
	const Money to_public = GetSharesValue(from_public, price, Rounding::Down);
	target.public_shares -= from_public;
	target.holdings[bidder] += from_public;
	AddFlow(settlement, StockParty::Public, CompanyID::Invalid(), to_public);
	paid += to_public;
	for (CompanyID holder = CompanyID::Begin(); holder < MAX_COMPANIES; ++holder) {
		const ShareCount shares = from_holders[holder];
		if (shares <= 0 || holder == bidder || holder == issuer) continue;
		assert(target.holdings[holder] >= shares);
		const ShareCount moved = std::min(shares, target.holdings[holder]);
		const Money value = GetSharesValue(moved, price, Rounding::Down);
		target.holdings[holder] -= moved;
		target.holdings[bidder] += moved;
		this->BookCompanyFlow(settlement, holder, LedgerCategory::TenderOffers, value);
		paid += value;
	}
	this->BookCompanyFlow(settlement, bidder, LedgerCategory::TenderOffers, -paid);
	this->ReportStakeChanges(issuer, before, settlement);
	return settlement;
}

/**
 * Set how the market prices a company while a tender offer for it is open (StockIssuer::bid_price):
 * part of the way towards the best offer's price. Clear it with a zero price when the last offer ends.
 * @param company The company; must be registered.
 * @param price The best open offer's price; zero for none.
 * @param weight How far towards it the market goes (GetBidSupportWeight()).
 */
void StockMarket::SetBidSupport(CompanyID company, SharePrice price, BasisPoints weight)
{
	StockIssuer &issuer = this->GetMutable(company);
	if (!issuer.listed || price <= 0 || weight <= 0) {
		issuer.bid_price = SharePrice{0};
		issuer.bid_weight = BASIS_POINTS_NONE;
		return;
	}
	issuer.bid_price = ClampSharePrice(price);
	issuer.bid_weight = std::min(weight, BASIS_POINTS_FULL);
}

/**
 * Issue new shares to the creditors of a company, as an insolvency court converts their claims in a
 * restructuring (insolvency_court.h): a bank's or the bondholders' shares join the public float, a
 * lending company's become its holding. No money moves (the claims are cancelled instead). A private
 * company the court gives outside shareholders is listed by it, at a neutral sentiment as a listing
 * opens; the issue starts the cooling-off of buybacks. Threshold crossings are reported.
 * @param company The company; must be registered.
 * @param allocations The new shares by holder; none may go to the company itself.
 * @return The threshold crossings.
 */
StockSettlement StockMarket::IssueToCreditors(CompanyID company, const std::vector<CreditorShareAllocation> &allocations)
{
	StockSettlement settlement;
	StockIssuer &issuer = this->GetMutable(company);
	ShareCount total{0};
	for (const CreditorShareAllocation &allocation : allocations) {
		assert(allocation.shares >= 0 && allocation.holder != company);
		if (allocation.shares > 0 && allocation.holder != company) total += allocation.shares;
	}
	if (total <= 0) return settlement;
	const StakeLevels before = GetStakeLevels(issuer);
	if (!issuer.listed) {
		/* The market has no opinion of a company the court lists: it trades at its fair value. */
		issuer.listed = true;
		issuer.sentiment = {};
		issuer.pressure.fill(SharePrice{0});
		issuer.previous_close = SharePrice{0};
		issuer.daily_closes.clear();
		issuer.monthly_closes.clear();
	}
	for (const CreditorShareAllocation &allocation : allocations) {
		if (allocation.shares <= 0 || allocation.holder == company) continue;
		if (allocation.holder == CompanyID::Invalid()) {
			issuer.public_shares += allocation.shares;
		} else {
			issuer.holdings[allocation.holder] += allocation.shares;
		}
	}
	issuer.total_shares += total;
	issuer.months_since_issue = 0;
	this->ReportStakeChanges(company, before, settlement);
	return settlement;
}

/**
 * Pay what is left of a company's estate to its shareholders, every share alike (a liquidation or a
 * sale of the whole company by the court, after every creditor was paid): the founder's part into the
 * fortune, the public's out of the economy, other companies' part into their cash. The amount is shared
 * per share rounded down; the public receives what the rounding leaves, so exactly the amount is paid.
 * @param company The company; must be registered.
 * @param amount What is left for the shareholders.
 * @param category The ledger category of the payments (the company pays, holders receive).
 * @return The payments.
 */
StockSettlement StockMarket::PayResidual(CompanyID company, Money amount, LedgerCategory category)
{
	StockSettlement settlement;
	if (amount <= 0) return settlement;
	StockIssuer &issuer = this->GetMutable(company);
	const SharePrice per_share{MulDivSaturating(static_cast<int64_t>(amount), SHARE_PRICE_SCALE, issuer.total_shares.base(), Rounding::Down)};
	Money paid = 0;
	for (const Payout &payout : this->GetPayouts(company, CompanyID::Invalid(), per_share, Rounding::Down)) {
		if (payout.party == StockParty::Founder) {
			this->GetMutable(company).fortune += payout.amount;
			AddFlow(settlement, StockParty::Founder, company, payout.amount);
			paid += payout.amount;
		} else if (payout.party == StockParty::Company) {
			settlement.flows.push_back({StockParty::Company, payout.company, category, payout.amount});
			paid += payout.amount;
		}
	}
	AddFlow(settlement, StockParty::Public, CompanyID::Invalid(), amount - paid);
	settlement.flows.push_back({StockParty::Company, company, category, -amount});
	return settlement;
}

/**
 * Take money from a founder's banked fortune into the company: an insolvency court claws back the
 * dividends the founder banked shortly before the company failed. No shares are issued for it.
 * @param company The company; must be registered.
 * @param amount What is taken; at most the fortune.
 * @param category The ledger category of the company's receipt.
 * @return The two flows.
 */
StockSettlement StockMarket::TakeFromFortune(CompanyID company, Money amount, LedgerCategory category)
{
	StockSettlement settlement;
	StockIssuer &issuer = this->GetMutable(company);
	const Money taken = std::min(std::max<Money>(amount, 0), issuer.fortune);
	if (taken <= 0) return settlement;
	issuer.fortune -= taken;
	AddFlow(settlement, StockParty::Founder, company, -taken);
	settlement.flows.push_back({StockParty::Company, company, category, taken});
	return settlement;
}

/**
 * Get what a company's equity is worth at the exchange's valuation, without the floor at zero the fair
 * value has: book value plus the earnings value. Negative when the debts exceed the assets and the
 * earnings. An insolvency court ranks shareholders after creditors by it.
 * @param company The company; must be registered.
 * @param fundamentals Its fundamentals now.
 * @param market_multiple Price/earnings multiple of the market.
 * @return The equity; may be negative.
 */
Money StockMarket::GetSignedFairEquity(CompanyID company, const CompanyFundamentals &fundamentals, BasisPoints market_multiple) const
{
	const Valuation valuation = this->Value(company, fundamentals, market_multiple);
	return valuation.book_value + GetEarningsValue(valuation.annual_earnings, valuation.multiple);
}

/**
 * A company was bought outside the exchange (upstream's bankruptcy sale): its shares become
 * worthless and are written off by their holders, its founder retires with the fortune, and its
 * own shareholdings pass to the buyer (who paid for them as part of the company's value).
 * @param absorbed The company bought; must be registered.
 * @param acquirer The buyer; must be registered.
 * @param identity Name, colour, year and exit of the absorbed company's founder.
 * @return The threshold crossings caused by the transferred shareholdings.
 */
StockSettlement StockMarket::SettleAcquisition(CompanyID absorbed, CompanyID acquirer, const RetiredFounder &identity)
{
	StockSettlement settlement;
	this->Retire(absorbed, identity);
	this->TransferPortfolio(absorbed, acquirer, settlement);
	this->RemoveIssuer(absorbed);
	return settlement;
}

/**
 * A company ceased to exist without a buyer (bankruptcy, closure): its founder retires with the
 * fortune, its shares are written off and its own shareholdings return to the public float.
 * @param company The company; must be registered.
 * @param identity Name, colour, year and exit of its founder.
 */
void StockMarket::RemoveCompany(CompanyID company, const RetiredFounder &identity)
{
	this->Retire(company, identity);
	this->ReturnPortfolioToPublic(company);
	this->RemoveIssuer(company);
}

/**
 * Add a company's founder to the retired founders with the fortune as final net worth (whatever
 * the shares were worth has been paid into the fortune, or is lost). When the list is full the
 * poorest founder makes room, or the new one is not kept.
 * @param company The company; must be registered.
 * @param identity Name, colour, year and exit of the founder.
 */
void StockMarket::Retire(CompanyID company, const RetiredFounder &identity)
{
	RetiredFounder record = identity;
	record.company = company;
	record.net_worth = this->Get(company).fortune;

	if (this->retired_founders.size() >= STOCK_RETIRED_FOUNDERS_MAX) {
		auto poorest = std::ranges::min_element(this->retired_founders, {}, &RetiredFounder::net_worth);
		if (poorest->net_worth >= record.net_worth) return;
		this->retired_founders.erase(poorest);
	}
	this->retired_founders.push_back(std::move(record));
}

/**
 * Hand a company's shareholdings to another company. Shares of the receiver itself are cancelled:
 * a company never holds its own shares.
 * @param from The company giving up its shareholdings.
 * @param to The company receiving them.
 * @param settlement The settlement to record threshold crossings in (none for \a from).
 */
void StockMarket::TransferPortfolio(CompanyID from, CompanyID to, StockSettlement &settlement)
{
	for (CompanyID id = CompanyID::Begin(); id < MAX_COMPANIES; ++id) {
		if (id == from || !this->HasCompany(id)) continue;
		StockIssuer &issuer = this->GetMutable(id);
		const ShareCount shares = issuer.holdings[from];
		if (shares == 0) continue;

		const StakeLevels before = GetStakeLevels(issuer);
		issuer.holdings[from] = ShareCount{0};
		if (id == to) {
			issuer.total_shares -= shares;
		} else {
			issuer.holdings[to] += shares;
		}
		this->ReportStakeChanges(id, before, settlement, from);
	}
}

/**
 * Return a company's shareholdings to the public float of their issuers.
 * @param company The company giving them up.
 */
void StockMarket::ReturnPortfolioToPublic(CompanyID company)
{
	for (CompanyID id = CompanyID::Begin(); id < MAX_COMPANIES; ++id) {
		if (id == company || !this->HasCompany(id)) continue;
		StockIssuer &issuer = this->GetMutable(id);
		issuer.public_shares += issuer.holdings[company];
		issuer.holdings[company] = ShareCount{0};
	}
}

/**
 * Remove a company from the market. Shares other companies held in it are gone with it.
 * @param company The company; it must not hold shares any more.
 */
void StockMarket::RemoveIssuer(CompanyID company)
{
	this->issuers.Remove(company);
	for (CompanyID id = CompanyID::Begin(); id < MAX_COMPANIES; ++id) {
		if (!this->HasCompany(id)) continue;
		StockIssuer &issuer = this->GetMutable(id);
		issuer.traded_this_month[company] = ShareCount{0};
		issuer.pressure[company] = SharePrice{0};
	}
}

/**
 * Move shares held by unregistered companies, or by an issuer in itself, to the public float.
 * Only damaged savegames contain such holdings.
 * @return Number of holdings moved.
 */
uint StockMarket::RepairOrphanedHoldings()
{
	uint repaired = 0;
	for (CompanyID id = CompanyID::Begin(); id < MAX_COMPANIES; ++id) {
		if (!this->HasCompany(id)) continue;
		StockIssuer &issuer = this->GetMutable(id);
		for (CompanyID holder = CompanyID::Begin(); holder < MAX_COMPANIES; ++holder) {
			if (issuer.holdings[holder] == 0 || (holder != id && this->HasCompany(holder))) continue;
			issuer.public_shares += issuer.holdings[holder];
			issuer.holdings[holder] = ShareCount{0};
			repaired++;
		}
	}
	return repaired;
}

/**
 * Set a company's retained earnings, for savegames that predate them.
 * @param company The company; must be registered.
 * @param retained_earnings The retained earnings.
 */
void StockMarket::SetRetainedEarnings(CompanyID company, Money retained_earnings)
{
	this->GetMutable(company).retained_earnings = retained_earnings;
}

/**
 * Check every invariant of the market.
 * @return A description of the first broken invariant, or std::nullopt when all hold.
 */
std::optional<std::string> StockMarket::FindInconsistency() const
{
	for (CompanyID id = CompanyID::Begin(); id < MAX_COMPANIES; ++id) {
		if (!this->HasCompany(id)) continue;
		const StockIssuer &issuer = this->Get(id);
		if (issuer.founder_shares <= 0 || issuer.public_shares < 0) return fmt::format("company {}: founder shares {}, public shares {}", id, issuer.founder_shares.base(), issuer.public_shares.base());

		ShareCount registered = issuer.founder_shares + issuer.public_shares;
		for (CompanyID holder = CompanyID::Begin(); holder < MAX_COMPANIES; ++holder) {
			const ShareCount shares = issuer.holdings[holder];
			if (shares < 0) return fmt::format("company {}: company {} holds {} shares", id, holder, shares.base());
			if (shares != 0 && (holder == id || !this->HasCompany(holder))) return fmt::format("company {}: {} shares held by company {}, which cannot hold them", id, shares.base(), holder);
			registered += shares;
		}
		if (registered != issuer.total_shares) return fmt::format("company {}: {} shares registered, {} outstanding", id, registered.base(), issuer.total_shares.base());
		if (issuer.total_shares > STOCK_MAX_TOTAL_SHARES) return fmt::format("company {}: {} shares outstanding", id, issuer.total_shares.base());
		if (!issuer.listed && issuer.founder_shares != issuer.total_shares) return fmt::format("company {}: unlisted with outside shareholders", id);
		if (!issuer.listed && !(issuer.sentiment == MarketSentiment{})) return fmt::format("company {}: unlisted with a market sentiment", id);
		if (std::abs(issuer.sentiment.mood.base()) > STOCK_SENTIMENT_MOOD_MAX.base() || std::abs(issuer.sentiment.news.base()) > STOCK_SENTIMENT_NEWS_MAX.base()) {
			return fmt::format("company {}: sentiment out of bounds ({}/{})", id, issuer.sentiment.mood.base(), issuer.sentiment.news.base());
		}
		if (issuer.sentiment.recent.size() > STOCK_SENTIMENT_NEWS_KEPT) return fmt::format("company {}: {} pieces of sentiment news", id, issuer.sentiment.recent.size());
		if (issuer.fortune < 0) return fmt::format("company {}: negative fortune", id);
		if (issuer.bid_price < 0 || issuer.bid_weight < 0 || issuer.bid_weight > BASIS_POINTS_FULL || (!issuer.listed && issuer.bid_price != 0)) return fmt::format("company {}: bid support {}/{}", id, issuer.bid_price.base(), issuer.bid_weight.base());
	}
	return std::nullopt;
}
