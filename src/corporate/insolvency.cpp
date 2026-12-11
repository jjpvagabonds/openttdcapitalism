/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file insolvency.cpp The shell around the insolvency court: the ladder's monthly steps, the court's
 * settlements applied to the game (the ledger, the banks', the debt market's and the stock exchange's
 * shells, upstream's loan), upstream's sale and deletion of a company in liquidation, lifecycle and
 * diagnostics.
 *
 * While banking is on, upstream's bankruptcy does nothing (CorporateOwnsBankruptcy()): a company in
 * arrears has #CREDIT_DEFAULT_GRACE_MONTHS to pay; at the default the court restructures it (once per
 * decade) or liquidates it. A liquidation reuses upstream's sale of a bankrupt company (the companies
 * are asked in turn; CmdBuyCompany() pays the price, which the court pays out in
 * CorporateOnCompanyMerged()) and upstream's deletion (CCA_DELETE, whose dissolution hook pays out the
 * estate).
 */

#include "../stdafx.h"
#include "bank_base.h"
#include "climate_func.h"
#include "corporate_gui.h"
#include "corporate_save_version.h"
#include "corporate_text.h"
#include "insolvency_base.h"
#include "ledger_func.h"
#include "stock_base.h"
#include "tender_func.h"

#include "../ai/ai.hpp"
#include "../company_base.h"
#include "../company_cmd.h"
#include "../company_func.h"
#include "../command_func.h"
#include "../debug.h"
#include "../game/game.hpp"
#include "../network/network.h"
#include "../script/api/script_event_types.hpp"
#include "../settings_type.h"
#include "../timer/timer_game_economy.h"
#include "../window_func.h"

#include "../safeguards.h"

InsolvencyCourt _insolvency_court;

/**
 * Check whether the insolvency ladder runs: it replaces upstream's bankruptcy while banking is on.
 * @return True while banking is on.
 */
bool IsInsolvencyLadderActive()
{
	return IsBankingEnabled();
}

/* The game as the court reads it. */

/**
 * Get a company's fundamentals, as the stock exchange gathers them.
 * @param company The company; must exist.
 * @return The fundamentals.
 */
CompanyFundamentals GameInsolvencyEnvironment::GetFundamentals(CompanyID company) const
{
	return GatherCompanyFundamentals(company, this->basis);
}

/**
 * Get the market's price/earnings multiple.
 * @return The climate's multiple.
 */
BasisPoints GameInsolvencyEnvironment::GetMarketMultiple() const
{
	return GetMarketPriceEarningsMultiple();
}

/**
 * Check whether the stock exchange is open.
 * @return True when it is.
 */
bool GameInsolvencyEnvironment::IsExchangeOpen() const
{
	return IsStockExchangeEnabled();
}

/**
 * Get upstream's maximum loan as set for a company.
 * @param company The company.
 * @return Company::max_loan, the default marker included.
 */
Money GameInsolvencyEnvironment::GetOwnMaxLoan(CompanyID company) const
{
	return Company::IsValidID(company) ? Company::Get(company)->max_loan : COMPANY_MAX_LOAN_DEFAULT;
}

/**
 * Get the models of the game the court acts on.
 * @return The banks, the debt market and the stock exchange.
 */
InsolvencyModels GetInsolvencyModels()
{
	return {_credit_market, _debt_market, _stock_market};
}

/* Diagnostics. */

/**
 * Get the name of an event of the court, for the log.
 * @param kind The event.
 * @return Its name.
 */
std::string_view GetInsolvencyEventName(InsolvencyEventKind kind)
{
	static constexpr std::array<std::string_view, to_underlying(InsolvencyEventKind::End)> NAMES{
		"files for restructuring", "restructuring proceedings opened", "restructuring settled", "probation ended", "liquidation opened",
		"assets at auction", "sold as a whole", "wound up", "dividends taken back from the founder",
	};
	return to_underlying(kind) < NAMES.size() ? NAMES[to_underlying(kind)] : "invalid";
}

/**
 * Format a date of the economy for the log.
 * @param date The date.
 * @return E.g. "1953-04-01"; "never" for zero.
 */
static std::string FormatInsolvencyDate(TimerGameEconomy::Date date)
{
	if (date == TimerGameEconomy::Date{}) return "never";
	const TimerGameEconomy::YearMonthDay ymd = TimerGameEconomy::ConvertDateToYMD(date);
	return fmt::format("{}-{:02}-{:02}", ymd.year, ymd.month + 1, ymd.day);
}

/**
 * Log an event of the court at debug level 1.
 * @param event The event.
 */
static void LogInsolvencyEvent(const InsolvencyEvent &event)
{
	const std::string other = event.other == CompanyID::Invalid() ? std::string{} : fmt::format(" to company {}", event.other);
	Debug(corporate, 1, "Insolvency: company {} {}{}: amount {}, paid {}, lost {}, residual {}, founder {} -> {}, date {}", event.company, GetInsolvencyEventName(event.kind), other,
			FormatLogMoney(event.amount), FormatLogMoney(event.paid), FormatLogMoney(event.lost), FormatLogMoney(event.residual), FormatLogPercent(event.stake_before),
			FormatLogPercent(event.stake_after), FormatInsolvencyDate(event.date));
}

/**
 * Report a broken invariant of the court; only a bug or a damaged savegame causes one.
 * @param when What just happened, for the message.
 */
static void CheckInsolvencyConsistency(std::string_view when)
{
	const std::optional<std::string> problem = _insolvency_court.FindInconsistency();
	if (problem.has_value()) Debug(corporate, 0, "Insolvency: inconsistent court {}: {}", when, *problem);
}

/**
 * Describe every saved field of the court, one line per company, for the comparisons of the
 * determinism and multiplayer checks and the round trip of a savegame.
 * @param lines The lines to append to.
 */
static void DumpInsolvencyCourt(std::vector<std::string> &lines)
{
	for (const Company *c : Company::Iterate()) {
		if (!_insolvency_court.HasCompany(c->index)) continue;
		const InsolvencyRecord &r = _insolvency_court.Get(c->index);
		lines.push_back(fmt::format("Insolvency loaded: company {} stage {} phase {} voluntary {} dates {}/{}/{}/{} price {} max loan {}:{} dividends {}/{}/{}/{} clawed back {}", c->index,
				to_underlying(r.stage), to_underlying(r.phase), r.voluntary, r.opened, r.deadline, r.probation_until, r.restructured, r.sale_price, r.max_loan_frozen, r.max_loan_before,
				r.founder_dividends[0], r.founder_dividends[1], r.founder_dividends[2], r.founder_dividends[3], r.clawed_back));
	}
}

/* Settlements. */

/**
 * Apply an order on upstream's loan: cancel principal the court settled, set the maximum loan.
 * @param order The order.
 */
static void ApplyCrownLoanOrder(const CrownLoanOrder &order)
{
	Company *c = Company::GetIfValid(order.company);
	if (c == nullptr) return;
	if (order.cancelled > 0) {
		c->current_loan = std::max<Money>(c->current_loan - order.cancelled, 0);
		Debug(corporate, 1, "Insolvency: company {}: the court cancels {} of the Crown loan, which is now {}", order.company, FormatLogMoney(order.cancelled), FormatLogMoney(c->current_loan));
	}
	if (order.max_loan.has_value()) {
		c->max_loan = *order.max_loan;
		Debug(corporate, 1, "Insolvency: company {}: the maximum loan is now {}", order.company, c->max_loan == COMPANY_MAX_LOAN_DEFAULT ? std::string{"the default"} : FormatLogMoney(c->max_loan));
	}
	SetWindowClassesDirty(WC_FINANCES);
}

/**
 * Apply a settlement of the court: upstream's loan, the court's cash flows through the ledger, the
 * banks' and the instruments' part through the debt market's shell, the exchange's part through its
 * shell; then log and announce the events.
 * @param settlement The settlement.
 */
void ApplyInsolvencySettlement(const InsolvencySettlement &settlement)
{
	for (const CrownLoanOrder &order : settlement.crown) ApplyCrownLoanOrder(order);
	for (const InsolvencyCashFlow &flow : settlement.flows) {
		/* The buyer's payment is upstream's (CmdBuyCompany() returns it as its cost); the bank and the public are outside the economy. */
		if (flow.party == InsolvencyParty::Company) BookCorporateCashFlow(flow.company, flow.category, flow.amount);
	}
	ApplyDebtSettlement(settlement.debt);
	if (!settlement.stock.flows.empty() || !settlement.stock.stake_changes.empty()) ApplyCourtStockSettlement(settlement.stock);
	/* New shares and settled debts move the price at once: value the companies concerned again. */
	for (const InsolvencyEvent &event : settlement.events) {
		RevalueStockCompanyNow(event.company);
		if (event.other != CompanyID::Invalid()) RevalueStockCompanyNow(event.other);
	}
	for (const InsolvencyEvent &event : settlement.events) LogInsolvencyEvent(event);
	for (const InsolvencyEvent &event : settlement.events) AnnounceInsolvencyEvent(event);
	CheckInsolvencyConsistency("after an order");
	InvalidateCreditWindows(CI_CHANGED);
}

/**
 * Execute an action before the court; the command has checked it.
 * @param company The acting company.
 * @param action The action.
 * @param subject The restructured loan (repayment).
 * @param amount What to repay (repayment).
 */
void ExecuteInsolvencyAction(CompanyID company, InsolvencyAction action, uint32_t subject, Money amount)
{
	const GameInsolvencyEnvironment env(StockQueryBasis::Now);
	const CreditContext context = GetCreditContext();
	switch (action) {
		case InsolvencyAction::File: {
			/* The tender offers it is part of end first: its escrow belongs to the estate, offers for it end (VoidTenderOffersBeforeCourt()). */
			VoidTenderOffersBeforeCourt(company);
			/* A filing is settled at once, exactly as the company's preview showed it (PreviewRestructuring()). */
			const RestructuringForecast forecast = _insolvency_court.Forecast(company, GetInsolvencyModels(), env, context);
			ApplyInsolvencySettlement(_insolvency_court.OpenRestructuring(company, true, GetInsolvencyModels(), env, context));
			ApplyInsolvencySettlement(_insolvency_court.Settle(company, GetInsolvencyModels(), env, context, &forecast));
			break;
		}
		case InsolvencyAction::RepayRestructured:
			ApplyDebtSettlement(_debt_market.RepayRestructured(company, subject, amount, _credit_market, GameDebtEnvironment(StockQueryBasis::Now), context));
			break;
		default: break;
	}
}

/**
 * Before a company in arrears steps up the ladder (its default this month: restructuring, or liquidation
 * on probation), use the assets that can pay: its shareholdings free of pledges are sold to the public
 * (an orderly sale at the market with the broker fee and the seller's price impact, not limited by the
 * monthly volume), issuer by issuer in company order, just enough to cover what falls due within the
 * distress horizon beyond its cash. Pledged shares are its creditors' security and are seized by them;
 * shares of a company in play or before the court are not traded. A default must be genuine: a company
 * that holds what it owes pays it. Runs before the month's debt service, which then collects.
 * @param company The company.
 */
void SellHoldingsBeforeDefault(CompanyID company)
{
	if (!IsInsolvencyLadderActive() || !IsStockExchangeEnabled() || !_credit_market.HasCompany(company) || !_insolvency_court.HasCompany(company)) return;
	const CreditRecord &record = _credit_market.Get(company).record;
	if (record.court == CourtRestriction::Proceedings || !record.in_arrears || record.arrears_months + 1 < CREDIT_DEFAULT_GRACE_MONTHS) return;
	const GameInsolvencyEnvironment env(StockQueryBasis::Now);
	Money needed = _insolvency_court.GetDueSoon(company, GetInsolvencyModels(), env, GetCreditContext()) - std::max<Money>(GetAvailableMoney(company), 0);
	if (needed <= 0) return;
	for (const StockPosition &position : GetStockPortfolio(company)) {
		if (needed <= 0) break;
		const ShareCount free = position.shares - position.pledged;
		if (free <= 0 || !QuoteForcedStockSale(company, position.issuer, ShareCount{1}).IsAllowed()) continue;
		/* The fewest shares whose proceeds cover what is needed; all of them when they do not. */
		ShareCount low{1};
		ShareCount high = free;
		if (QuoteForcedStockSale(company, position.issuer, high).cash < needed) {
			low = high;
		} else {
			while (low < high) {
				const ShareCount mid = low + ShareCount{(high - low).base() / 2};
				if (QuoteForcedStockSale(company, position.issuer, mid).cash >= needed) {
					high = mid;
				} else {
					low = mid + ShareCount{1};
				}
			}
		}
		const StockQuote quote = QuoteForcedStockSale(company, position.issuer, low);
		if (!quote.IsAllowed()) continue;
		Debug(corporate, 1, "Insolvency: company {} sells {} shares of company {} for {} before its default: {} falls due beyond its cash", company, low.base(), position.issuer, FormatLogMoney(quote.cash), FormatLogMoney(needed));
		ExecuteForcedStockSale(company, position.issuer, low);
		needed -= quote.cash;
	}
}

/* Upstream's sale and deletion of a company in liquidation. */

/**
 * Put a company into liquidation and offer it for sale through upstream's sale of a bankrupt company:
 * its price is the court's, the other companies are asked in turn (OnTick_Companies()), and an asked
 * company buys it with CMD_BUY_COMPANY. A single player whose company it is becomes a spectator now:
 * the liquidator runs it (and upstream sells no company a single player plays). In a network game the
 * company's clients become spectators when upstream sells or deletes it.
 * @param company The company.
 * @param context The date.
 */
static void OpenGameLiquidation(CompanyID company, const CreditContext &context)
{
	const GameInsolvencyEnvironment env(StockQueryBasis::Now);
	ApplyInsolvencySettlement(_insolvency_court.OpenLiquidation(company, GetInsolvencyModels(), env, context));
	Company *c = Company::Get(company);
	c->bankrupt_value = _insolvency_court.Get(company).sale_price;
	c->bankrupt_asked = CompanyMask{}.Set(company);
	c->bankrupt_timeout = 0;
	/* Upstream's admin port reports it in trouble, and the stock exchange retires the founder as bankrupt. */
	c->months_of_bankruptcy = 1;
	if (!_networking && company == _local_company) MoveLocalPlayerToSpectators();
}

/**
 * End upstream's sale of a company in liquidation: nobody bought it in time. Nobody is asked any more,
 * and an open offer to the local player closes.
 * @param company The company.
 */
static void EndGameSale(CompanyID company)
{
	Company *c = Company::Get(company);
	c->bankrupt_asked = CompanyMask{};
	c->bankrupt_timeout = 0;
	CloseWindowById(WC_BUY_COMPANY, company);
}

/**
 * Remove a company at the end of its liquidation through upstream's deletion (CCA_DELETE, posted by
 * the server or the single player, as upstream's bankruptcy did); its dissolution hook pays out the
 * estate. Upstream refuses to delete the last company of a single-player game: that one is removed as
 * CCA_DELETE removes a company.
 * @param company The company.
 */
static void RemoveGameCompany(CompanyID company)
{
	if (_networking && !_network_server) return;
	Debug(corporate, 1, "Insolvency: company {} is removed at the end of its liquidation", company);
	if (!_networking && Company::GetNumItems() == 1) {
		Company *c = Company::Get(company);
		ChangeOwnershipOfCompanyItems(company, INVALID_OWNER);
		if (c->is_ai) AI::Stop(company);
		delete c;
		return;
	}
	Command<CMD_COMPANY_CTRL>::Post(CCA_DELETE, company, CRR_BANKRUPT, INVALID_CLIENT_ID);
}

/**
 * One month of a company in liquidation: at the end of the sale its assets are auctioned, at the end
 * of the auctions it is removed (and dissolved).
 * @param company The company.
 * @param context The date.
 */
static void StepLiquidation(CompanyID company, const CreditContext &context)
{
	const InsolvencyRecord record = _insolvency_court.Get(company);
	if (context.today < record.deadline && record.phase != LiquidationPhase::Dissolving) return;
	switch (record.phase) {
		case LiquidationPhase::Sale: {
			EndGameSale(company);
			const GameInsolvencyEnvironment env(StockQueryBasis::Now);
			ApplyInsolvencySettlement(_insolvency_court.StartAuctions(company, GetInsolvencyModels(), env, context));
			break;
		}
		case LiquidationPhase::Auctions:
			_insolvency_court.BeginDissolution(company);
			RemoveGameCompany(company);
			break;
		case LiquidationPhase::Dissolving:
			/* The removal is still to come (a network game: the server's command), or upstream refused it: try again. */
			RemoveGameCompany(company);
			break;
		default: break;
	}
}

/**
 * Tell the scripts that a company is in trouble, as upstream did three months before its sale: a month
 * before the default of a company in arrears.
 * @param company The company.
 */
static void WarnScriptsOfTrouble(CompanyID company)
{
	AI::BroadcastNewEvent(new ScriptEventCompanyInTrouble(company));
	Game::NewEvent(new ScriptEventCompanyInTrouble(company));
}

/**
 * One month of the ladder for one company, after its debt service: a default opens restructuring
 * proceedings (or a liquidation for a company that may not restructure, and for one on probation);
 * proceedings are settled on their day; a probation is reviewed; a liquidation moves on.
 * @param company The company.
 * @param context The climate and the date.
 */
static void StepCompany(CompanyID company, const CreditContext &context)
{
	const GameInsolvencyEnvironment env(StockQueryBasis::Now);
	const InsolvencyModels models = GetInsolvencyModels();
	const InsolvencyStage stage = _insolvency_court.Get(company).stage;
	const CreditRecord credit = _credit_market.Get(company).record;
	const bool defaulted = credit.in_arrears && credit.arrears_months >= CREDIT_DEFAULT_GRACE_MONTHS;
	const bool last_month = credit.in_arrears && credit.arrears_months + INSOLVENCY_WARNING_MONTHS == CREDIT_DEFAULT_GRACE_MONTHS;

	switch (stage) {
		case InsolvencyStage::None:
			if (defaulted) {
				if (_insolvency_court.MayRestructure(company, context)) {
					ApplyInsolvencySettlement(_insolvency_court.OpenRestructuring(company, false, models, env, context));
				} else {
					OpenGameLiquidation(company, context);
				}
				return;
			}
			if (last_month) WarnScriptsOfTrouble(company);
			if (credit.in_arrears) AdviseInsolvencyDeadline(company);
			if (!credit.in_arrears) AdviseInsolvencyDistress(company);
			return;

		case InsolvencyStage::Restructuring:
			if (context.today >= _insolvency_court.Get(company).deadline) ApplyInsolvencySettlement(_insolvency_court.Settle(company, models, env, context));
			return;

		case InsolvencyStage::Probation:
			/* A default on probation is a relapse: liquidation. */
			if (defaulted) {
				OpenGameLiquidation(company, context);
				return;
			}
			ApplyInsolvencySettlement(_insolvency_court.ReviewProbation(company, models, env, context));
			if (last_month) WarnScriptsOfTrouble(company);
			if (credit.in_arrears) AdviseInsolvencyDeadline(company);
			if (!credit.in_arrears && _insolvency_court.Get(company).stage == InsolvencyStage::Probation) AdviseInsolvencyDistress(company);
			AdviseRestructuredHolidayEnd(company);
			return;

		case InsolvencyStage::Liquidation:
			StepLiquidation(company, context);
			return;

		default: return;
	}
}

/* Lifecycle. */

/** Drop the court before a new game or a savegame load. */
static void ResetInsolvency()
{
	_insolvency_court.Clear();
	ResetInsolvencyNews();
}

/**
 * Register a new company with the court.
 * @param company The new company.
 */
static void AddInsolvencyCompany(CompanyID company)
{
	_insolvency_court.AddCompany(company);
}

/**
 * A company is being bought outside the stock exchange: a company in liquidation by an asked company
 * (upstream's sale, at the court's price), or any company by upstream's takeover while the exchange is
 * closed (at upstream's takeover price, which includes its debts). Either way the court pays the price
 * out: the secured creditors, every claim in order of seniority, the shareholders. The buyer gets the
 * business free of debts; the other subsystems then move what is left to it.
 * @param absorbed The company bought.
 * @param acquirer The buyer.
 */
static void SettleInsolvencySale(CompanyID absorbed, CompanyID acquirer)
{
	if (!IsInsolvencyLadderActive() || !_insolvency_court.HasCompany(absorbed) || !_credit_market.HasCompany(absorbed)) return;
	/* Exactly what the buyer pays: a takeover of a company in liquidation by a company it did not ask pays upstream's takeover price, not the court's. */
	const Money price = GetCompanyPurchasePrice(absorbed, acquirer);
	const GameInsolvencyEnvironment env(StockQueryBasis::Now);
	ApplyInsolvencySettlement(_insolvency_court.SellCompany(absorbed, acquirer, price, GetInsolvencyModels(), env, GetCreditContext()));
}

/**
 * A company is about to be deleted without a buyer: the court winds up its estate while its cash is
 * still real (Dissolve()).
 * @param company The company.
 */
static void DissolveInsolvencyCompany(CompanyID company)
{
	if (!IsInsolvencyLadderActive() || !_insolvency_court.HasCompany(company) || !_credit_market.HasCompany(company)) return;
	const GameInsolvencyEnvironment env(StockQueryBasis::Now);
	ApplyInsolvencySettlement(_insolvency_court.Dissolve(company, GetInsolvencyModels(), env, GetCreditContext()));
}

/**
 * A company is being deleted: its record goes.
 * @param company The company.
 */
static void RemoveInsolvencyCompany(CompanyID company)
{
	if (_insolvency_court.HasCompany(company)) _insolvency_court.RemoveCompany(company);
}

/**
 * Give every company the record the savegame did not contain: before #CSV_INSOLVENCY no company was in
 * proceedings or restructured. A complete savegame loads unchanged.
 */
static void AfterLoadInsolvency()
{
	const auto result = _insolvency_court.records.Reconcile([](CompanyID company) { return Company::IsValidID(company); });
	if (result.created != 0) Debug(corporate, 1, "Insolvency: {} companies without a court record are in no proceedings", result.created);
	if (result.dropped != 0) Debug(corporate, 0, "Insolvency: dropped the court records of {} companies that do not exist", result.dropped);
	/* A savegame from before the ladder may be in the middle of upstream's bankruptcy: the ladder decides from now on
	 * (an overdraft beyond the Crown's headroom is arrears), and upstream's offer of the company, which no court made, ends. */
	if (IsCorporateSaveVersionBefore(CSV_INSOLVENCY) && IsInsolvencyLadderActive()) {
		for (Company *c : Company::Iterate()) {
			if (c->months_of_bankruptcy == 0 && c->bankrupt_asked.None()) continue;
			Debug(corporate, 1, "Insolvency: company {} was {} months into upstream's bankruptcy; the insolvency ladder takes over", c->index, c->months_of_bankruptcy);
			c->months_of_bankruptcy = 0;
			c->bankrupt_asked = CompanyMask{};
			c->bankrupt_timeout = 0;
			c->bankrupt_value = 0;
		}
	}
	CheckInsolvencyConsistency("after load");

	if (_debug_corporate_level < 2) return;
	std::vector<std::string> lines;
	DumpInsolvencyCourt(lines);
	for (const std::string &line : lines) Debug(corporate, 2, "{}", line);
}

/* Periodic work. */

/** Economy months per quarter, as upstream's timer manager counts them. */
static constexpr int INSOLVENCY_MONTHS_PER_QUARTER = 3;

/** Monthly, after every company's debt service: the ladder's steps of every company, in company order. */
static void InsolvencyEconomyMonth()
{
	if (!IsInsolvencyLadderActive()) return;
	const CreditContext context = GetCreditContext();
	if (TimerGameEconomy::month % INSOLVENCY_MONTHS_PER_QUARTER == 0) _insolvency_court.StartQuarter();

	/* A step may remove a company: collect them first. */
	std::vector<CompanyID> companies;
	for (const Company *c : Company::Iterate()) {
		if (_insolvency_court.HasCompany(c->index) && _credit_market.HasCompany(c->index)) companies.push_back(c->index);
	}
	for (CompanyID company : companies) {
		if (Company::IsValidID(company) && _insolvency_court.HasCompany(company)) StepCompany(company, context);
	}
	CheckInsolvencyConsistency("after the month");
}

/** Yearly: one line per company with a court record of note. */
static void InsolvencyEconomyYear()
{
	if (!IsInsolvencyLadderActive()) return;
	for (const Company *c : Company::Iterate()) {
		if (!_insolvency_court.HasCompany(c->index)) continue;
		const InsolvencyRecord &r = _insolvency_court.Get(c->index);
		if (r.stage == InsolvencyStage::None && r.restructured == TimerGameEconomy::Date{}) continue;
		Debug(corporate, 1, "Insolvency {}: company {}: stage {}, restructured {}, probation until {}, restructured debt {}", TimerGameEconomy::year, c->index, to_underlying(r.stage),
				FormatInsolvencyDate(r.restructured), FormatInsolvencyDate(r.probation_until), FormatLogMoney(_debt_market.restructured.GetOwed(c->index)));
	}
}

extern const CorporateSubsystem _insolvency_subsystem{
	.name = "insolvency",
	.reset = ResetInsolvency,
	.company_created = AddInsolvencyCompany,
	.company_acquiring = SettleInsolvencySale,
	.company_removed = RemoveInsolvencyCompany,
	.company_dissolving = DissolveInsolvencyCompany,
	.after_load = AfterLoadInsolvency,
	.economy_month = InsolvencyEconomyMonth,
	.economy_year = InsolvencyEconomyYear,
	.dump = DumpInsolvencyCourt,
};
