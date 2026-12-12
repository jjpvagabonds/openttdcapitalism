/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file stock.cpp The shell around the stock exchange model: inputs from the game, settlements
 * through the ledger, lifecycle and periodic hooks, newspaper and diagnostics.
 *
 * Daily work is O(companies): prices step towards the stored fair values. Valuations walk the
 * vehicles; they run monthly, quarterly (after the dividends) and for the companies an action
 * of the exchange touched.
 */

#include "../stdafx.h"
#include "bank_func.h"
#include "climate_func.h"
#include "credit_func.h"
#include "debt_func.h"
#include "insolvency_func.h"
#include "corporate_gui.h"
#include "corporate_save_version.h"
#include "corporate_text.h"
#include "ledger_func.h"
#include "stock_base.h"
#include "stock_func.h"
#include "tender_func.h"

#include "../aircraft.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../core/backup_type.hpp"
#include "../core/random_func.hpp"
#include "../debug.h"
#include "../network/network.h"
#include "../openttd.h"
#include "../settings_type.h"
#include "../strings_func.h"
#include "../timer/timer_game_calendar.h"
#include "../timer/timer_game_economy.h"
#include "../vehicle_base.h"
#include "../vehicle_func.h"
#include "../window_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Upstream's acquisition of a company by #_current_company (economy.cpp): it posts the takeover
 * news, informs the scripts, moves every vehicle, station, tile and town rating to the acquirer and
 * deletes the company. Made non-static for the stock exchange's merger (tagged there).
 * @param c The company to absorb.
 * @param hostile_takeover Whether to word the news as a takeover rather than a bankruptcy sale.
 */
void DoAcquireCompany(Company *c, bool hostile_takeover);

StockMarket _stock_market;

/**
 * Check whether the stock exchange is open: the corporate layer and its stock exchange setting
 * are both on. While it is closed every action is refused and prices stand still.
 * @return True when the stock exchange is open.
 */
bool IsStockExchangeEnabled()
{
	return _settings_game.corporate.enabled && _settings_game.corporate.stock_exchange;
}

/* Inputs from the game. */

/**
 * Check whether a vehicle counts towards the book value: the vehicles upstream's company value counts.
 * @param v The vehicle.
 * @return True for every part of a company-buildable vehicle except aircraft shadows and rotors.
 */
static bool IsValuedVehicle(const Vehicle *v)
{
	if (!IsCompanyBuildableVehicleType(v)) return false;
	return v->type != VEH_AIRCRAFT || Aircraft::From(v)->IsNormalAircraft();
}

/**
 * Read a company's accounts: cash, total debt, quarterly profits and the credit rating's adjustment
 * of the multiple. Vehicles are counted separately.
 * @param c The company.
 * @return The fundamentals without the vehicle value.
 */
static CompanyFundamentals GatherAccounts(const Company *c)
{
	CompanyFundamentals fundamentals;
	fundamentals.cash = c->money;
	fundamentals.debt = GetCompanyTotalDebt(c->index);
	fundamentals.receivables = GetCompanyLoanReceivablesValue(c->index);
	fundamentals.credit_adjustment = GetCompanyCreditValuationAdjustment(c->index);
	fundamentals.quarters = c->num_valid_stat_ent;
	const size_t known = std::min<size_t>(c->num_valid_stat_ent, STOCK_PROFIT_QUARTERS);
	for (size_t quarter = 0; quarter < known; quarter++) {
		fundamentals.quarterly_profit[quarter] = c->old_economy[quarter].income + c->old_economy[quarter].expenses;
	}
	return fundamentals;
}

/** Every company's vehicles' value, by company. */
using CompanyVehicleValues = TypedIndexContainer<std::array<Money, MAX_COMPANIES>, CompanyID>;

/**
 * The vehicles' value of every company at its last valuation, for queries of the windows
 * (StockQueryBasis::LastValuation). Local display data: never read by game logic, not saved,
 * rebuilt after a load. Commands and directors walk the vehicles afresh (StockQueryBasis::Now).
 */
static CompanyVehicleValues _display_vehicle_values{};

/**
 * Add up the value of every company's vehicles, with a single walk over the vehicles.
 * @return The values, by company.
 */
static CompanyVehicleValues GatherAllVehicleValues()
{
	CompanyVehicleValues values{};
	for (const Vehicle *v : Vehicle::Iterate()) {
		if (v->owner < MAX_COMPANIES && IsValuedVehicle(v)) values[v->owner] += v->value;
	}
	return values;
}

/**
 * Every company's vehicle value for game logic during the corporate layer's periodic work: one walk
 * over the vehicles serves every query of the same work (the finance directors' snapshots, previews and
 * plans, the commands they execute, the revaluations) instead of a walk per query (M2 review: 20 to 40
 * walks per AI company and month, and up to hundreds for a raider planning a tender offer). Only the
 * periodic work opens a scope (#StockVehicleValueScope): while it runs no vehicle moves, is bought or
 * sold, or loses value, except through the companies it merges, sells or removes, whose hooks drop the
 * values (InvalidateStockVehicleValues()). Outside a scope (commands of players and scripts, windows) the
 * vehicles are walked afresh. Every client runs the same work in the same tick: the values are the same
 * everywhere, and equal to a walk: from debug level 1 (every scripted check) the scope compares them with
 * a walk at its end and logs an "inconsistent market", which the scripts fail on.
 */
static struct {
	int depth = 0; ///< Scopes open.
	bool valid = false; ///< Whether #values describe the vehicles as they are.
	CompanyVehicleValues values{}; ///< The values, by company.
} _logic_vehicle_values;

StockVehicleValueScope::StockVehicleValueScope()
{
	if (_logic_vehicle_values.depth++ == 0) _logic_vehicle_values.valid = false;
}

StockVehicleValueScope::~StockVehicleValueScope()
{
	if (--_logic_vehicle_values.depth > 0) return;
	if (_logic_vehicle_values.valid && _debug_corporate_level >= 1) {
		/* The scripted checks run at level 1 and fail on an inconsistent market: what the work used must still be the walk's. */
		const CompanyVehicleValues walked = GatherAllVehicleValues();
		for (CompanyID company = CompanyID::Begin(); company < MAX_COMPANIES; ++company) {
			if (walked[company] == _logic_vehicle_values.values[company]) continue;
			Debug(corporate, 0, "Stock: inconsistent market: company {} has vehicles worth {} but the periodic work counted {}", company, walked[company], _logic_vehicle_values.values[company]);
		}
	}
	_logic_vehicle_values.valid = false;
}

/** Forget the vehicle values of the open scope: vehicles changed owner or ceased to exist (a merger, a sale, a removal). */
void InvalidateStockVehicleValues()
{
	_logic_vehicle_values.valid = false;
}

/**
 * Get every company's vehicle value for game logic: from the open scope's walk, or a walk now.
 * @return The values, by company.
 */
static const CompanyVehicleValues &GetLogicVehicleValues()
{
	if (_logic_vehicle_values.depth == 0 || !_logic_vehicle_values.valid) {
		_logic_vehicle_values.values = GatherAllVehicleValues();
		_logic_vehicle_values.valid = _logic_vehicle_values.depth > 0;
	}
	return _logic_vehicle_values.values;
}

/**
 * Gather what the stock exchange needs to value a company. Vehicles count at what they would fetch
 * if sold (not at upstream's one and a half times), so that buying or selling vehicles leaves the
 * fair value unchanged; infrastructure counts through the earnings it produces.
 * @param company The company; must exist.
 * @param basis Whether to take the vehicles as they are now or at the last valuation.
 * @return Its fundamentals. StockQueryBasis::Now walks all vehicles (once per periodic work, see #StockVehicleValueScope).
 */
CompanyFundamentals GatherCompanyFundamentals(CompanyID company, StockQueryBasis basis)
{
	CompanyFundamentals fundamentals = GatherAccounts(Company::Get(company));
	if (basis == StockQueryBasis::LastValuation) {
		fundamentals.vehicle_value = _display_vehicle_values[company];
		return fundamentals;
	}
	if (_logic_vehicle_values.depth > 0) {
		fundamentals.vehicle_value = GetLogicVehicleValues()[company];
		return fundamentals;
	}
	for (const Vehicle *v : Vehicle::Iterate()) {
		if (v->owner == company && IsValuedVehicle(v)) fundamentals.vehicle_value += v->value;
	}
	return fundamentals;
}

/**
 * Value one company from the current game state and store the valuation.
 * @param company The company; must exist.
 */
static void RevalueCompany(CompanyID company)
{
	if (!_stock_market.HasCompany(company)) return;
	const CompanyFundamentals fundamentals = GatherCompanyFundamentals(company, StockQueryBasis::Now);
	_display_vehicle_values[company] = fundamentals.vehicle_value;
	_stock_market.Revalue(company, fundamentals, GetMarketPriceEarningsMultiple());
}

/**
 * Gather the fundamentals of every company, with a single walk over the vehicles. Also refreshes the
 * vehicle values the windows' quotes use (display data).
 * @return The fundamentals by company.
 */
CompanyFundamentalsTable GatherAllCompanyFundamentals()
{
	const CompanyVehicleValues vehicle_values = GetLogicVehicleValues();
	CompanyFundamentalsTable all{};
	for (const Company *c : Company::Iterate()) {
		all[c->index] = GatherAccounts(c);
		all[c->index].vehicle_value = vehicle_values[c->index];
	}
	_display_vehicle_values = vehicle_values;
	return all;
}

/**
 * Value every company, with a single walk over the vehicles.
 * @param fundamentals Every company's fundamentals (GatherAllCompanyFundamentals()).
 */
static void RevalueAllCompanies(const CompanyFundamentalsTable &fundamentals)
{
	for (const Company *c : Company::Iterate()) {
		if (_stock_market.HasCompany(c->index)) _stock_market.Revalue(c->index, fundamentals[c->index], GetMarketPriceEarningsMultiple());
	}
}
/**
 * Check whether a company may act on the stock exchange at all.
 * @param company The acting company.
 * @return StockRefusal::None, or why it may not.
 */
StockRefusal CheckStockActor(CompanyID company)
{
	if (!IsStockExchangeEnabled()) return StockRefusal::ExchangeDisabled;
	if (!Company::IsValidID(company) || !_stock_market.HasCompany(company)) return StockRefusal::InvalidCompany;
	return StockRefusal::None;
}

/**
 * Gather a capital action with the company's current fundamentals and cash.
 * @param company The acting company.
 * @param action The action.
 * @param amount Its amount.
 * @param basis Whether to value the company's vehicles now or take their value at its last valuation.
 * @return The request for the model.
 */
StockCapitalRequest MakeStockCapitalRequest(CompanyID company, StockCapitalAction action, int64_t amount, StockQueryBasis basis)
{
	StockCapitalRequest request;
	request.company = company;
	request.action = action;
	request.amount = amount;
	request.market_multiple = GetMarketPriceEarningsMultiple();
	if (Company::IsValidID(company)) {
		request.fundamentals = GatherCompanyFundamentals(company, basis);
		request.available_cash = GetAvailableMoney(company);
		request.in_arrears = IsCompanyInArrears(company);
		request.court = GetCompanyCourtRestriction(company);
		request.in_tender = IsCompanyInTender(company);
	}
	return request;
}

/**
 * Gather a trade with the trader's current cash.
 * @param trader The trading company.
 * @param action Buy or sell.
 * @param issuer The company whose shares are traded.
 * @param shares Number of shares.
 * @return The request for the model.
 */
StockTradeRequest MakeStockTradeRequest(CompanyID trader, StockTradeAction action, CompanyID issuer, ShareCount shares)
{
	StockTradeRequest request;
	request.trader = trader;
	request.action = action;
	request.issuer = issuer;
	request.shares = shares;
	request.pledged = ShareCount{GetPledgedShares(trader, issuer)};
	request.trader_court = GetCompanyCourtRestriction(trader);
	request.issuer_suspended = GetCompanyCourtRestriction(issuer) == CourtRestriction::Proceedings;
	request.issuer_in_tender = IsCompanyInTender(issuer);
	if (Company::IsValidID(trader)) request.available_cash = GetAvailableMoney(trader);
	return request;
}

/**
 * Get the target's own cash a merger may spend: its cash less what it holds in escrow for its own tender
 * offers (StockMergerRequest::target_cash). Its real cash, also with infinite money: the shell moves it.
 * @param target The target; must exist.
 * @return The cash; negative for an overdraft.
 */
static Money GetMergerTargetCash(CompanyID target)
{
	return Company::Get(target)->money - GetTenderEscrow(target);
}

/**
 * Gather a merger with the target's current fundamentals and the acquirer's cash.
 * @param acquirer The controlling shareholder.
 * @param target The company to absorb.
 * @param basis Whether to value the target's vehicles now or take their value at its last valuation.
 * @return The request for the model.
 */
StockMergerRequest MakeStockMergerRequest(CompanyID acquirer, CompanyID target, StockQueryBasis basis)
{
	StockMergerRequest request;
	request.acquirer = acquirer;
	request.target = target;
	request.market_multiple = GetMarketPriceEarningsMultiple();
	/* The target's shares the acquirer pledged cease to exist: banks are repaid what the merged company's limits do not cover; other pledges stop the merger. */
	const MergerPledgeTerms pledges = GetMergerPledgeTerms(acquirer, target, basis);
	request.acquirer_pledged = pledges.refusal != DebtRefusal::None ? pledges.shares : ShareCount{0};
	request.pledge_repayment = pledges.refusal == DebtRefusal::None ? pledges.total : Money{0};
	request.acquirer_court = GetCompanyCourtRestriction(acquirer);
	request.acquirer_in_arrears = IsCompanyInArrears(acquirer);
	request.target_suspended = GetCompanyCourtRestriction(target) == CourtRestriction::Proceedings;
	request.target_in_tender = IsCompanyInTender(target);
	if (Company::IsValidID(acquirer)) request.available_cash = GetAvailableMoney(acquirer);
	if (Company::IsValidID(target)) {
		request.target_fundamentals = GatherCompanyFundamentals(target, basis);
		request.target_cash = GetMergerTargetCash(target);
	}
	return request;
}

/* Diagnostics. */

/**
 * Get the name of a refusal, for debug output and the console.
 * @param refusal The refusal.
 * @return Its name.
 */
std::string_view GetStockRefusalName(StockRefusal refusal)
{
	static constexpr std::array<std::string_view, to_underlying(StockRefusal::End)> NAMES{
		"allowed", "exchange disabled", "invalid company", "invalid action", "invalid amount", "already listed", "not listed",
		"accounts too short", "book value not positive", "IPO size out of range", "issue allowance exceeded", "cooling-off",
		"too many shares", "not enough float", "monthly volume exceeded", "not enough shares", "not enough cash",
		"not enough fortune", "amount too small", "own shares", "no control", "vehicle limit", "dividend too high",
		"dividend not covered by profits", "in arrears", "pledged", "court order", "trading suspended", "tender offer open",
		"acquirer in arrears",
	};
	return to_underlying(refusal) < NAMES.size() ? NAMES[to_underlying(refusal)] : "invalid";
}

/**
 * Get the name of a stake level, for debug output.
 * @param level The level.
 * @return Its name.
 */
static std::string_view GetStakeLevelName(StakeLevel level)
{
	static constexpr std::array<std::string_view, to_underlying(StakeLevel::End)> NAMES{"none", "disclosure", "insider", "tender", "control"};
	return to_underlying(level) < NAMES.size() ? NAMES[to_underlying(level)] : "invalid";
}

/**
 * Get the name of a capital action, for debug output.
 * @param action The action.
 * @return Its name.
 */
static std::string_view GetCapitalActionName(StockCapitalAction action)
{
	static constexpr std::array<std::string_view, to_underlying(StockCapitalAction::End)> NAMES{"IPO", "issue", "buyback", "fortune injection", "dividend"};
	return to_underlying(action) < NAMES.size() ? NAMES[to_underlying(action)] : "invalid";
}

/**
 * Describe the stock of a company in one line, for debug output.
 * @param company The company; must be registered.
 * @return Listing, prices, sentiment, valuation, the share registry and the retained earnings.
 */
static std::string DescribeStock(CompanyID company)
{
	const StockIssuer &issuer = _stock_market.Get(company);
	const StockQuoteInfo quote = GetStockQuote(company);
	return fmt::format("company {} {}, price {}, fair value {}, sentiment {} (news {}), P/E {}, shares founder/public/companies {}/{}/{} of {}, retained earnings {}, fortune {}, net worth {}",
			company, issuer.listed ? "listed" : "unlisted", FormatLogPrice(quote.price), FormatLogPrice(issuer.valuation.fair_value),
			FormatLogPercent(issuer.GetSentiment()), FormatLogPercent(issuer.sentiment.news), FormatLogMultiple(quote.price_earnings),
			issuer.founder_shares.base(), issuer.public_shares.base(), issuer.GetSharesHeldByCompanies().base(), issuer.total_shares.base(),
			FormatLogMoney(issuer.retained_earnings), issuer.fortune, _stock_market.GetFounderNetWorth(company));
}

/**
 * Describe every saved field of a company's stock in one line, to compare the state before saving
 * and after loading, and between the server and the clients of a network game.
 * @param company The company; must be registered.
 * @return The description.
 */
static std::string DumpStock(CompanyID company)
{
	const StockIssuer &issuer = _stock_market.Get(company);
	std::string holdings;
	for (CompanyID holder = CompanyID::Begin(); holder < MAX_COMPANIES; ++holder) {
		if (issuer.holdings[holder] != 0) holdings += fmt::format(" {}:{}", holder, issuer.holdings[holder].base());
		if (issuer.traded_this_month[holder] != 0) holdings += fmt::format(" month {}:{}", holder, issuer.traded_this_month[holder].base());
		if (issuer.pressure[holder] != 0) holdings += fmt::format(" impact {}:{}", holder, issuer.pressure[holder].base());
	}
	int64_t daily_sum = 0;
	for (SharePrice price : issuer.daily_closes) daily_sum += price.base();
	int64_t monthly_sum = 0;
	for (SharePrice price : issuer.monthly_closes) monthly_sum += price.base();
	Money exchange = 0;
	for (Money amount : issuer.profit_adjustments) exchange += amount;
	std::string news;
	for (const SentimentNews &item : issuer.sentiment.recent) news += fmt::format(" {}:{}:{}:{}", to_underlying(item.kind), item.impact.base(), item.age_months, item.other);
	const Valuation &v = issuer.valuation;
	const DividendRecord &d = issuer.dividend_record;
	const MarketSentiment &m = issuer.sentiment;
	return fmt::format("company {} listed {} shares {}/{}/{} holdings[{} ] sentiment {}/{}/{}[{} ] close {} valuation {}/{}/{}/{}/{} dividend {} record {}/{}/{} retained {} issued {}/{} months {}/{} exchange {} fortune {} history {}:{} {}:{} bid {}/{}",
			company, issuer.listed, issuer.total_shares.base(), issuer.founder_shares.base(), issuer.public_shares.base(), holdings,
			m.mood.base(), m.news.base(), m.month_ago.base(), news, issuer.previous_close.base(),
			v.book_value, v.annual_earnings, v.multiple.base(), v.fair_equity, v.fair_value.base(),
			issuer.dividend_per_share.base(), d.streak, d.payout.base(), d.last_paid.base(), issuer.retained_earnings,
			issuer.issued_this_year.base(), issuer.issue_allowance_base.base(), issuer.months_since_issue, issuer.months_since_buyback, exchange, issuer.fortune,
			issuer.daily_closes.size(), daily_sum, issuer.monthly_closes.size(), monthly_sum, issuer.bid_price.base(), issuer.bid_weight.base());
}

/**
 * Describe the whole state of the stock exchange, one line per company and one per retired founder,
 * for the comparisons of the determinism and multiplayer checks.
 * @param lines The lines to append to.
 */
static void DumpStockMarket(std::vector<std::string> &lines)
{
	for (const Company *c : Company::Iterate()) {
		if (_stock_market.HasCompany(c->index)) lines.push_back(fmt::format("Stock loaded: {}", DumpStock(c->index)));
	}
	for (const RetiredFounder &founder : _stock_market.retired_founders) {
		lines.push_back(fmt::format("Stock loaded: retired founder of company {} ({}), colour {}, net worth {}, {} in {}", founder.company,
				founder.president_name.empty() ? "generated name" : founder.president_name, founder.colour, founder.net_worth, to_underlying(founder.exit), founder.year));
	}
}

/**
 * Report a broken invariant of the market; only a bug or a damaged savegame causes one.
 * @param when What just happened, for the message.
 */
static void CheckStockConsistency(std::string_view when)
{
	const std::optional<std::string> problem = _stock_market.FindInconsistency();
	if (problem.has_value()) Debug(corporate, 0, "Stock: inconsistent market {}: {}", when, *problem);
}

/* Settlements. */

/**
 * Book the company cash flows of a settlement through the ledger. The flows of the founders were
 * applied by the model; those of the public and the fees leave the game economy.
 * @param settlement The settlement.
 */
static void BookStockCashFlows(const StockSettlement &settlement)
{
	for (const StockCashFlow &flow : settlement.flows) {
		if (flow.party == StockParty::Company) BookCorporateCashFlow(flow.company, flow.category, flow.amount);
	}
}

/**
 * Value again every company whose cash a settlement changed.
 * @param settlement The settlement.
 */
static void RevalueStockParties(const StockSettlement &settlement)
{
	CompanyMask parties{};
	for (const StockCashFlow &flow : settlement.flows) {
		if (flow.party == StockParty::Company) parties.Set(flow.company);
	}
	for (const Company *c : Company::Iterate()) {
		if (parties.Test(c->index)) RevalueCompany(c->index);
	}
}

/**
 * Tell the stock exchange's windows that prices, holdings or valuations changed. The windows
 * re-query in GUI scope; nothing polls. Called once per daily price step and after every change.
 * @param data What changed (#CorporateInvalidation): CI_DAY for a daily price step, so that an order
 *             dialog keeps a preview that walks the vehicles until something really changes.
 */
static void InvalidateStockWindows(int data = CI_CHANGED)
{
	InvalidateWindowClassesData(WC_STOCK_EXCHANGE, data);
	InvalidateWindowClassesData(WC_COMPANY_SHARES, data);
	InvalidateWindowClassesData(WC_CORPORATE_ORDER, data);
	InvalidateWindowClassesData(WC_FOUNDERS_LEAGUE, data);
	InvalidateWindowClassesData(WC_TAKEOVERS, data);
}

/**
 * Log the threshold crossings of a settlement and report the stakes the newspaper should report (stock_news.cpp).
 * @param settlement The settlement.
 */
static void AnnounceStakeChanges(const StockSettlement &settlement)
{
	for (const StakeChange &change : settlement.stake_changes) {
		Debug(corporate, 1, "Stock: stake of company {} in company {}: {} -> {}", change.holder, change.issuer, GetStakeLevelName(change.before), GetStakeLevelName(change.after));
	}
	AnnounceStockStakes();
}

/**
 * Apply a settlement of an action: book the cash flows, value the companies involved again, report the stakes and update the windows.
 * @param settlement The settlement.
 */
static void ApplyStockSettlement(const StockSettlement &settlement)
{
	BookStockCashFlows(settlement);
	RevalueStockParties(settlement);
	AnnounceStakeChanges(settlement);
	InvalidateStockWindows();
}

/**
 * Apply a settlement another system made on the stock exchange's model (an insolvency court issuing
 * shares to creditors, paying a liquidation's residual to the shareholders, taking dividends back from
 * a founder): book the companies' cash flows, value them again, report the stakes, update the windows
 * and check the market.
 * @param settlement The settlement; the model applied its own part (shares, fortunes) already.
 */
void ApplyCourtStockSettlement(const StockSettlement &settlement)
{
	ApplyStockSettlement(settlement);
	CheckStockConsistency("after a court order");
}

/**
 * Value a company again at once, after a court changed its shares or its debts outside the
 * exchange's own actions (a restructuring's new shares, a settlement of its claims): its price and its
 * founder's net worth follow the new share count now, not at the next monthly valuation.
 * @param company The company.
 */
void RevalueStockCompanyNow(CompanyID company)
{
	if (!Company::IsValidID(company)) return;
	RevalueCompany(company);
	InvalidateStockWindows();
}

/**
 * Describe a company's founder for the list of retired founders.
 * @param company The company; must exist.
 * @param exit How the company ends.
 * @return The founder's identity; the model fills in the net worth.
 */
static RetiredFounder DescribeFounder(CompanyID company, FounderExit exit)
{
	const Company *c = Company::Get(company);
	RetiredFounder founder;
	founder.company = company;
	founder.company_name = c->name;
	founder.company_name_1 = c->name_1;
	founder.company_name_2 = c->name_2;
	founder.president_name = c->president_name;
	founder.president_name_1 = c->president_name_1;
	founder.president_name_2 = c->president_name_2;
	founder.colour = c->colour;
	founder.year = TimerGameCalendar::year;
	founder.exit = exit;
	return founder;
}

/* Execution of the commands. */

/**
 * Execute a capital action of a company; the command has checked it.
 * @param company The acting company.
 * @param action The action.
 * @param amount Its amount.
 */
void ExecuteStockCapitalAction(CompanyID company, StockCapitalAction action, int64_t amount)
{
	const StockCapitalRequest request = MakeStockCapitalRequest(company, action, amount, StockQueryBasis::Now);
	const StockQuote quote = _stock_market.QuoteCapitalAction(request);
	ApplyStockSettlement(_stock_market.ExecuteCapitalAction(request));

	Debug(corporate, 1, "Stock: company {} {} {}: price {}, {} shares, value {}, fee {}, company cash {}", company, GetCapitalActionName(action), amount,
			FormatLogPrice(quote.price), quote.shares.base(), quote.value, quote.fee, quote.cash);
	if (action == StockCapitalAction::Ipo) AnnounceStockListing(company, quote.shares, quote.value);
	CheckStockConsistency("after a capital action");
}

/**
 * Execute a trade; the command has checked it.
 * @param trader The trading company.
 * @param action Buy or sell.
 * @param issuer The company whose shares are traded.
 * @param shares Number of shares.
 */
void ExecuteStockTrade(CompanyID trader, StockTradeAction action, CompanyID issuer, ShareCount shares)
{
	const StockTradeRequest request = MakeStockTradeRequest(trader, action, issuer, shares);
	const StockQuote quote = _stock_market.QuoteTrade(request);
	ApplyStockSettlement(_stock_market.ExecuteTrade(request));

	Debug(corporate, 1, "Stock: company {} {} {} shares of company {} at {} (its next trade from {}), value {}, fee {}", trader, action == StockTradeAction::Buy ? "buys" : "sells",
			shares.base(), issuer, FormatLogPrice(quote.price), FormatLogPrice(quote.price_after), quote.value, quote.fee);
	CheckStockConsistency("after a trade");
}

/**
 * Quote the sale of shares the insolvency rules order to pay overdue debts (SellHoldingsBeforeDefault()):
 * an ordinary sale to the public float at the settled price with the seller's price impact and the
 * broker fee, but not limited by the monthly volume.
 * @param seller The company selling.
 * @param issuer The company whose shares are sold.
 * @param shares The number of shares.
 * @return The quote; StockQuote::cash is what the sale brings.
 */
StockQuote QuoteForcedStockSale(CompanyID seller, CompanyID issuer, ShareCount shares)
{
	if (CheckStockActor(seller) != StockRefusal::None) return StockQuote::Refused(StockRefusal::ExchangeDisabled);
	StockTradeRequest request = MakeStockTradeRequest(seller, StockTradeAction::Sell, issuer, shares);
	request.forced = true;
	return _stock_market.QuoteTrade(request);
}

/**
 * Execute a sale the insolvency rules order; the caller checked it with QuoteForcedStockSale().
 * @param seller The company selling.
 * @param issuer The company whose shares are sold.
 * @param shares The number of shares.
 */
void ExecuteForcedStockSale(CompanyID seller, CompanyID issuer, ShareCount shares)
{
	StockTradeRequest request = MakeStockTradeRequest(seller, StockTradeAction::Sell, issuer, shares);
	request.forced = true;
	const StockQuote quote = _stock_market.QuoteTrade(request);
	if (!quote.IsAllowed()) return;
	ApplyStockSettlement(_stock_market.ExecuteTrade(request));
	Debug(corporate, 1, "Stock: company {} sells {} shares of company {} at {} to pay its creditors, value {}, fee {}", seller, shares.base(), issuer, FormatLogPrice(quote.price), quote.value, quote.fee);
	CheckStockConsistency("after a forced sale");
}

/**
 * Absorb a target into the acquirer once the shareholders are bought out: the acquirer takes over
 * the target's cash (which may be negative) and all its debts (upstream's loan and the other banks'
 * facilities), then upstream's acquisition moves everything else and deletes the target.
 * @param acquirer The acquirer.
 * @param target The target.
 */
static void AbsorbCompany(CompanyID acquirer, CompanyID target)
{
	Company *t = Company::Get(target);
	Company *a = Company::Get(acquirer);

	const Money cash = t->money;
	BookCorporateCashFlow(target, LedgerCategory::Mergers, -cash);
	BookCorporateCashFlow(acquirer, LedgerCategory::Mergers, cash);
	/* Debt changes hands; no money moves. Both loans are multiples of LOAN_INTERVAL, so their sum is too. */
	a->current_loan += t->current_loan;
	t->current_loan = 0;
	TransferCompanyDebts(target, acquirer);

	/* Upstream's acquisition works on behalf of the current company. */
	AutoRestoreBackup cur_company(_current_company, acquirer);
	DoAcquireCompany(t, true);
}

/** Whether a takeover moved the local player to the spectators since the end of the last game loop (see SyncCurrentCompanyAfterTakeover()). */
static bool _local_player_bought_out = false;

/**
 * Whether the founder the local single player played was bought out, so that the player watches as a
 * spectator. Saved (as IsLocalPlayerRetiredSpectator() at the time of saving), so that loading the
 * game keeps the player a spectator instead of founding a new company for them. Display state of
 * the local player: nothing in the simulation depends on it.
 */
static bool _local_founder_retired = false;

/**
 * Check whether the local single player's founder was bought out in this game (or in the game this
 * one was loaded from), so the player watches as a spectator.
 * @return True after such a takeover; a savegame records it only while the player is still a spectator.
 */
bool IsLocalFounderRetired()
{
	return _local_founder_retired;
}

/**
 * Remember whether the local single player's founder was bought out: set by a takeover and by
 * loading a savegame that says so; cleared before every new game and load.
 * @param retired Whether the player is a retired founder.
 */
void SetLocalFounderRetired(bool retired)
{
	_local_founder_retired = retired;
}

/**
 * Check whether the local player is a single player whose company was taken over and who watches the
 * game as a spectator: what the savegame records, so that loading it keeps the player a spectator.
 * @return True in single player, after a takeover, while the player is a spectator.
 */
bool IsLocalPlayerRetiredSpectator()
{
	return !_networking && _local_founder_retired && _local_company == COMPANY_SPECTATOR;
}

/**
 * Make the local player a spectator before upstream's acquisition absorbs their company. In a
 * network game upstream does this itself (NetworkClientsToSpectators(), called from
 * ChangeOwnershipOfCompanyItems()); in single player upstream would instead switch the player into
 * another company, as if they had cheated their way into it.
 */
void MoveLocalPlayerToSpectators()
{
	_local_player_bought_out = true;
	if (_networking) return;
	_local_founder_retired = true;
	/* SetLocalCompany() expects the current company to be the local company. */
	Backup<CompanyID> cur_company(_current_company, _local_company);
	SetLocalCompany(COMPANY_SPECTATOR);
	cur_company.Restore();
}

/**
 * Re-synchronise the current company with the local company at the end of the game loop, after a
 * takeover of the local player's company. A takeover executed inside the game loop (by a finance
 * director, or by a console script scheduled for the next month) changes the local company there,
 * but the game loop restores the current company it started with, the company that is gone.
 * Upstream's network command queue resets the current company in the same way after commands that
 * may change the local company.
 */
void SyncCurrentCompanyAfterTakeover()
{
	if (!_local_player_bought_out) return;
	_local_player_bought_out = false;
	_current_company = _local_company;
}

/**
 * Tell the local player that their company was taken over, by whom and what it paid them.
 * @param acquirer The company that took it over.
 * @param payout What the founder's shares were bought out for, paid into the fortune.
 * @param net_worth The founder's final net worth: the whole fortune.
 */
static void AnnounceLocalPlayerBoughtOut(CompanyID acquirer, Money payout, Money net_worth)
{
	Debug(corporate, 1, "Stock: the local player's company was taken over by company {}; the founder was paid {} and retires with {}, the player is a spectator now", acquirer, payout, net_worth);
	AnnounceLocalCompanyTakenOver(acquirer, payout, net_worth);
}

/**
 * Execute a merger; the command has checked it. When the target is the local player's company,
 * the player becomes a spectator and is told what happened; their founder retires with the payout.
 * @param acquirer The controlling shareholder.
 * @param target The company to absorb.
 */
void ExecuteStockMerger(CompanyID acquirer, CompanyID target)
{
	const StockMergerRequest request = MakeStockMergerRequest(acquirer, target, StockQueryBasis::Now);
	const StockQuote quote = _stock_market.QuoteMerger(request);
	const Money fortune_before = _stock_market.Get(target).fortune;
	/* The merger is one transaction: the target's own cash passes first and pays its part of the buy-out and the banks' repayment, so the acquirer's cash never dips below zero on the way (AbsorbCompany() moves the rest: escrow, or an overdraft). */
	const Money target_cash = StockMarket::GetMergerTargetCashUsed(request, quote);
	BookCorporateCashFlow(target, LedgerCategory::Mergers, -target_cash);
	BookCorporateCashFlow(acquirer, LedgerCategory::Mergers, target_cash);
	/* The target's shares the acquirer pledged to banks end first: the merger cancels them. */
	SettleMergerPledges(acquirer, target);
	const StockSettlement settlement = _stock_market.ExecuteMerger(request, DescribeFounder(target, FounderExit::Merger));
	BookStockCashFlows(settlement);
	Debug(corporate, 1, "Stock: company {} merges company {}: {} shares bought out at {}, paid {}", acquirer, target, quote.shares.base(), FormatLogPrice(quote.price), quote.value);
	/* Pledged shares of the target were bought out too: their proceeds pay the debts they secured. */
	SettleBoughtOutPledges(target, quote.price);

	Money founder_payout = 0;
	for (const StockCashFlow &flow : settlement.flows) {
		if (flow.party == StockParty::Founder && flow.company == target) founder_payout += flow.amount;
	}
	const bool local_player = target == _local_company;
	if (local_player) MoveLocalPlayerToSpectators();

	AbsorbCompany(acquirer, target);

	RevalueStockParties(settlement);
	AnnounceStakeChanges(settlement);
	InvalidateStockWindows();
	if (local_player) AnnounceLocalPlayerBoughtOut(acquirer, founder_payout, fortune_before + founder_payout);
	CheckStockConsistency("after a merger");
}

/**
 * Charge a cost the ledger books as capital but that is a real loss to a company's retained earnings:
 * bond underwriting fees and early-redemption premiums, a tender offer's advisers' fees and the cost of
 * a failed bid. Upstream's quarterly profit never sees them (they are capital flows, kept out of the
 * earnings a valuation capitalises), so without this they could be paid out as dividends (M2 review).
 * @param company The company that paid.
 * @param loss The amount lost; nothing happens for zero or less, or for a company the exchange does not know.
 */
void ChargeStockRetainedEarnings(CompanyID company, Money loss)
{
	if (loss <= 0 || !_stock_market.HasCompany(company)) return;
	_stock_market.ChargeRetainedEarnings(company, loss);
}

/**
 * Move shares from one holder to another, or to the public, outside the market: a seized pledge sold
 * by auction or kept by its lender (the debt market settles the money). The stake changes are logged
 * and announced, the holders valued again.
 * @param issuer The company whose shares move.
 * @param from The holder giving them up.
 * @param to The company receiving them, or CompanyID::Invalid() for the public.
 * @param shares The number of shares.
 */
void TransferStockShares(CompanyID issuer, CompanyID from, CompanyID to, ShareCount shares)
{
	if (!_stock_market.HasCompany(issuer) || shares <= 0) return;
	const StockSettlement settlement = _stock_market.TransferShares(issuer, from, to, shares);
	Debug(corporate, 1, "Stock: {} shares of company {} pass from company {} to {} outside the market", shares.base(), issuer, from,
			to == CompanyID::Invalid() ? std::string{"the public"} : fmt::format("company {}", to));
	for (const CompanyID company : {from, to}) {
		if (Company::IsValidID(company)) RevalueCompany(company);
	}
	AnnounceStakeChanges(settlement);
	InvalidateStockWindows();
	CheckStockConsistency("after a transfer of shares");
}

/* Lifecycle. */

/** Drop the market before a new game or a savegame load. */
static void ResetStockMarket()
{
	_stock_market.Clear();
	_display_vehicle_values = {};
	_local_founder_retired = false;
	ResetStockNews();
}

/**
 * Register a new company: unlisted, founder shares only.
 * @param company The new company.
 */
static void AddStockCompany(CompanyID company)
{
	_stock_market.AddCompany(company);
	RevalueCompany(company);
	ForgetStockNewsOfCompany(company);
	InvalidateStockWindows();
}

/**
 * A company is being bought through upstream's acquisition. Unless the exchange's own merger settled
 * it already, this is a bankruptcy sale: its shares are written off and its holdings go to the buyer.
 * @param absorbed The company bought.
 * @param acquirer The buyer.
 */
static void SettleStockAcquisition(CompanyID absorbed, CompanyID acquirer)
{
	if (!_stock_market.HasCompany(absorbed) || !_stock_market.HasCompany(acquirer)) return;
	const StockSettlement settlement = _stock_market.SettleAcquisition(absorbed, acquirer, DescribeFounder(absorbed, FounderExit::Acquisition));
	Debug(corporate, 1, "Stock: company {} bought by company {} outside the exchange; its shares are written off", absorbed, acquirer);
	AnnounceStakeChanges(settlement);
	InvalidateStockWindows();
	CheckStockConsistency("after an acquisition");
}

/**
 * A company is being deleted. Unless a merger or acquisition settled it already, its founder
 * retires with the fortune and its shares are written off.
 * @param company The company.
 */
static void RemoveStockCompany(CompanyID company)
{
	if (!_stock_market.HasCompany(company)) return;
	/* The company is being destroyed, but its names and bankruptcy state are still intact. */
	const FounderExit exit = Company::Get(company)->months_of_bankruptcy > 0 ? FounderExit::Bankruptcy : FounderExit::Closure;
	const Money fortune = _stock_market.Get(company).fortune;
	_stock_market.RemoveCompany(company, DescribeFounder(company, exit));
	Debug(corporate, 1, "Stock: company {} closed ({}); its founder retires with {}", company, exit == FounderExit::Bankruptcy ? "bankruptcy" : "closure", fortune);
	ForgetStockNewsOfCompany(company);
	InvalidateStockWindows();
	CheckStockConsistency("after a company was removed");
}

/**
 * Estimate the retained earnings of a company from a savegame that did not track them: every
 * complete quarter's profit upstream still keeps (up to six years), less every dividend the
 * corporate ledger recorded (its three years). For a company younger than six years that is its
 * whole history since it was founded, exactly what the exchange tracks from now on (dividends
 * existed only in fork savegames, whose ledger covers the years dividends were paid in at least as
 * long as the exchange has existed in them). An older company counts only its last six years of
 * profits: less than it earned, never more, so no savegame lets a company pay out more than it
 * earned. Computed from saved state only, so every client of a network game derives the same.
 * @param c The company.
 * @return The retained earnings.
 */
static Money EstimateRetainedEarnings(const Company *c)
{
	Money retained = 0;
	const size_t known = std::min<size_t>(c->num_valid_stat_ent, MAX_HISTORY_QUARTERS);
	for (size_t quarter = 0; quarter < known; quarter++) retained += c->old_economy[quarter].income + c->old_economy[quarter].expenses;
	for (const LedgerYear &year : GetCompanyLedger(c->index).years) retained += year.amounts[to_underlying(LedgerCategory::DividendsPaid)];
	return retained;
}

/**
 * Bring the stock data of a savegame from before #CSV_MARKET_SENTIMENT up to date: retained
 * earnings estimated (EstimateRetainedEarnings()), and the payout ratio of a dividend record taken
 * from the dividend declared now and the earnings of the last valuation. The market sentiment
 * starts neutral: the old price's gap to the fair value came from the daily convergence this
 * version removed, not from an opinion of the market.
 * @param company The company; must exist and be registered.
 */
static void MigrateStockData(CompanyID company)
{
	_stock_market.SetRetainedEarnings(company, EstimateRetainedEarnings(Company::Get(company)));
	StockIssuer &issuer = _stock_market.issuers.Get(company);
	if (issuer.dividend_record.streak > 0) {
		issuer.dividend_record.streak = std::min(issuer.dividend_record.streak, STOCK_DIVIDEND_RECORD_FULL_QUARTERS);
		issuer.dividend_record.payout = GetDividendPayoutRatio(issuer.dividend_per_share, issuer.total_shares, issuer.valuation.annual_earnings);
	}
}

/** Give every company the stock data the savegame did not contain, and check what it did contain. */
static void AfterLoadStockMarket()
{
	std::vector<CompanyID> missing;
	for (const Company *c : Company::Iterate()) {
		if (!_stock_market.HasCompany(c->index)) missing.push_back(c->index);
	}
	const auto result = _stock_market.issuers.Reconcile([](CompanyID company) { return Company::IsValidID(company); });
	/* Only new entries are valued: a complete savegame must load unchanged, or a joining client would desync. */
	for (CompanyID company : missing) RevalueCompany(company);
	if (!missing.empty()) Debug(corporate, 1, "Stock: {} companies without stock data start unlisted, with founder shares only", missing.size());
	if (result.dropped != 0) Debug(corporate, 0, "Stock: dropped the stock data of {} companies that do not exist", result.dropped);

	if (IsCorporateSaveVersionBefore(CSV_MARKET_SENTIMENT)) {
		for (const Company *c : Company::Iterate()) MigrateStockData(c->index);
		Debug(corporate, 1, "Stock: retained earnings estimated from the recorded profits and dividends, market sentiment neutral");
	}
	/* Display data only: the windows' quotes start from the vehicles as they are now. */
	_display_vehicle_values = GatherAllVehicleValues();

	const uint repaired = _stock_market.RepairOrphanedHoldings();
	if (repaired != 0) Debug(corporate, 0, "Stock: moved {} holdings of companies that do not exist to the public", repaired);
	CheckStockConsistency("after load");

	if (_local_founder_retired) Debug(corporate, 1, "Stock: the local player's company was taken over before the game was saved; the player stays a spectator");
	if (_debug_corporate_level >= 2) {
		std::vector<std::string> lines;
		DumpStockMarket(lines);
		for (const std::string &line : lines) Debug(corporate, 2, "{}", line);
	}
	SeedStockNews();
}

/* Periodic work. */

/** Economy months per quarter, as upstream's timer manager counts them: quarters start in months 0, 3, 6 and 9. */
static constexpr int ECONOMY_MONTHS_PER_QUARTER = 3;

/**
 * Check whether the current economy month starts a quarter, on whose first day the quarterly work
 * runs after the monthly work.
 * @return True in months 0, 3, 6 and 9.
 */
static bool IsFirstMonthOfQuarter()
{
	return TimerGameEconomy::month % ECONOMY_MONTHS_PER_QUARTER == 0;
}

/** Daily: the market's mood moves with climate-dependent noise; prices follow their fair values at once. */
static void StockEconomyDay()
{
	if (!IsStockExchangeEnabled()) return;
	const BasisPoints amplitude = GetDailyNoiseAmplitude(GetClimatePhase());
	for (const Company *c : Company::Iterate()) {
		if (!_stock_market.HasCompany(c->index) || !_stock_market.Get(c->index).listed) continue;
		_stock_market.AdvanceDay(c->index, DrawDailyNoise(Random(), amplitude));
	}
	InvalidateStockWindows(CI_DAY);
}

/**
 * Add the quarter upstream just closed to every company's retained earnings. Upstream's monthly
 * CompaniesGenStatistics() has moved the quarter into old_economy[0] earlier on this day.
 */
static void RetainQuarterProfits()
{
	for (const Company *c : Company::Iterate()) {
		if (_stock_market.HasCompany(c->index)) _stock_market.RetainQuarterProfit(c->index, c->old_economy[0].income + c->old_economy[0].expenses);
	}
}

/**
 * Monthly: on the first day of a quarter start a new quarter of profit adjustments and retain the
 * quarter's profits, record the monthly closes, renew every trader's monthly volume, let the
 * sentiment fade and value every company (on quarter days the quarterly work does, after the
 * dividends). Runs before the finance directors, which therefore trade with the whole volume of
 * the new month.
 *
 * The quarter of profit adjustments starts here, not in the quarterly work: upstream's monthly
 * CompaniesGenStatistics() has just closed the quarter's accounts, and every flow from now on (the
 * directors' trades and fees, then the dividends) lands in the new quarter of upstream's accounts,
 * so its adjustment must land in the new quarter too.
 */
static void StockEconomyMonth()
{
	if (IsFirstMonthOfQuarter()) {
		_stock_market.ShiftQuarter();
		RetainQuarterProfits();
	}
	_stock_market.AdvanceMonth();
	if (!IsFirstMonthOfQuarter()) RevalueAllCompanies(GatherAllCompanyFundamentals());
	AdviseStockListing();
	InvalidateStockWindows();
}

/**
 * Pay every company's dividend, in company order; each payer's cash and retained earnings are checked
 * when its turn comes. The dividend on seized shares goes to the creditor that seized them, and the
 * founder's part is remembered for a court's claw-back (insolvency_func.h).
 */
static void PayAllDividends()
{
	for (const Company *c : Company::Iterate()) {
		if (!_stock_market.HasCompany(c->index)) continue;
		const bool court_order = GetCompanyCourtRestriction(c->index) != CourtRestriction::None;
		const DividendResult result = _stock_market.PayDividend(c->index, GetAvailableMoney(c->index), IsCompanyInArrears(c->index), court_order);
		if (!result.declared) continue;
		BookStockCashFlows(result.settlement);
		const SharePrice dividend = _stock_market.Get(c->index).dividend_per_share;
		const std::string_view why = result.paid ? "" : (!result.covered_by_profits ? " (not covered by its retained earnings)" : (result.in_arrears ? " (in arrears with a bank)" : (result.court_order ? " (court order)" : " (not enough cash)")));
		Debug(corporate, result.paid ? 2 : 1, "Stock: company {} {} a dividend of {} per share, {} in total{}", c->index, result.paid ? "pays" : "misses", FormatLogPrice(dividend), result.total, why);
		if (!result.paid) AdviseMissedDividend(c->index, result.total, dividend, result.covered_by_profits, result.in_arrears || result.court_order);
		if (!result.paid) continue;
		PayDividendsOnSeizedShares(c->index, dividend);
		RecordFounderDividend(c->index, result.founder);
	}
}

/** Quarterly: pay dividends, value every company on the new results and let the market react to them. (The new quarter of profit adjustments started with the month.) */
static void StockEconomyQuarter()
{
	if (IsStockExchangeEnabled()) PayAllDividends();
	const auto fundamentals = GatherAllCompanyFundamentals();
	RevalueAllCompanies(fundamentals);
	InvalidateStockWindows();
	if (!IsStockExchangeEnabled()) return;
	for (const Company *c : Company::Iterate()) {
		if (_stock_market.HasCompany(c->index)) _stock_market.ReactToResults(c->index, fundamentals[c->index]);
	}
	AdviseStockListing();
	CheckStockConsistency("after the quarter");
}

/** Yearly: renew the issue allowances and log every company. */
static void StockEconomyYear()
{
	_stock_market.StartYear();
	for (const Company *c : Company::Iterate()) {
		if (_stock_market.HasCompany(c->index)) Debug(corporate, 1, "Stock {}: {}", TimerGameEconomy::year, DescribeStock(c->index));
	}
	InvalidateStockWindows();
}

extern const CorporateSubsystem _stock_subsystem{
	.name = "stock",
	.reset = ResetStockMarket,
	.company_created = AddStockCompany,
	.company_merged = SettleStockAcquisition,
	.company_removed = RemoveStockCompany,
	.after_load = AfterLoadStockMarket,
	.economy_day = StockEconomyDay,
	.economy_month = StockEconomyMonth,
	.economy_quarter = StockEconomyQuarter,
	.economy_year = StockEconomyYear,
	.dump = DumpStockMarket,
};
