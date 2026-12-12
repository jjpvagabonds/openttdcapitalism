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
 * The review builds a #DirectorSnapshot from the systems' queries and the company's accounts
 * (finance_director_gather.cpp), lets DecideDirectorActions() decide with the systems' own quotes and
 * previews (#GameDirectorMarkets), and executes each action as an ordinary command of the company
 * (finance_director_act.cpp): Command<>::Do() under a backup of #_current_company, the way upstream's
 * game loop acts for other companies (autoreplace in CallVehicleTicks(), towns building roads). It runs
 * on every client in the same game-loop tick on the same game state, decides on game state only and
 * draws from the game's random generator, so every client executes the same commands; nothing goes
 * over the network.
 */

#include "../stdafx.h"
#include "bank_func.h"
#include "corporate_save_version.h"
#include "corporate_text.h"
#include "credit_calc.h"
#include "credit_func.h"
#include "debt_func.h"
#include "finance_director_base.h"
#include "finance_director_calc.h"
#include "finance_director_func.h"
#include "finance_director_log.h"
#include "finance_director_shell.h"
#include "insolvency_func.h"
#include "stock_calc.h"
#include "stock_func.h"

#include "../ai/ai_info.hpp"
#include "../company_base.h"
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

/**
 * Let a director stand aside while its company is before the court (DecideDirectorCourtAction()): in
 * proceedings the court decides and every capital-market action is refused.
 * @param c The company.
 * @param personality The director's personality, for the log.
 * @return True when the director goes on to review the company; false when the court decides.
 */
static bool IsReviewedByDirector(const Company *c, std::string_view personality)
{
	const InsolvencyStatus status = GetInsolvencyStatus(c->index, StockQueryBasis::LastValuation);
	if (!status.active) return true;
	DirectorInsolvencyView view;
	view.rung = status.rung;
	if (DecideDirectorCourtAction(view) != DirectorCourtDecision::StandAside) return true;
	Debug(corporate, 2, "Director {} ({}): stands aside, the court decides ({})", c->index, personality, GetInsolvencyRungName(status.rung));
	return false;
}

/**
 * Check whether an action ends the review: the company it merged or bought is gone, and part of the
 * snapshot with it; a filing puts the company before the court.
 * @param action The action.
 * @return True when nothing after it is executed.
 */
static bool EndsReview(const DirectorAction &action)
{
	return action.kind == DirectorActionKind::Merge || action.kind == DirectorActionKind::BuyCompany || action.kind == DirectorActionKind::File;
}

/**
 * Review one AI company: decide, remember, and execute the actions in order. Every action is
 * logged at debug level 1 with its reason; an action the system refuses (which the decision rules
 * should never produce) is logged and skipped, and so is an action that spends what a skipped one was
 * to raise (DirectorAction::funded_by_previous), or it would take the script AI's cash instead.
 * @param c The company.
 */
static void ReviewCompany(const Company *c)
{
	const CompanyID id = c->index;
	DirectorState &state = _director_states.Get(id);
	const std::string_view personality = GetDirectorPersonalityName(state.personality);
	if (!IsReviewedByDirector(c, personality)) return;
	const GameDirectorMarkets markets(id);
	const DirectorSnapshot snapshot = BuildDirectorSnapshot(c, state, markets);
	const DirectorDecision decision = DecideDirectorActions(snapshot, markets);
	state.memory = decision.memory;

	bool previous_executed = true;
	for (const DirectorAction &action : decision.actions) {
		if (action.funded_by_previous && !previous_executed) {
			Debug(corporate, 1, "Director {} ({}): skipped (its funding was not raised): {}", id, personality, DescribeDirectorAction(action, snapshot));
			continue;
		}
		const std::string refusal = GetDirectorActionRefusal(id, action);
		previous_executed = refusal.empty();
		if (!refusal.empty()) {
			Debug(corporate, 1, "Director {} ({}): refused ({}): {}", id, personality, refusal, DescribeDirectorAction(action, snapshot));
			continue;
		}
		/* The log shows the price the exchange charges for a trade, which values the company afresh, instead of the decision's estimate. */
		DirectorAction executed = action;
		if (action.kind == DirectorActionKind::Buy || action.kind == DirectorActionKind::Sell) {
			executed.price = QuoteStockTrade(id, action.kind == DirectorActionKind::Buy ? StockTradeAction::Buy : StockTradeAction::Sell, action.other, ShareCount{action.amount}).price;
		} else if (action.kind == DirectorActionKind::Ipo || action.kind == DirectorActionKind::Issue || action.kind == DirectorActionKind::Buyback) {
			executed.price = QuoteStockCapitalAction(id, action.kind == DirectorActionKind::Ipo ? StockCapitalAction::Ipo : (action.kind == DirectorActionKind::Issue ? StockCapitalAction::Issue : StockCapitalAction::Buyback), action.amount, StockQueryBasis::Now).price;
		}
		Debug(corporate, 1, "Director {} ({}): {}", id, personality, DescribeDirectorAction(executed, snapshot));
		const CommandCost result = ExecuteDirectorAction(id, action);
		previous_executed = result.Succeeded();
		if (result.Failed()) Debug(corporate, 0, "Director {} ({}): the command failed after its quote was accepted", id, personality);
		if (EndsReview(action)) break;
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
	const DirectorMemory &memory = state.memory;
	return fmt::format("Director loaded: company {} {} raid target {} months eligible {} since cut {} since defence {} since borrowing {} since bond {} since deal {} since loan offer {} to {} held[{} ]",
			company, GetDirectorPersonalityName(state.personality), FormatRaidTarget(memory.raid_target), memory.months_eligible, memory.months_since_dividend_cut, memory.months_since_defence,
			memory.months_since_borrowing, memory.months_since_bond, memory.months_since_deal, memory.months_since_loan_offer, FormatRaidTarget(memory.loan_offer_to), held);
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

/**
 * Describe a company's debts for the yearly line: its grade, its debt against its asset value, and what it
 * owes and lends besides the Crown loan.
 * @param company The company.
 * @return The text, e.g. "rated BBB, debt 35% of asset value 4.1M (union 900k, meridian 0, bonds 1 of 500k, owes companies 0, lent 200k)".
 */
static std::string DescribeDirectorCredit(CompanyID company)
{
	if (!IsBankingEnabled()) return "no banking";
	const BalanceSheetSummary summary = GetBalanceSheetSummary(GetCompanyBalanceSheet(company, StockQueryBasis::LastValuation));
	const BasisPoints ratio = summary.asset_value > 0 ? ToBasisPoints(std::min<int64_t>(static_cast<int64_t>(summary.total_debt), static_cast<int64_t>(summary.asset_value) * 100), static_cast<int64_t>(summary.asset_value), Rounding::Up) : BASIS_POINTS_NONE;
	Money bonds = 0;
	size_t bond_count = 0;
	for (const BondInfo &info : GetCompanyBonds(company)) {
		bonds += info.bond.face;
		bond_count++;
	}
	Money owed = 0;
	Money lent = 0;
	for (const CompanyLoanInfo &info : GetCompanyLoans(company)) {
		if (info.loan.lender == company) {
			lent += info.loan.principal;
		} else {
			owed += info.loan.principal;
		}
	}
	return fmt::format("rated {}, debt {} of asset value {} (union {}, meridian {}, bonds {} of {}, owes companies {}, lent {})", GetCreditGradeName(GetCompanyCreditGrade(company)),
			FormatLogPercent(ratio), FormatLogMoney(summary.asset_value), FormatLogMoney(GetBankFacilityTerms(company, Lender::UnionCommercial, StockQueryBasis::LastValuation).drawn),
			FormatLogMoney(GetBankFacilityTerms(company, Lender::MeridianCapital, StockQueryBasis::LastValuation).drawn), bond_count, FormatLogMoney(bonds), FormatLogMoney(owed), FormatLogMoney(lent));
}

/** Yearly: one line per company with its director's view of it, and the founders' net worth in all, to judge the simulation in headless runs. */
static void LogFinanceDirectors()
{
	if (!IsFinanceDirectorEnabled()) return;
	Money living = 0;
	for (const Company *c : Company::Iterate()) {
		living += GetFounderNetWorth(c->index);
		if (!_director_states.Has(c->index)) continue;
		const DirectorState &state = _director_states.Get(c->index);
		const DirectorOwnCompany own = GatherDirectorOwnCompany(c, StockCapitalQuotes(c->index));
		const DirectorFinances finances = AssessDirectorFinances(own);
		const BasisPoints founder = ToBasisPoints(own.founder_shares.base(), own.total_shares.base(), Rounding::Down);
		Debug(corporate, 1, "Director {}: company {} ({}, {}): cash {}, debt {}, reserve {}, spare {}, {} founder {}.{:02}%, fortune {}, net worth {}, holdings {}, raid target {}; {}",
				TimerGameEconomy::year, c->index, GetDirectorPersonalityName(state.personality), GetScriptName(c), FormatLogMoney(own.cash), FormatLogMoney(own.loan),
				FormatLogMoney(finances.reserve), FormatLogMoney(finances.spare), own.listed ? "listed" : "unlisted", founder.base() / BASIS_POINTS_PER_PERCENT,
				founder.base() % BASIS_POINTS_PER_PERCENT, FormatLogMoney(own.fortune), FormatLogMoney(GetFounderNetWorth(c->index)),
				FormatLogMoney(GetStockHoldingsMarketValue(c->index)), FormatRaidTarget(state.memory.raid_target), DescribeDirectorCredit(c->index));
	}
	Money retired = 0;
	for (const RetiredFounder &founder : GetRetiredFounders()) retired += founder.net_worth;
	Debug(corporate, 1, "Director {}: founders' net worth {} (living {}, retired {})", TimerGameEconomy::year, living + retired, living, retired);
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
