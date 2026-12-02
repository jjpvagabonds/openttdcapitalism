/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file finance_director.cpp The shell around the finance directors: personalities, the monthly
 * review of every AI company, the execution of the decided actions and the diagnostics.
 *
 * The review builds a #DirectorSnapshot from the stock exchange's queries and the company's
 * accounts, lets DecideDirectorActions() decide with the exchange's own quotes and previews
 * (#GameDirectorExchange), and executes each action as an ordinary command
 * of the company: Command<>::Do() under a backup of #_current_company, the way upstream's game loop
 * acts for other companies (autoreplace in CallVehicleTicks(), towns building roads). It runs on
 * every client in the same game-loop tick on the same game state, decides on game state only and
 * draws from the game's random generator, so every client executes the same commands; nothing goes
 * over the network.
 */

#include "../stdafx.h"
#include "bank_func.h"
#include "climate_func.h"
#include "corporate_save_version.h"
#include "corporate_text.h"
#include "debt_cmd.h"
#include "debt_func.h"
#include "finance_director_base.h"
#include "finance_director_calc.h"
#include "finance_director_func.h"
#include "finance_director_log.h"
#include "insolvency_cmd.h"
#include "insolvency_func.h"
#include "stock_calc.h"
#include "stock_cmd.h"
#include "stock_func.h"
#include "tender_cmd.h"
#include "tender_func.h"

#include "../ai/ai_info.hpp"
#include "../command_func.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../core/backup_type.hpp"
#include "../core/random_func.hpp"
#include "../debug.h"
#include "../settings_type.h"
#include "../timer/timer_game_economy.h"

#include "../safeguards.h"

CompanyStateTable<DirectorState> _director_states;

/**
 * Check whether the finance directors run: the corporate layer, the stock exchange and the
 * directors' own setting are all on.
 * @return True when AI companies have finance directors.
 */
bool IsFinanceDirectorEnabled()
{
	return _settings_game.corporate.enabled && _settings_game.corporate.finance_director && IsStockExchangeEnabled();
}

/**
 * Get how readily the finance directors raid.
 * @return The setting corporate.ai_finance_aggression.
 */
DirectorAggression GetFinanceDirectorAggression()
{
	const uint8_t value = _settings_game.corporate.ai_finance_aggression;
	return value < DIRECTOR_AGGRESSION_COUNT ? static_cast<DirectorAggression>(value) : DirectorAggression::Normal;
}

/**
 * Get the personality of a company's finance director.
 * @param company The company.
 * @return The personality; std::nullopt for an unknown company.
 */
std::optional<DirectorPersonality> GetFinanceDirectorPersonality(CompanyID company)
{
	if (!_director_states.Has(company)) return std::nullopt;
	return _director_states.Get(company).personality;
}

/**
 * Get the name of a personality, for the log and the console.
 * @param personality The personality.
 * @return Its name.
 */
std::string_view GetDirectorPersonalityName(DirectorPersonality personality)
{
	return GetDirectorProfile(personality).name;
}

/* The snapshot. */

/**
 * Get a company's operating costs per quarter, averaged over the last year.
 * @param c The company.
 * @return The costs; positive. The current quarter so far for a company without complete quarters.
 */
static Money GetQuarterlyOperatingCosts(const Company *c)
{
	const size_t quarters = std::min<size_t>(c->num_valid_stat_ent, DIRECTOR_COST_AVERAGE_QUARTERS);
	if (quarters == 0) return std::max<Money>(-c->cur_economy.expenses, 0);
	Money costs = 0;
	for (size_t quarter = 0; quarter < quarters; quarter++) costs -= c->old_economy[quarter].expenses;
	return std::max<Money>(MulDivSaturating(static_cast<int64_t>(costs), 1, static_cast<int64_t>(quarters), Rounding::Up), 0);
}

/**
 * Get the largest amount of a range, as a count the director may use.
 * @param range The range.
 * @return Its maximum; 0 when empty.
 */
static int64_t GetRangeMax(const StockRange &range)
{
	return range.IsEmpty() ? 0 : range.max;
}

/**
 * Describe a director's own company from its accounts and the exchange's queries.
 * @param c The company.
 * @param capital The exchange's quotes of the company's capital actions.
 * @return What its director sees of it.
 */
static DirectorOwnCompany GatherOwnCompany(const Company *c, const StockCapitalQuotes &capital)
{
	const CompanyID id = c->index;
	const StockQuoteInfo quote = GetStockQuote(id);
	const StockShareholders holders = GetStockShareholders(id);

	DirectorOwnCompany own;
	own.id = id;
	own.cash = c->money;
	own.loan = GetCompanyTotalDebt(id);
	own.max_loan = c->GetMaxLoan();
	own.arrears = GetCompanyArrears(id);
	own.quarterly_costs = GetQuarterlyOperatingCosts(c);
	own.quarters = c->num_valid_stat_ent;
	own.annual_earnings = quote.annual_earnings;
	own.retained_earnings = quote.retained_earnings;
	own.listed = quote.listed;
	own.price = quote.price;
	own.fair_value = quote.fair_value;
	own.sentiment = quote.sentiment;
	own.total_shares = holders.total;
	own.founder_shares = holders.founder;
	own.public_float = holders.public_float;
	own.held_by = holders.companies;
	own.dividend_per_share = quote.dividend_per_share;
	own.fortune = GetFounderFortune(id);
	if (own.listed) {
		own.issue_range = capital.Range(StockCapitalAction::Issue);
		own.buyback_range = capital.Range(StockCapitalAction::Buyback);
	} else {
		own.ipo_range = capital.Range(StockCapitalAction::Ipo);
	}
	if (own.fortune > 0) own.injection_range = capital.Range(StockCapitalAction::InjectFortune);
	own.dividend_range = capital.Range(StockCapitalAction::SetDividend);
	return own;
}

/**
 * Describe another company as a director sees it.
 * @param self The director's company.
 * @param c The other company.
 * @return What the director sees of it.
 */
static DirectorRival GatherRival(CompanyID self, const Company *c)
{
	const CompanyID id = c->index;
	const StockQuoteInfo quote = GetStockQuote(id);
	const StockShareholders holders = GetStockShareholders(id);

	DirectorRival rival;
	rival.id = id;
	rival.human = !c->is_ai;
	rival.listed = quote.listed;
	rival.price = quote.price;
	rival.fair_value = quote.fair_value;
	rival.sentiment = quote.sentiment;
	rival.sentiment_change = quote.sentiment_change;
	rival.outlook = quote.outlook;
	rival.total_shares = holders.total;
	rival.founder_shares = holders.founder;
	rival.public_float = holders.public_float;
	rival.held = holders.companies[self.base()];
	rival.annual_earnings = quote.annual_earnings;
	rival.dividend_yield = quote.dividend_yield;
	rival.cash = c->money;
	rival.loan = GetCompanyTotalDebt(id);
	if (!rival.listed) return rival;

	rival.buy_max = GetRangeMax(GetStockTradeRange(self, StockTradeAction::Buy, id));
	if (rival.held > 0) rival.sell_max = GetRangeMax(GetStockTradeRange(self, StockTradeAction::Sell, id));
	const ShareCount toehold_missing = GetSharesForStake(rival.total_shares, DIRECTOR_TOEHOLD_STAKE) - rival.held;
	if (toehold_missing > 0) rival.toehold_cost = GetStockStakeCost(self, id, toehold_missing);
	/* A merger quote values the target from its vehicles: ask only when the director controls it. */
	if (GetStockStakeLevel(self, id) == StakeLevel::Control) {
		const StockQuote merger = QuoteStockMerger(self, id, StockQueryBasis::Now);
		rival.merger_allowed = merger.IsAllowed();
		rival.merger_cost = merger.value;
	}
	return rival;
}

/**
 * Check whether a company's board meets this month. Boards meet quarterly, each company in the
 * month its index gives, so that not every director lists or sets dividends in the same month.
 * @param company The company.
 * @return True in the company's board month.
 */
static bool IsBoardMonth(CompanyID company)
{
	return (TimerGameEconomy::month + company.base()) % DIRECTOR_BOARD_INTERVAL_MONTHS == 0;
}

/**
 * The exchange as a director of the game asks it: the stock exchange's own quotes and previews for
 * the director's company, in the tick of the review.
 */
class GameDirectorExchange : public DirectorExchange {
public:
	/**
	 * Prepare the quotes of a company; gathers its fundamentals once.
	 * @param company The director's company.
	 */
	explicit GameDirectorExchange(CompanyID company) : company(company), capital(company) {}

	StockQuote QuoteTrade(StockTradeAction action, CompanyID issuer, ShareCount shares) const override
	{
		return QuoteStockTrade(this->company, action, issuer, shares);
	}

	StockOrderPreview PreviewCapital(StockCapitalAction action, int64_t amount) const override
	{
		return this->capital.Preview(action, amount);
	}

	/**
	 * Get the quotes of the company's capital actions.
	 * @return The quotes.
	 */
	const StockCapitalQuotes &GetCapitalQuotes() const { return this->capital; }

private:
	CompanyID company; ///< The director's company.
	StockCapitalQuotes capital; ///< The exchange's quotes of its capital actions.
};

/**
 * Build everything a director decides on.
 * @param c The director's company.
 * @param state Its director.
 * @param exchange The exchange's quotes for the company.
 * @return The snapshot; draws one random number of the game.
 */
static DirectorSnapshot BuildSnapshot(const Company *c, const DirectorState &state, const GameDirectorExchange &exchange)
{
	DirectorSnapshot snapshot;
	snapshot.personality = state.personality;
	snapshot.aggression = GetFinanceDirectorAggression();
	snapshot.board_meeting = IsBoardMonth(c->index);
	snapshot.phase = GetClimatePhase();
	snapshot.market_multiple = GetMarketPriceEarningsMultiple();
	snapshot.own = GatherOwnCompany(c, exchange.GetCapitalQuotes());
	for (const Company *other : Company::Iterate()) {
		if (other->index != c->index) snapshot.rivals.push_back(GatherRival(c->index, other));
	}
	snapshot.memory = state.memory;
	snapshot.random = Random();
	return snapshot;
}

/* Execution. */

/**
 * Get the capital action of the exchange that executes a director's action on its own shares.
 * @param kind The director's action; one on the company's own shares.
 * @return The capital action.
 */
static StockCapitalAction GetCapitalAction(DirectorActionKind kind)
{
	switch (kind) {
		case DirectorActionKind::Ipo: return StockCapitalAction::Ipo;
		case DirectorActionKind::Issue: return StockCapitalAction::Issue;
		case DirectorActionKind::Buyback: return StockCapitalAction::Buyback;
		case DirectorActionKind::InjectFortune: return StockCapitalAction::InjectFortune;
		case DirectorActionKind::SetDividend: return StockCapitalAction::SetDividend;
		default: NOT_REACHED();
	}
}

/**
 * Ask the exchange whether it accepts an action now, as the command will.
 * @param company The director's company.
 * @param action The action.
 * @return The exchange's quote.
 */
static StockQuote QuoteDirectorAction(CompanyID company, const DirectorAction &action)
{
	switch (action.kind) {
		case DirectorActionKind::Buy: return QuoteStockTrade(company, StockTradeAction::Buy, action.other, ShareCount{action.amount});
		case DirectorActionKind::Sell: return QuoteStockTrade(company, StockTradeAction::Sell, action.other, ShareCount{action.amount});
		case DirectorActionKind::Merge: return QuoteStockMerger(company, action.other, StockQueryBasis::Now);
		default: return QuoteStockCapitalAction(company, GetCapitalAction(action.kind), action.amount, StockQueryBasis::Now);
	}
}

/**
 * Execute an action as a command of the company, as the game loop does for other actors.
 * @param company The director's company.
 * @param action The action.
 * @return The command's result.
 */
static CommandCost ExecuteDirectorAction(CompanyID company, const DirectorAction &action)
{
	AutoRestoreBackup cur_company(_current_company, company);
	const DoCommandFlags execute{DoCommandFlag::Execute};
	switch (action.kind) {
		case DirectorActionKind::Buy: return Command<CMD_STOCK_TRADE>::Do(execute, StockTradeAction::Buy, action.other, ShareCount{action.amount});
		case DirectorActionKind::Sell: return Command<CMD_STOCK_TRADE>::Do(execute, StockTradeAction::Sell, action.other, ShareCount{action.amount});
		case DirectorActionKind::Merge: return Command<CMD_STOCK_CONTROL>::Do(execute, StockControlAction::Merge, action.other);
		default: return Command<CMD_STOCK_CAPITAL>::Do(execute, GetCapitalAction(action.kind), action.amount);
	}
}

/**
 * Decline every loan offer and request addressed to the company: the director cannot evaluate a
 * loan yet (a later version answers them), and an answer is fairer to the proposer than letting the
 * offer lapse. Executed as the company's own command, in the order of the offers.
 * @param id The company.
 * @param personality The director's personality, for the log.
 */
static void DeclineLoanOffers(CompanyID id, std::string_view personality)
{
	for (const LoanOfferInfo &offer : GetLoanOffers(id)) {
		if (offer.to != id) continue;
		Debug(corporate, 1, "Director {} ({}): declines {} #{} of company {} ({}) - cannot evaluate loans yet", id, personality, offer.proposal.by_lender ? "loan offer" : "loan request",
				offer.id, offer.from, offer.proposal.terms.principal);
		AutoRestoreBackup cur_company(_current_company, id);
		const CommandCost result = Command<CMD_COMPANY_LOAN>::Do(DoCommandFlags{DoCommandFlag::Execute}, CompanyLoanAction::Decline, CompanyID::Invalid(), offer.id, Money{0}, BasisPoints{0},
				uint16_t{0}, CompanyID::Invalid(), ShareCount{0}, false);
		if (result.Failed()) Debug(corporate, 0, "Director {} ({}): declining offer #{} failed", id, personality, offer.id);
	}
}

/**
 * Let a director answer the tender offers for shares its company holds (DecideDirectorTender()): it tenders
 * them to an offer that pays well over what they are worth, unless its company could contend for the
 * target itself. Executed as the company's own command. Directors do not launch offers yet.
 * @param id The company.
 * @param memory The director's memory (its raid target).
 * @param personality The director's personality, for the log.
 */
static void TenderToOffers(CompanyID id, const DirectorMemory &memory, std::string_view personality)
{
	for (const TenderOfferInfo &info : GetTenderOffers(id)) {
		if (info.offer.bidder == id || info.viewer_free <= 0) continue;
		DirectorTenderView view;
		view.offer_price = info.offer.price;
		view.market_price = info.market_price;
		view.fair_value = info.fair_value;
		view.stake = GetStockStakeShare(info.viewer_held, GetStockShareholders(info.offer.target).total);
		view.raid_target = memory.raid_target == info.offer.target;
		view.free = info.viewer_free;
		view.tendered = info.viewer_tendered;
		const ShareCount shares = DecideDirectorTender(view);
		if (shares <= 0) continue;
		Debug(corporate, 1, "Director {} ({}): tenders {} shares of company {} to offer #{} of company {} at {} - {} above the market price {}, fair value {}", id, personality, shares.base(),
				info.offer.target, info.offer.id, info.offer.bidder, FormatLogPrice(info.offer.price), FormatLogPercent(info.premium_market), FormatLogPrice(info.market_price), FormatLogPrice(info.fair_value));
		AutoRestoreBackup cur_company(_current_company, id);
		const CommandCost result = Command<CMD_TENDER_OFFER>::Do(DoCommandFlags{DoCommandFlag::Execute}, TenderAction::Tender, info.offer.id, CompanyID::Invalid(), SharePrice{0}, shares,
				BasisPoints{0}, Lender::End, Money{0});
		if (result.Failed()) Debug(corporate, 0, "Director {} ({}): tendering to offer #{} failed", id, personality, info.offer.id);
	}
}

/**
 * Let a director act before the insolvency court (DecideDirectorCourtAction()): stand aside while its
 * company is in proceedings, file for restructuring when its arrears are out of reach a month before
 * the default. Executed as the company's own command.
 * @param c The company.
 * @param personality The director's personality, for the log.
 * @return True when the director goes on to review the company; false when the court decides.
 */
static bool ActBeforeCourt(const Company *c, std::string_view personality)
{
	const InsolvencyStatus status = GetInsolvencyStatus(c->index, StockQueryBasis::Now);
	if (!status.active) return true;
	DirectorInsolvencyView view;
	view.rung = status.rung;
	view.months_to_deadline = status.months_to_deadline;
	view.may_file = status.file_refusal == InsolvencyRefusal::None;
	view.arrears = status.arrears;
	view.cash = c->money;
	view.sellable = GetStockHoldingsMarketValue(c->index);
	switch (DecideDirectorCourtAction(view)) {
		case DirectorCourtDecision::StandAside:
			Debug(corporate, 2, "Director {} ({}): stands aside, the court decides ({})", c->index, personality, GetInsolvencyRungName(status.rung));
			return false;
		case DirectorCourtDecision::File: {
			Debug(corporate, 1, "Director {} ({}): files for restructuring - {} overdue, default in {} month(s), cash {} and shareholdings {} cannot pay it", c->index, personality,
					FormatLogMoney(view.arrears), view.months_to_deadline, FormatLogMoney(view.cash), FormatLogMoney(view.sellable));
			AutoRestoreBackup cur_company(_current_company, c->index);
			const CommandCost result = Command<CMD_INSOLVENCY>::Do(DoCommandFlags{DoCommandFlag::Execute}, InsolvencyAction::File, uint32_t{0}, Money{0});
			if (result.Failed()) Debug(corporate, 0, "Director {} ({}): filing for restructuring failed after the court allowed it", c->index, personality);
			return false;
		}
		default:
			return true;
	}
}

/**
 * Review one AI company: decide, remember, and execute the actions in order. Every action is
 * logged at debug level 1 with its reason; an action the exchange refuses (which the decision
 * rules should never produce) is logged and skipped. Loan offers addressed to the company are declined.
 * @param c The company.
 */
static void ReviewCompany(const Company *c)
{
	const CompanyID id = c->index;
	DirectorState &state = _director_states.Get(id);
	if (!ActBeforeCourt(c, GetDirectorPersonalityName(state.personality))) return;
	DeclineLoanOffers(id, GetDirectorPersonalityName(state.personality));
	TenderToOffers(id, state.memory, GetDirectorPersonalityName(state.personality));
	const GameDirectorExchange exchange(id);
	const DirectorSnapshot snapshot = BuildSnapshot(c, state, exchange);
	const DirectorDecision decision = DecideDirectorActions(snapshot, exchange);
	state.memory = decision.memory;

	const std::string_view personality = GetDirectorPersonalityName(state.personality);
	for (const DirectorAction &action : decision.actions) {
		const StockQuote quote = QuoteDirectorAction(id, action);
		if (!quote.IsAllowed()) {
			Debug(corporate, 1, "Director {} ({}): refused ({}): {}", id, personality, GetStockRefusalName(quote.refusal), DescribeDirectorAction(action, snapshot));
			continue;
		}
		/* The log shows the price the exchange charges, which values the company afresh, instead of the decision's estimate. */
		DirectorAction executed = action;
		if (action.kind != DirectorActionKind::SetDividend && action.kind != DirectorActionKind::InjectFortune && action.kind != DirectorActionKind::Merge) executed.price = quote.price;
		Debug(corporate, 1, "Director {} ({}): {}", id, personality, DescribeDirectorAction(executed, snapshot));
		const CommandCost result = ExecuteDirectorAction(id, action);
		if (result.Failed()) Debug(corporate, 0, "Director {} ({}): the command failed after its quote was accepted", id, personality);
		/* A merger ends the review: the target is gone, and so is part of the snapshot. */
		if (action.kind == DirectorActionKind::Merge) break;
	}
}

/** Monthly: every AI company's director reviews its company, in company order. */
static void RunFinanceDirectors()
{
	if (!IsFinanceDirectorEnabled()) return;

	/* A merger deletes a company: collect the reviewers first. */
	std::vector<CompanyID> companies;
	for (const Company *c : Company::Iterate()) {
		if (c->is_ai && _director_states.Has(c->index)) companies.push_back(c->index);
	}
	for (CompanyID id : companies) {
		if (Company::IsValidAiID(id)) ReviewCompany(Company::Get(id));
	}
}

/* Lifecycle. */

/**
 * Format a director's raid target for the log.
 * @param target The target, or invalid.
 * @return The company number, or "none".
 */
static std::string FormatRaidTarget(CompanyID target)
{
	return target == CompanyID::Invalid() ? std::string{"none"} : fmt::format("{}", target);
}

/** Drop every director before a new game or a savegame load. */
static void ResetFinanceDirectors()
{
	_director_states.ResetAll();
}

/**
 * Give a new company its finance director, with a personality drawn from the game's random
 * generator among those the fewest other AI companies have.
 * @param company The new company.
 */
static void AddFinanceDirector(CompanyID company)
{
	DirectorPersonalityCounts existing{};
	for (const Company *c : Company::Iterate()) {
		if (c->index != company && c->is_ai && _director_states.Has(c->index)) existing[to_underlying(_director_states.Get(c->index).personality)]++;
	}
	DirectorState &state = _director_states.Create(company);
	state.personality = DrawDirectorPersonality(Random(), existing);
	Debug(corporate, 1, "Director {}: personality {}", company, GetDirectorPersonalityName(state.personality));
}

/**
 * Drop a company's director, and every raid that aimed at the company.
 * @param company The company being deleted.
 */
static void RemoveFinanceDirector(CompanyID company)
{
	_director_states.Remove(company);
	for (CompanyID id = CompanyID::Begin(); id < MAX_COMPANIES; ++id) {
		if (_director_states.Has(id) && _director_states.Get(id).memory.raid_target == company) _director_states.Get(id).memory.raid_target = CompanyID::Invalid();
	}
}

/**
 * Describe a director's saved state in one line.
 * @param company The company.
 * @param state Its director.
 * @return The description.
 */
static std::string DumpDirector(CompanyID company, const DirectorState &state)
{
	std::string held;
	for (CompanyID other = CompanyID::Begin(); other < MAX_COMPANIES; ++other) {
		if (state.memory.months_held[other] != 0) held += fmt::format(" {}:{}", other, state.memory.months_held[other]);
	}
	return fmt::format("Director loaded: company {} {} raid target {} months eligible {} since cut {} since defence {} held[{} ]", company, GetDirectorPersonalityName(state.personality),
			FormatRaidTarget(state.memory.raid_target), state.memory.months_eligible, state.memory.months_since_dividend_cut, state.memory.months_since_defence, held);
}

/**
 * Describe every director's saved state, one line per company, for the comparisons of the
 * determinism and multiplayer checks.
 * @param lines The lines to append to.
 */
static void DumpFinanceDirectors(std::vector<std::string> &lines)
{
	for (CompanyID id = CompanyID::Begin(); id < MAX_COMPANIES; ++id) {
		if (_director_states.Has(id)) lines.push_back(DumpDirector(id, _director_states.Get(id)));
	}
}

/**
 * Give every company of a savegame without director data a director. Its personality is derived
 * from the random part of the founder's name (CompanyProperties::president_name_2), which upstream
 * drew when the company was founded and saves: identical on every client, so no client draws from
 * the game's random generator during the load and none can fall out of step with the others.
 */
static void AfterLoadFinanceDirectors()
{
	uint derived = 0;
	for (const Company *c : Company::Iterate()) {
		if (_director_states.Has(c->index)) continue;
		_director_states.Create(c->index).personality = DeriveDirectorPersonality(c->president_name_2 ^ c->index.base());
		derived++;
	}
	const auto result = _director_states.Reconcile([](CompanyID company) { return Company::IsValidID(company); });
	if (derived != 0) Debug(corporate, 1, "Director: {} companies without director data get personalities derived from their founders' names", derived);
	if (result.dropped != 0) Debug(corporate, 0, "Director: dropped the directors of {} companies that do not exist", result.dropped);

	const bool before_holding_periods = IsCorporateSaveVersionBefore(CSV_MARKET_SENTIMENT);
	for (CompanyID id = CompanyID::Begin(); id < MAX_COMPANIES; ++id) {
		if (!_director_states.Has(id)) continue;
		DirectorState &state = _director_states.Get(id);
		if (state.memory.raid_target != CompanyID::Invalid() && !Company::IsValidID(state.memory.raid_target)) state.memory.raid_target = CompanyID::Invalid();
		if (!before_holding_periods) continue;
		/* Holdings of a savegame without holding periods count as held long: the director may sell them. */
		for (const Company *other : Company::Iterate()) {
			if (other->index != id && GetStockShareholders(other->index).companies[id.base()] > 0) state.memory.months_held[other->index] = UINT8_MAX;
		}
	}
	if (_debug_corporate_level < 2) return;
	std::vector<std::string> lines;
	DumpFinanceDirectors(lines);
	for (const std::string &line : lines) Debug(corporate, 2, "{}", line);
}

/**
 * Get the name of the script that plays a company, for the log.
 * @param c The company.
 * @return The script's name; "human" for a company without one.
 */
static std::string_view GetScriptName(const Company *c)
{
	if (!c->is_ai) return "human";
	if (c->ai_info == nullptr) return "unknown script";
	return c->ai_info->GetName();
}

/** Yearly: one line per company with its director's view of it, to judge the simulation in headless runs. */
static void LogFinanceDirectors()
{
	if (!IsFinanceDirectorEnabled()) return;
	for (const Company *c : Company::Iterate()) {
		if (!_director_states.Has(c->index)) continue;
		const DirectorState &state = _director_states.Get(c->index);
		const DirectorOwnCompany own = GatherOwnCompany(c, StockCapitalQuotes(c->index));
		const DirectorFinances finances = AssessDirectorFinances(own);
		const BasisPoints founder = ToBasisPoints(own.founder_shares.base(), own.total_shares.base(), Rounding::Down);
		Debug(corporate, 1, "Director {}: company {} ({}, {}): cash {}, debt {}, reserve {}, spare {}, {} founder {}.{:02}%, fortune {}, net worth {}, holdings {}, raid target {}",
				TimerGameEconomy::year, c->index, GetDirectorPersonalityName(state.personality), GetScriptName(c), FormatLogMoney(own.cash), FormatLogMoney(own.loan),
				FormatLogMoney(finances.reserve), FormatLogMoney(finances.spare), own.listed ? "listed" : "unlisted", founder.base() / BASIS_POINTS_PER_PERCENT,
				founder.base() % BASIS_POINTS_PER_PERCENT, FormatLogMoney(own.fortune), FormatLogMoney(GetFounderNetWorth(c->index)),
				FormatLogMoney(GetStockHoldingsMarketValue(c->index)), FormatRaidTarget(state.memory.raid_target));
	}
}

extern const CorporateSubsystem _finance_director_subsystem{
	.name = "finance director",
	.reset = ResetFinanceDirectors,
	.company_created = AddFinanceDirector,
	.company_removed = RemoveFinanceDirector,
	.after_load = AfterLoadFinanceDirectors,
	.economy_month = RunFinanceDirectors,
	.economy_year = LogFinanceDirectors,
	.dump = DumpFinanceDirectors,
};
