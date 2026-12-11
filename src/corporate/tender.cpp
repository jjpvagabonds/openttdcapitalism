/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file tender.cpp The shell around the book of tender offers: settlements through the other systems'
 * shells, the subsystem (the market's daily reaction, the monthly close, the ends of offers when
 * companies merge, go or go before the court), diagnostics.
 */

#include "../stdafx.h"
#include "bank_base.h"
#include "corporate_text.h"
#include "credit_func.h"
#include "debt_base.h"
#include "ledger_func.h"
#include "stock_base.h"
#include "tender_base.h"

#include "../company_base.h"
#include "../core/random_func.hpp"
#include "../debug.h"
#include "../timer/timer_game_economy.h"
#include "../window_func.h"

#include "../safeguards.h"

TenderBook _tender_book;

/**
 * Check whether tender offers exist in this game: they are part of the stock exchange.
 * @return True while the exchange is open.
 */
bool AreTenderOffersEnabled()
{
	return IsStockExchangeEnabled();
}

/**
 * Check whether a company is in play: a tender offer for its shares is open. Companies tender or wait
 * meanwhile instead of trading its shares, it issues no shares and it cannot be merged.
 * @param company The company.
 * @return True while an offer is open.
 */
bool IsCompanyInTender(CompanyID company)
{
	return AreTenderOffersEnabled() && _tender_book.IsInPlay(company);
}

/**
 * Get the cash a company holds in escrow for its open offers. It stays in its accounts (its balance
 * sheet and valuation count it) but it may spend it on nothing else: upstream's GetAvailableMoney()
 * subtracts it (CorporateGetReservedMoney()).
 * @param company The company.
 * @return The escrow.
 */
Money GetTenderEscrow(CompanyID company)
{
	return _tender_book.GetEscrow(company);
}

/**
 * Get the lending value each bank counts for the shares a company's open offers will buy.
 * @param company The company.
 * @return The lending value by bank.
 */
std::array<Money, LENDER_COUNT> GetTenderCommittedCollateral(CompanyID company)
{
	return _tender_book.GetCommittedCollateral(company);
}

/**
 * Get the models of the game a tender offer acts on.
 * @return The stock exchange, the banks and the debt market.
 */
TenderModels GetTenderModels()
{
	return {_stock_market, _credit_market, _debt_market};
}

/**
 * Check whether a company may act on tender offers at all.
 * @param company The company.
 * @return TenderRefusal::None, or why it may not.
 */
TenderRefusal CheckTenderActor(CompanyID company)
{
	if (!AreTenderOffersEnabled()) return TenderRefusal::ExchangeDisabled;
	if (!Company::IsValidID(company) || !_stock_market.HasCompany(company) || !_credit_market.HasCompany(company)) return TenderRefusal::InvalidCompany;
	return TenderRefusal::None;
}

/* Diagnostics. */

/**
 * Get the name of a kind of event, for the log.
 * @param kind The kind.
 * @return Its name.
 */
std::string_view GetTenderEventName(TenderEventKind kind)
{
	static constexpr std::array<std::string_view, to_underlying(TenderEventKind::End)> NAMES{
		"launches offer", "launches a rival offer", "raises offer", "tenders to offer", "takes back its tender to offer", "offer succeeded:",
		"offer failed on its condition:", "offer outbid:", "withdraws offer", "offer void:",
	};
	return to_underlying(kind) < NAMES.size() ? NAMES[to_underlying(kind)] : "invalid";
}

/**
 * Log an event at debug level 1.
 * @param event The event.
 */
static void LogTenderEvent(const TenderEvent &event)
{
	const CompanyID actor = event.holder != CompanyID::Invalid() ? event.holder : event.bidder;
	switch (event.kind) {
		case TenderEventKind::Launched:
		case TenderEventKind::Contested:
		case TenderEventKind::Raised:
			Debug(corporate, 1, "Tender: company {} {} #{} for company {}: {} shares at {}, condition more than {}, escrow {}, closes {}", actor, GetTenderEventName(event.kind), event.offer, event.target,
					event.shares.base(), FormatLogPrice(event.price), FormatLogPercent(event.condition), FormatLogMoney(event.amount), event.closes);
			break;
		case TenderEventKind::Tendered:
		case TenderEventKind::Untendered:
			Debug(corporate, 1, "Tender: company {} {} #{} of company {} for company {}: {} shares", actor, GetTenderEventName(event.kind), event.offer, event.bidder, event.target, event.shares.base());
			break;
		case TenderEventKind::Succeeded:
		case TenderEventKind::ConditionFailed:
			Debug(corporate, 1, "Tender: company {} {} #{} for company {} at {}: public tendered {}, companies {}, bought {} for {}, stake {} -> {}, condition more than {}{}", event.bidder, GetTenderEventName(event.kind), event.offer,
					event.target, FormatLogPrice(event.price), event.public_tendered.base(), event.companies_tendered.base(), event.shares.base(), FormatLogMoney(event.kind == TenderEventKind::Succeeded ? event.amount : Money{0}),
					FormatLogPercent(event.stake_before), FormatLogPercent(event.stake_after), FormatLogPercent(event.condition),
					event.kind == TenderEventKind::ConditionFailed ? fmt::format(", failure cost {}", FormatLogMoney(event.amount)) : std::string{});
			break;
		default:
			Debug(corporate, 1, "Tender: company {} {} #{} for company {} at {}{}", event.bidder, GetTenderEventName(event.kind), event.offer, event.target, FormatLogPrice(event.price),
					event.amount > 0 ? fmt::format(", failure cost {}", FormatLogMoney(event.amount)) : std::string{});
			break;
	}
}

/**
 * Report a broken invariant of the book; only a bug or a damaged savegame causes one.
 * @param when What just happened, for the message.
 */
static void CheckTenderConsistency(std::string_view when)
{
	const std::optional<std::string> problem = _tender_book.FindInconsistency();
	if (problem.has_value()) Debug(corporate, 0, "Tender: inconsistent book {}: {}", when, *problem);
}

/**
 * Describe the whole book, one line per offer and per waiting bidder, for the comparisons of the
 * determinism and multiplayer checks and the round trips.
 * @param lines The lines to append to.
 */
static void DumpTenderBook(std::vector<std::string> &lines)
{
	lines.push_back(fmt::format("Tender loaded: next offer {}", _tender_book.next_id));
	for (const TenderOffer &offer : _tender_book.offers) {
		std::string tendered;
		for (CompanyID holder = CompanyID::Begin(); holder < MAX_COMPANIES; ++holder) {
			if (offer.tendered[holder] != 0) tendered += fmt::format(" {}:{}", holder, offer.tendered[holder].base());
		}
		lines.push_back(fmt::format("Tender loaded: offer {} bidder {} target {} price {} sought {} condition {} launched {} closes {} escrow {} lender {} borrowed {} collateral {} raises {} tendered[{} ]",
				offer.id, offer.bidder, offer.target, offer.price.base(), offer.sought.base(), offer.condition.base(), offer.launched, offer.closes, offer.escrow, to_underlying(offer.lender),
				offer.borrowed, offer.collateral, offer.raises, tendered));
	}
	for (const TenderCooldown &cooldown : _tender_book.cooldowns) {
		lines.push_back(fmt::format("Tender loaded: cooldown bidder {} target {} until {}", cooldown.bidder, cooldown.target, cooldown.until));
	}
	for (const TenderResult &result : _tender_book.results) {
		lines.push_back(fmt::format("Tender loaded: result offer {} {} bidder {} target {} price {} bought {} tendered {} condition {} stake after {} amount {} ended {}", result.offer, to_underlying(result.kind),
				result.bidder, result.target, result.price.base(), result.bought.base(), result.tendered.base(), result.condition.base(), result.stake_after.base(), result.amount, result.ended));
	}
}

/* Settlements. */

/**
 * Tell the windows that offers, prices or holdings changed.
 */
static void InvalidateTenderWindows()
{
	InvalidateWindowClassesData(WC_STOCK_EXCHANGE);
	InvalidateWindowClassesData(WC_COMPANY_SHARES);
	InvalidateWindowClassesData(WC_CORPORATE_ORDER);
	InvalidateWindowClassesData(WC_TAKEOVERS);
}

/**
 * Apply a settlement of the book: the financing and the liens through the debt market's shell, the
 * fees through the ledger, the purchases through the stock exchange's shell (which values the parties
 * again and announces the stakes); then value the parties of every event again, log and announce.
 * @param settlement The settlement.
 */
void ApplyTenderSettlement(const TenderSettlement &settlement)
{
	ApplyDebtSettlement(settlement.debt);
	for (const TenderCashFlow &flow : settlement.flows) {
		if (flow.party != TenderParty::Company) continue;
		BookCorporateCashFlow(flow.company, LedgerCategory::TenderOffers, flow.amount);
		/* The book's own flows are the advisers' fees and the cost of a failed bid: real losses, not distributable. */
		ChargeStockRetainedEarnings(flow.company, -flow.amount);
	}
	if (!settlement.stock.flows.empty() || !settlement.stock.stake_changes.empty()) ApplyCourtStockSettlement(settlement.stock);
	for (const TenderEvent &event : settlement.events) {
		RevalueStockCompanyNow(event.bidder);
		RevalueStockCompanyNow(event.target);
	}
	for (const TenderEvent &event : settlement.events) LogTenderEvent(event);
	_tender_book.RecordResults(settlement.events, TimerGameEconomy::date);
	for (const TenderEvent &event : settlement.events) AnnounceTenderEvent(event);
	InvalidateTenderWindows();
	CheckTenderConsistency("after an operation");
}

/**
 * Execute a tender action; the command has checked it.
 * @param company The acting company.
 * @param request The action.
 */
void ExecuteTenderAction(CompanyID company, const TenderRequest &request)
{
	TenderRequest executed = request;
	executed.actor = company;
	TenderModels models = GetTenderModels();
	const GameDebtEnvironment env(StockQueryBasis::Now);
	ApplyTenderSettlement(_tender_book.Execute(executed, models, env, GetCreditContext()));
}

/* Lifecycle. */

/** Drop every offer before a new game or a savegame load. */
static void ResetTenderBook()
{
	_tender_book.Clear();
}

/**
 * End the offers a company is part of: it ceases to exist or merges, or goes before the court.
 * @param company The company.
 */
static void VoidTenderOffersOf(CompanyID company)
{
	bool involved = false;
	for (const TenderOffer &offer : _tender_book.offers) {
		if (offer.bidder == company || offer.target == company || offer.tendered[company] > 0) involved = true;
	}
	if (!involved) return;
	TenderModels models = GetTenderModels();
	const GameDebtEnvironment env(StockQueryBasis::Now);
	ApplyTenderSettlement(_tender_book.VoidForCompany(company, true, models, env, GetCreditContext()));
}

/**
 * End the offers of a company that files for restructuring, before the court settles, as for one whose
 * default put it before the court (TenderEconomyMonth()): its own offers end without repaying their
 * financing (its escrow is part of the estate and its creditors are stayed), offers for its shares end and
 * their bidders' financing is repaid (the court's new shares would change what they bid for), and what it
 * tendered is taken back. A filing is settled at once, so the monthly void never sees it before the court.
 * @param company The company that files.
 */
void VoidTenderOffersBeforeCourt(CompanyID company)
{
	VoidTenderOffersOf(company);
}

/**
 * A company is about to merge into another (the exchange's merger or upstream's acquisition): every offer
 * it is part of ends.
 * @param absorbed The company absorbed.
 * @param acquirer The acquirer (unused: the absorbed company's own offers end, they do not pass).
 */
static void SettleTenderMerger(CompanyID absorbed, [[maybe_unused]] CompanyID acquirer)
{
	VoidTenderOffersOf(absorbed);
}

/**
 * A company is being deleted: every offer it is part of ends, and its waiting periods go.
 * @param company The company.
 */
static void RemoveTenderCompany(CompanyID company)
{
	VoidTenderOffersOf(company);
	_tender_book.RemoveCompany(company);
}

/** Check the loaded book; a savegame without it (stock, or older than #CSV_TENDER_OFFERS) has no offers. */
static void AfterLoadTenderBook()
{
	/* A damaged savegame may name companies that do not exist: their offers go. */
	for (CompanyID company = CompanyID::Begin(); company < MAX_COMPANIES; ++company) {
		if (!Company::IsValidID(company)) _tender_book.RemoveCompany(company);
	}
	CheckTenderConsistency("after load");
	if (_debug_corporate_level < 2) return;
	std::vector<std::string> lines;
	DumpTenderBook(lines);
	for (const std::string &line : lines) Debug(corporate, 2, "{}", line);
}

/* Periodic work. */

/** Daily: the market prices every company in play by the best offer for it, as its chances change. */
static void TenderEconomyDay()
{
	if (!AreTenderOffersEnabled() || _tender_book.offers.empty()) return;
	TenderModels models = GetTenderModels();
	std::vector<CompanyID> targets;
	for (const TenderOffer &offer : _tender_book.offers) {
		if (std::ranges::find(targets, offer.target) == targets.end()) targets.push_back(offer.target);
	}
	std::ranges::sort(targets);
	for (CompanyID target : targets) _tender_book.UpdateBidSupport(target, models);
}

/**
 * Monthly, after the insolvency court: offers of and for companies before the court end; the offers due
 * close, target by target in company order, each with one random number of the game for the public;
 * waiting periods that are over end; holders are reminded of offers closing next month.
 */
static void TenderEconomyMonth()
{
	if (!AreTenderOffersEnabled()) return;
	for (const Company *c : Company::Iterate()) {
		if (GetCompanyCourtRestriction(c->index) == CourtRestriction::Proceedings) VoidTenderOffersOf(c->index);
	}
	const CreditContext context = GetCreditContext();
	for (CompanyID target : _tender_book.GetTargetsDue(context.today)) {
		TenderModels models = GetTenderModels();
		const GameDebtEnvironment env(StockQueryBasis::Now);
		ApplyTenderSettlement(_tender_book.Close(target, Random(), models, env, context));
	}
	_tender_book.ExpireCooldowns(context.today);
	RemindTenderHolders();
	CheckTenderConsistency("after the month");
}

extern const CorporateSubsystem _tender_subsystem{
	.name = "tender",
	.reset = ResetTenderBook,
	.company_merged = SettleTenderMerger,
	.company_removed = RemoveTenderCompany,
	.after_load = AfterLoadTenderBook,
	.economy_day = TenderEconomyDay,
	.economy_month = TenderEconomyMonth,
	.dump = DumpTenderBook,
};
