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

/** Stake level of every company in one issuer, indexed by the holder. */
using StakeLevels = TypedIndexContainer<std::array<StakeLevel, MAX_COMPANIES>, CompanyID>;

/**
 * Make a refused quote.
 * @param refusal Why the action is refused.
 * @return The quote.
 */
static StockQuote Refuse(StockRefusal refusal)
{
	StockQuote quote;
	quote.refusal = refusal;
	return quote;
}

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
 * Record every threshold crossing in an issuer since a snapshot of its stake levels. Passive
 * crossings count too: an issue dilutes every holder, a buyback concentrates them.
 * @param issuer_id The issuer.
 * @param before Stake levels before the action.
 * @param issuer The issuer after the action.
 * @param settlement The settlement to add the crossings to.
 * @param ignored_holder A holder whose crossings are not reported (a company being absorbed).
 */
static void AppendStakeChanges(CompanyID issuer_id, const StakeLevels &before, const StockIssuer &issuer, StockSettlement &settlement, CompanyID ignored_holder = CompanyID::Invalid())
{
	const StakeLevels after = GetStakeLevels(issuer);
	for (CompanyID holder = CompanyID::Begin(); holder < MAX_COMPANIES; ++holder) {
		if (holder == ignored_holder || before[holder] == after[holder]) continue;
		settlement.stake_changes.push_back({issuer_id, holder, before[holder], after[holder]});
	}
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
 * Make an empty range.
 * @param refusal Why no amount is possible.
 * @return The range.
 */
static StockRange RefuseRange(StockRefusal refusal)
{
	StockRange range;
	range.refusal = refusal;
	return range;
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
	if (lowest != StockRefusal::None) return RefuseRange(lowest);
	if (lo > hi) return RefuseRange(StockRefusal::InvalidAmount);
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
 * Register a newly founded company: unlisted, with founder shares only and no fortune.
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
 * Value a company from its fundamentals; its shareholdings count at the stored fair values of
 * their issuers, so no market price (which trades can push) enters a valuation, and cross-holdings
 * do not recurse.
 * @param company The company; must be registered.
 * @param fundamentals The company's fundamentals.
 * @param market_multiple Price/earnings multiple of the market.
 * @return The valuation.
 */
Valuation StockMarket::Value(CompanyID company, const CompanyFundamentals &fundamentals, BasisPoints market_multiple) const
{
	const StockIssuer &issuer = this->Get(company);
	ValuationInputs inputs;
	inputs.book_value = fundamentals.vehicle_value + fundamentals.cash - fundamentals.loan + this->GetHoldingsFairValue(company);
	inputs.earnings = GetValuationEarnings(fundamentals, issuer.profit_adjustments);
	inputs.market_multiple = market_multiple;
	inputs.dividend_record = issuer.dividend_record;
	inputs.shares = issuer.total_shares;
	return ValueCompany(inputs);
}

/**
 * Value a company and store the valuation; prices move towards it from the next day on.
 * @param company The company; must be registered.
 * @param fundamentals The company's fundamentals.
 * @param market_multiple Price/earnings multiple of the market.
 */
void StockMarket::Revalue(CompanyID company, const CompanyFundamentals &fundamentals, BasisPoints market_multiple)
{
	this->GetMutable(company).valuation = this->Value(company, fundamentals, market_multiple);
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
 * Get the value of a company's shareholdings at market prices, as upstream's company value counts them.
 * @param holder The holding company.
 * @return The value.
 */
Money StockMarket::GetHoldingsMarketValue(CompanyID holder) const
{
	Money value = 0;
	for (CompanyID id = CompanyID::Begin(); id < MAX_COMPANIES; ++id) {
		if (id == holder || !this->HasCompany(id)) continue;
		const StockIssuer &issuer = this->Get(id);
		if (issuer.holdings[holder] > 0) value += GetSharesValue(issuer.holdings[holder], issuer.GetMarketPrice(), Rounding::Down);
	}
	return value;
}

/**
 * Get the net worth of a company's founder: fortune plus founder shares at the market price
 * (book value per share while unlisted).
 * @param company The company; must be registered.
 * @return The net worth.
 */
Money StockMarket::GetFounderNetWorth(CompanyID company) const
{
	const StockIssuer &issuer = this->Get(company);
	return ::GetFounderNetWorth(issuer.fortune, issuer.founder_shares, issuer.GetScorePrice());
}

/**
 * Get the value of a company's founder shares: the part of the founder's net worth that is not banked.
 * @param company The company; must be registered.
 * @return Founder shares at the market price (book value per share while unlisted).
 */
Money StockMarket::GetFounderStakeValue(CompanyID company) const
{
	const StockIssuer &issuer = this->Get(company);
	return ::GetFounderStakeValue(issuer.founder_shares, issuer.GetScorePrice());
}

/**
 * Check and price a capital action of a company on its own shares.
 * @param request The action.
 * @return The quote.
 */
StockQuote StockMarket::QuoteCapitalAction(const StockCapitalRequest &request) const
{
	if (!this->HasCompany(request.company)) return Refuse(StockRefusal::InvalidCompany);
	switch (request.action) {
		case StockCapitalAction::Ipo: return this->QuoteIpo(request);
		case StockCapitalAction::Issue: return this->QuoteIssue(request);
		case StockCapitalAction::Buyback: return this->QuoteBuyback(request);
		case StockCapitalAction::InjectFortune: return this->QuoteInjection(request);
		case StockCapitalAction::SetDividend: return this->QuoteDividendChange(request);
		default: return Refuse(StockRefusal::InvalidAction);
	}
}

/**
 * Quote an IPO: new shares sold to the public at the fair value less #STOCK_IPO_DISCOUNT, less the underwriting fee.
 * @param request The action; the amount is the number of new shares.
 * @return The quote.
 */
StockQuote StockMarket::QuoteIpo(const StockCapitalRequest &request) const
{
	const StockIssuer &issuer = this->Get(request.company);
	if (issuer.listed) return Refuse(StockRefusal::AlreadyListed);
	if (request.fundamentals.quarters < STOCK_IPO_MIN_QUARTERS) return Refuse(StockRefusal::AccountsTooShort);

	const Valuation valuation = this->Value(request.company, request.fundamentals, request.market_multiple);
	if (valuation.book_value <= 0) return Refuse(StockRefusal::BookValueNotPositive);

	const ShareCount shares{request.amount};
	if (shares < GetMinIpoShares(issuer.total_shares) || shares > GetMaxIpoShares(issuer.total_shares)) return Refuse(StockRefusal::IpoSizeOutOfRange);
	if (shares > STOCK_MAX_TOTAL_SHARES - issuer.total_shares) return Refuse(StockRefusal::TooManyShares);

	const IssueTerms terms = PriceIssue(valuation.fair_value, STOCK_IPO_DISCOUNT, shares);
	StockQuote quote;
	quote.shares = shares;
	quote.price = terms.price;
	quote.value = terms.gross;
	quote.fee = terms.fee;
	quote.cash = terms.gross - terms.fee;
	quote.price_after = terms.price;
	return quote;
}

/**
 * Quote a follow-on issue: new shares sold to the public at a discount to fair value that grows with the size.
 * @param request The action; the amount is the number of new shares.
 * @return The quote.
 */
StockQuote StockMarket::QuoteIssue(const StockCapitalRequest &request) const
{
	const StockIssuer &issuer = this->Get(request.company);
	if (!issuer.listed) return Refuse(StockRefusal::NotListed);
	if (issuer.months_since_buyback < STOCK_CAPITAL_COOLING_OFF_MONTHS) return Refuse(StockRefusal::CapitalCoolingOff);

	const ShareCount shares{request.amount};
	if (shares <= 0) return Refuse(StockRefusal::InvalidAmount);
	if (shares > GetIssueAllowance(issuer.issue_allowance_base, issuer.issued_this_year)) return Refuse(StockRefusal::IssueAllowanceExceeded);
	if (shares > STOCK_MAX_TOTAL_SHARES - issuer.total_shares) return Refuse(StockRefusal::TooManyShares);

	const Valuation valuation = this->Value(request.company, request.fundamentals, request.market_multiple);
	const IssueTerms terms = PriceIssue(valuation.fair_value, GetIssueDiscount(shares, issuer.total_shares), shares);
	StockQuote quote;
	quote.shares = shares;
	quote.price = terms.price;
	quote.value = terms.gross;
	quote.fee = terms.fee;
	quote.cash = terms.gross - terms.fee;
	quote.price_after = issuer.GetMarketPrice();
	return quote;
}

/**
 * Quote a buyback: shares bought from the float with price impact (but never below fair value) and cancelled.
 * @param request The action; the amount is the number of shares.
 * @return The quote.
 */
StockQuote StockMarket::QuoteBuyback(const StockCapitalRequest &request) const
{
	const StockIssuer &issuer = this->Get(request.company);
	if (!issuer.listed) return Refuse(StockRefusal::NotListed);
	if (issuer.months_since_issue < STOCK_CAPITAL_COOLING_OFF_MONTHS) return Refuse(StockRefusal::CapitalCoolingOff);

	const ShareCount shares{request.amount};
	if (shares <= 0) return Refuse(StockRefusal::InvalidAmount);
	if (shares > issuer.public_shares) return Refuse(StockRefusal::NotEnoughFloat);
	if (shares > GetMonthlyVolumeCap(issuer.total_shares) - issuer.traded_this_month[request.company]) return Refuse(StockRefusal::MonthlyVolumeExceeded);

	const Valuation valuation = this->Value(request.company, request.fundamentals, request.market_multiple);
	const TradeExecution execution = ExecuteAgainstFloat(issuer.base_price, issuer.order_pressure, shares, issuer.public_shares, StockTradeAction::Buy);
	StockQuote quote;
	quote.shares = shares;
	quote.price = GetBuybackPrice(execution, valuation.fair_value);
	quote.value = GetSharesValue(shares, quote.price, Rounding::Up);
	quote.fee = ApplyBasisPoints(quote.value, STOCK_BROKER_FEE, Rounding::Up);
	quote.cash = -(quote.value + quote.fee);
	quote.price_after = execution.after;
	if (request.available_cash < quote.value + quote.fee) quote.refusal = StockRefusal::NotEnoughCash;
	return quote;
}

/**
 * Quote a founder capital injection: banked fortune paid into the company. A listed company
 * issues new founder shares for it at the market price or the fair value, whichever is higher
 * (so pushing the price down first gains the founder nothing); an unlisted company belongs to its
 * founder entirely and issues none.
 * @param request The action; the amount is the money injected.
 * @return The quote.
 */
StockQuote StockMarket::QuoteInjection(const StockCapitalRequest &request) const
{
	const StockIssuer &issuer = this->Get(request.company);
	const Money amount{request.amount};
	if (amount <= 0) return Refuse(StockRefusal::InvalidAmount);
	if (amount > issuer.fortune) return Refuse(StockRefusal::NotEnoughFortune);

	StockQuote quote;
	quote.value = amount;
	if (issuer.listed) {
		const Valuation valuation = this->Value(request.company, request.fundamentals, request.market_multiple);
		quote.price = std::max(issuer.GetMarketPrice(), valuation.fair_value);
		quote.shares = ShareCount{MulDivSaturating(static_cast<int64_t>(amount), SHARE_PRICE_SCALE, quote.price.base(), Rounding::Down)};
		if (quote.shares <= 0) return Refuse(StockRefusal::AmountTooSmall);
		if (quote.shares > STOCK_MAX_TOTAL_SHARES - issuer.total_shares) return Refuse(StockRefusal::TooManyShares);
		/* Whole shares only: the founder pays for the shares received, never more than offered. */
		quote.value = GetSharesValue(quote.shares, quote.price, Rounding::Up);
		quote.price_after = issuer.GetMarketPrice();
	}
	quote.cash = quote.value;
	return quote;
}

/**
 * Quote a change of the declared dividend. Any dividend is accepted; whether it can be paid is decided every quarter.
 * @param request The action; the amount is the dividend per share in #SharePrice units.
 * @return The quote; StockQuote::value is one quarter's payout at the current number of shares.
 */
StockQuote StockMarket::QuoteDividendChange(const StockCapitalRequest &request) const
{
	const StockIssuer &issuer = this->Get(request.company);
	const SharePrice dividend{request.amount};
	if (dividend < 0) return Refuse(StockRefusal::InvalidAmount);
	if (dividend > STOCK_MAX_PRICE) return Refuse(StockRefusal::DividendTooHigh);

	StockQuote quote;
	quote.shares = issuer.total_shares;
	quote.price = dividend;
	quote.value = GetDividendPayout(issuer.total_shares, dividend);
	quote.price_after = issuer.listed ? issuer.GetMarketPrice() : SharePrice{0};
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
		/* Trading starts at the offer price; the price then moves towards the fair value. */
		issuer.listed = true;
		issuer.base_price = quote.price;
		issuer.order_pressure = SharePrice{0};
		issuer.previous_close = quote.price;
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
	AppendStakeChanges(request.company, before, issuer, settlement);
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

	const TradeExecution execution = ExecuteAgainstFloat(issuer.base_price, issuer.order_pressure, quote.shares, issuer.public_shares, StockTradeAction::Buy);
	issuer.public_shares -= quote.shares;
	issuer.total_shares -= quote.shares;
	issuer.order_pressure = execution.order_pressure;
	issuer.traded_this_month[request.company] += quote.shares;
	issuer.months_since_buyback = 0;

	this->BookCompanyFlow(settlement, request.company, LedgerCategory::ShareIssue, -quote.value);
	this->BookCompanyFlow(settlement, request.company, LedgerCategory::BrokerFees, -quote.fee);
	AddFlow(settlement, StockParty::Public, CompanyID::Invalid(), quote.value);
	AddFlow(settlement, StockParty::Fees, CompanyID::Invalid(), quote.fee);
	AppendStakeChanges(request.company, before, issuer, settlement);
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
	AppendStakeChanges(request.company, before, issuer, settlement);
}

/**
 * Get the accepted amounts of a capital action. For StockCapitalAction::SetDividend the range ends
 * at the largest dividend the current cash pays for one quarter; larger dividends are accepted, but
 * would be missed unless the cash grows.
 * @param request The action; its amount is ignored.
 * @return The range; empty when the action is not possible at all.
 */
StockRange StockMarket::GetCapitalActionRange(const StockCapitalRequest &request) const
{
	if (!this->HasCompany(request.company)) return RefuseRange(StockRefusal::InvalidCompany);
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
				const SharePrice price = std::max(issuer.GetMarketPrice(), this->Value(request.company, request.fundamentals, request.market_multiple).fair_value);
				smallest = static_cast<int64_t>(GetSharesValue(ShareCount{1}, price, Rounding::Up));
			}
			return FindAcceptedRange(smallest, static_cast<int64_t>(issuer.fortune), refusal_of);
		}

		case StockCapitalAction::SetDividend: {
			const SharePrice affordable = request.available_cash > 0 ? GetPricePerShare(request.available_cash, issuer.total_shares, Rounding::Down) : SharePrice{0};
			return {0, std::min(affordable, STOCK_MAX_PRICE).base()};
		}

		default:
			return RefuseRange(StockRefusal::InvalidAction);
	}
}

/**
 * Check and price a trade of a company in another company's shares, against the public float.
 * @param request The trade.
 * @return The quote; StockQuote::price is the average price.
 */
StockQuote StockMarket::QuoteTrade(const StockTradeRequest &request) const
{
	if (!this->HasCompany(request.trader) || !this->HasCompany(request.issuer)) return Refuse(StockRefusal::InvalidCompany);
	if (request.trader == request.issuer) return Refuse(StockRefusal::OwnShares);
	const StockIssuer &issuer = this->Get(request.issuer);
	if (!issuer.listed) return Refuse(StockRefusal::NotListed);
	if (request.action != StockTradeAction::Buy && request.action != StockTradeAction::Sell) return Refuse(StockRefusal::InvalidAction);

	const bool buy = request.action == StockTradeAction::Buy;
	const ShareCount shares = request.shares;
	if (shares <= 0) return Refuse(StockRefusal::InvalidAmount);
	if (buy && shares > issuer.public_shares) return Refuse(StockRefusal::NotEnoughFloat);
	if (!buy && shares > issuer.holdings[request.trader]) return Refuse(StockRefusal::NotEnoughShares);
	if (shares > GetMonthlyVolumeCap(issuer.total_shares) - issuer.traded_this_month[request.trader]) return Refuse(StockRefusal::MonthlyVolumeExceeded);

	const TradeExecution execution = ExecuteAgainstFloat(issuer.base_price, issuer.order_pressure, shares, issuer.public_shares, request.action);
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
	const TradeExecution execution = ExecuteAgainstFloat(issuer.base_price, issuer.order_pressure, quote.shares, issuer.public_shares, request.action);

	const bool buy = request.action == StockTradeAction::Buy;
	if (buy) {
		issuer.public_shares -= quote.shares;
		issuer.holdings[request.trader] += quote.shares;
	} else {
		issuer.public_shares += quote.shares;
		issuer.holdings[request.trader] -= quote.shares;
	}
	issuer.order_pressure = execution.order_pressure;
	issuer.traded_this_month[request.trader] += quote.shares;

	this->BookCompanyFlow(settlement, request.trader, LedgerCategory::ShareTrading, buy ? -quote.value : quote.value);
	this->BookCompanyFlow(settlement, request.trader, LedgerCategory::BrokerFees, -quote.fee);
	AddFlow(settlement, StockParty::Public, CompanyID::Invalid(), buy ? quote.value : -quote.value);
	AddFlow(settlement, StockParty::Fees, CompanyID::Invalid(), quote.fee);
	AppendStakeChanges(request.issuer, before, issuer, settlement);
	return settlement;
}

/**
 * Get the accepted share counts of a trade: up to the float (or the holding), the monthly volume left and what the cash pays for.
 * @param request The trade; its share count is ignored.
 * @return The range; empty when the trade is not possible at all.
 */
StockRange StockMarket::GetTradeRange(const StockTradeRequest &request) const
{
	if (!this->HasCompany(request.trader) || !this->HasCompany(request.issuer)) return RefuseRange(StockRefusal::InvalidCompany);
	if (request.trader == request.issuer) return RefuseRange(StockRefusal::OwnShares);
	const StockIssuer &issuer = this->Get(request.issuer);
	const ShareCount available = request.action == StockTradeAction::Buy ? issuer.public_shares : issuer.holdings[request.trader];
	const ShareCount volume_left = GetMonthlyVolumeCap(issuer.total_shares) - issuer.traded_this_month[request.trader];

	StockTradeRequest probe = request;
	return FindAcceptedRange(1, std::min(available, volume_left).base(), [&](int64_t shares) {
		probe.shares = ShareCount{shares};
		return this->QuoteTrade(probe).refusal;
	});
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
	if (!this->HasCompany(request.acquirer) || !this->HasCompany(request.target)) return Refuse(StockRefusal::InvalidCompany);
	if (request.acquirer == request.target) return Refuse(StockRefusal::OwnShares);
	const StockIssuer &target = this->Get(request.target);
	if (!target.listed) return Refuse(StockRefusal::NotListed);
	if (!HasMergerControl(target.holdings[request.acquirer], target.total_shares)) return Refuse(StockRefusal::NoControl);

	const Valuation valuation = this->Value(request.target, request.target_fundamentals, request.market_multiple);
	StockQuote quote;
	quote.price = GetMergerPrice(target.GetMarketPrice(), valuation.fair_value);
	for (const Payout &payout : this->GetPayouts(request.target, request.acquirer, quote.price, Rounding::Up)) {
		quote.shares += payout.shares;
		quote.value += payout.amount;
	}
	quote.cash = -quote.value;
	quote.price_after = quote.price;
	if (request.available_cash < quote.value) quote.refusal = StockRefusal::NotEnoughCash;
	return quote;
}

/**
 * Execute a merger as quoted: pay out every other shareholder (the founder into the fortune),
 * retire the target's founder, hand the target's own shareholdings to the acquirer (cancelling the
 * acquirer's own shares among them) and remove the target from the market. Absorbing the target's
 * assets, cash and debts is the caller's business.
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
 * Preview a capital action: its quote, and what executing it on a copy of the market leaves behind.
 * @param request The action.
 * @return The preview; only the quote for a refused action.
 */
StockOrderPreview StockMarket::PreviewCapitalAction(const StockCapitalRequest &request) const
{
	StockOrderPreview preview;
	preview.quote = this->QuoteCapitalAction(request);
	if (!preview.quote.IsAllowed()) return preview;

	StockMarket after = *this;
	preview.stake_changes = after.ExecuteCapitalAction(request).stake_changes;
	const StockIssuer &issuer = after.Get(request.company);
	DescribeShareholdingsAfter(issuer, preview);
	if (request.action == StockCapitalAction::SetDividend) {
		preview.founder_income = GetDividendPayout(issuer.founder_shares, issuer.dividend_per_share);
		preview.dividend_yield = GetDividendYield(issuer.dividend_per_share, issuer.GetScorePrice());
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
	if (!preview.quote.IsAllowed()) return preview;

	StockMarket after = *this;
	const StockSettlement settlement = after.ExecuteMerger(request, RetiredFounder{});
	preview.stake_changes = settlement.stake_changes;
	for (const StockCashFlow &flow : settlement.flows) {
		if (flow.party == StockParty::Founder && flow.company == request.target) preview.founder_income += flow.amount;
	}
	preview.fortune_after = this->Get(request.target).fortune + preview.founder_income;
	preview.inherited_cash = request.target_fundamentals.cash;
	preview.inherited_loan = request.target_fundamentals.loan;
	return preview;
}

/**
 * Carry an absorbed company's profit history over to the acquirer's valuations, so the acquirer
 * is valued on the earnings of the combined business instead of losing the target's earnings for
 * the year it takes until upstream's accounts include them.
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
 * Let a day pass for a listed company: record yesterday's close, move the base price towards the
 * fair value (with noise) and let the order pressure fade.
 * @param company The company; must be registered. Nothing happens unless it is listed.
 * @param noise The random move of the day.
 */
void StockMarket::AdvanceDay(CompanyID company, BasisPoints noise)
{
	StockIssuer &issuer = this->GetMutable(company);
	if (!issuer.listed) return;

	const SharePrice close = issuer.GetMarketPrice();
	issuer.previous_close = close;
	AppendPriceSample(issuer.daily_closes, close, STOCK_HISTORY_DAYS);

	issuer.base_price = StepBasePrice(issuer.base_price, issuer.valuation.fair_value, noise);
	issuer.order_pressure = ClampOrderPressure(DecayOrderPressure(issuer.order_pressure), issuer.base_price);
}

/**
 * Let a month pass: record the monthly closes, make every trader's monthly volume available again
 * and age the cooling-off between issues and buybacks. Run after the day's AdvanceDay().
 */
void StockMarket::AdvanceMonth()
{
	for (CompanyID id = CompanyID::Begin(); id < MAX_COMPANIES; ++id) {
		if (!this->HasCompany(id)) continue;
		StockIssuer &issuer = this->GetMutable(id);
		if (issuer.listed) AppendPriceSample(issuer.monthly_closes, issuer.previous_close, STOCK_HISTORY_MONTHS);
		issuer.traded_this_month.fill(ShareCount{0});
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
 * Pay a company's quarterly dividend to every share: the founder's part into the fortune, the
 * public's part out of the economy, other companies' part as their operating income. A dividend
 * the company cannot afford in full is skipped and counts as missed.
 * @param company The company; must be registered.
 * @param available_cash Cash the company may spend.
 * @return What the dividend came to.
 */
DividendResult StockMarket::PayDividend(CompanyID company, Money available_cash)
{
	StockIssuer &issuer = this->GetMutable(company);
	const SharePrice dividend = issuer.dividend_per_share;
	const SharePrice yield_price = std::max(issuer.listed ? issuer.GetMarketPrice() : issuer.valuation.fair_value, STOCK_MIN_PRICE);

	DividendResult result;
	result.declared = dividend > 0;
	if (!result.declared) {
		issuer.dividend_record = UpdateDividendRecord(issuer.dividend_record, SharePrice{0}, false, yield_price);
		return result;
	}

	const std::vector<Payout> payouts = this->GetPayouts(company, CompanyID::Invalid(), dividend, Rounding::Down);
	for (const Payout &payout : payouts) result.total += payout.amount;
	result.paid = available_cash >= result.total;
	issuer.dividend_record = UpdateDividendRecord(issuer.dividend_record, dividend, result.paid, yield_price);
	if (!result.paid) return result;

	this->BookCompanyFlow(result.settlement, company, LedgerCategory::DividendsPaid, -result.total);
	for (const Payout &payout : payouts) {
		switch (payout.party) {
			case StockParty::Founder:
				issuer.fortune += payout.amount;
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
 * Let the market react to a listed company's quarterly results: the base price jumps part of the way to the new fair value.
 * @param company The company; must be registered. Nothing happens unless it is listed.
 */
void StockMarket::ReactToResults(CompanyID company)
{
	StockIssuer &issuer = this->GetMutable(company);
	if (!issuer.listed) return;
	issuer.base_price = ::ReactToResults(issuer.base_price, issuer.valuation.fair_value);
	issuer.order_pressure = ClampOrderPressure(issuer.order_pressure, issuer.base_price);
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
		AppendStakeChanges(id, before, issuer, settlement, from);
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
		if (this->HasCompany(id)) this->GetMutable(id).traded_this_month[company] = ShareCount{0};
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
		if (issuer.listed && (issuer.base_price < STOCK_MIN_PRICE || issuer.base_price > STOCK_MAX_PRICE)) return fmt::format("company {}: base price {}", id, issuer.base_price.base());
		if (issuer.fortune < 0) return fmt::format("company {}: negative fortune", id);
	}
	return std::nullopt;
}
