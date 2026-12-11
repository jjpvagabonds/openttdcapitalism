/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file finance_director_gather.cpp What a finance director sees: the snapshot of its company, its credit
 * position and every other company, gathered from the systems' queries only (stock_func.h, bank_func.h,
 * credit_func.h, debt_func.h, insolvency_func.h, tender_func.h) and the company's accounts. Everything here
 * is game state that every client has; nothing depends on the local company.
 */

#include "../stdafx.h"
#include "bank_func.h"
#include "climate_func.h"
#include "credit_func.h"
#include "debt_func.h"
#include "finance_director_calc.h"
#include "finance_director_func.h"
#include "finance_director_shell.h"
#include "insolvency_func.h"
#include "stock_calc.h"
#include "stock_func.h"
#include "tender_func.h"

#include "../company_base.h"
#include "../core/random_func.hpp"
#include "../timer/timer_game_economy.h"

#include "../safeguards.h"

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
 * Count the months from this month to the month of a date.
 * @param date The date.
 * @return The months; zero for a date this month or earlier.
 */
static uint16_t GetMonthsUntil(TimerGameEconomy::Date date)
{
	if (date <= TimerGameEconomy::date) return 0;
	const TimerGameEconomy::YearMonthDay today = TimerGameEconomy::ConvertDateToYMD(TimerGameEconomy::date);
	const TimerGameEconomy::YearMonthDay then = TimerGameEconomy::ConvertDateToYMD(date);
	return static_cast<uint16_t>(std::clamp<int32_t>((then.year.base() - today.year.base()) * 12 + then.month - today.month, 0, UINT16_MAX));
}

/**
 * Describe a director's own company from its accounts and the exchange's queries.
 * @param c The company.
 * @param capital The exchange's quotes of the company's capital actions.
 * @return What its director sees of it.
 */
DirectorOwnCompany GatherDirectorOwnCompany(const Company *c, const StockCapitalQuotes &capital)
{
	const CompanyID id = c->index;
	const StockQuoteInfo quote = GetStockQuote(id);
	const StockShareholders holders = GetStockShareholders(id);

	DirectorOwnCompany own;
	own.id = id;
	own.cash = c->money;
	own.escrow = GetTenderEscrow(id);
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
 * Describe a company's facility at a bank as its director sees it.
 * @param c The company.
 * @param lender The bank.
 * @return The facility.
 */
static DirectorBank GatherBank(const Company *c, Lender lender)
{
	const BankFacilityTerms terms = GetBankFacilityTerms(c->index, lender, StockQueryBasis::Now);
	DirectorBank bank;
	bank.draw_refusal = terms.draw_refusal;
	bank.drawn = lender == Lender::CrownSavings ? c->current_loan : terms.drawn;
	bank.available = terms.draw_refusal == BankRefusal::None ? terms.available : Money{0};
	bank.arrears = terms.arrears;
	bank.rate = terms.rate_now.total;
	bank.due = terms.due;
	bank.due_months = terms.due_months;
	bank.called = terms.called;
	bank.covenants = terms.covenants.applies;
	bank.covenant_grade_headroom = terms.covenants.grade_headroom;
	bank.covenant_debt_headroom = terms.covenants.debt_headroom;
	return bank;
}

/**
 * Describe a company's standing with the insolvency court; a restructuring is previewed only for a company
 * in arrears that may file.
 * @param id The company.
 * @return Its standing.
 */
static DirectorDistress GatherDistress(CompanyID id)
{
	DirectorDistress distress;
	const InsolvencyStatus status = GetInsolvencyStatus(id, StockQueryBasis::Now);
	if (!status.active) return distress;
	distress.rung = status.rung;
	distress.months_to_deadline = status.months_to_deadline;
	distress.may_file = status.file_refusal == InsolvencyRefusal::None;
	distress.arrears = status.arrears;
	distress.due_soon = status.due_soon;
	distress.restructured_debt = status.restructured_debt;
	for (const RestructuredLoanInfo &loan : GetRestructuredLoans(id)) {
		if (loan.loan.debtor == id && loan.owed > 0) {
			distress.restructured_loan = loan.loan.id;
			break;
		}
	}
	for (const StockPosition &position : GetStockPortfolio(id)) {
		const ShareCount free = position.shares - position.pledged;
		if (free > 0 && position.shares > 0) distress.sellable += MulDivSaturating(static_cast<int64_t>(position.market_value), free.base(), position.shares.base(), Rounding::Down);
	}
	if (distress.may_file && distress.arrears > 0) {
		const RestructuringPreview preview = PreviewRestructuring(id);
		distress.previewed = preview.refusal == InsolvencyRefusal::None;
		distress.founder_stake_after = preview.plan.founder_stake_after;
		distress.controller_after = preview.controller_after;
		distress.written_off = preview.plan.written_off;
	}
	return distress;
}

/**
 * Describe a company's bonds, the bonds it could sell, its loans between companies and its open offers.
 * @param id The company.
 * @param credit The credit position to fill in.
 */
static void GatherInstruments(CompanyID id, DirectorCredit &credit)
{
	for (const BondInfo &info : GetCompanyBonds(id)) {
		DirectorBond bond;
		bond.id = info.bond.id;
		bond.face = info.bond.face;
		bond.coupon = info.bond.coupon;
		bond.months_to_maturity = GetMonthsUntil(info.bond.maturity);
		bond.redeemable = info.redemption.IsAllowed();
		bond.redemption_cost = std::max<Money>(-info.redemption.cash, info.bond.face);
		credit.bonds.push_back(bond);
	}
	const std::array<BondTermOffer, BOND_TERM_COUNT> terms = GetBondTermsOnOffer(id, StockQueryBasis::Now);
	for (size_t i = 0; i < BOND_TERM_COUNT; i++) {
		credit.bond_terms[i] = {terms[i].term_years, terms[i].refusal, terms[i].coupon.total, terms[i].min_face, terms[i].max_face};
	}
	for (const CompanyLoanInfo &info : GetCompanyLoans(id)) {
		DirectorCompanyLoan loan;
		loan.id = info.loan.id;
		loan.as_lender = info.loan.lender == id;
		loan.counterparty = loan.as_lender ? info.loan.borrower : info.loan.lender;
		loan.principal = info.loan.principal;
		loan.arrears = info.loan.arrears;
		loan.rate = info.loan.rate;
		loan.months_to_maturity = GetMonthsUntil(info.loan.maturity);
		credit.loans.push_back(loan);
	}
	for (const LoanOfferInfo &info : GetLoanOffers(id)) {
		credit.offers.push_back({info.id, info.from, info.to, info.proposal.by_lender, info.proposal.terms, info.accept_refusal});
	}
	for (const LienInfo &info : GetCompanyLiens(id)) {
		if (info.lien.owner != id || info.lien.creditor.kind != CreditorKind::Bank || info.lien.asset.kind != AssetKind::Shares) continue;
		credit.liens.push_back({info.lien.id, info.lien.creditor.lender, info.lien.asset.issuer, ShareCount{info.lien.asset.quantity}, info.release_refusal});
	}
}

/**
 * Describe the market for control as a company sees it: open auctions of shares, open tender offers and
 * companies in liquidation for sale.
 * @param id The company.
 * @param credit The credit position to fill in.
 */
static void GatherMarketForControl(CompanyID id, DirectorCredit &credit)
{
	for (const AuctionInfo &info : GetAuctions(id)) {
		if (info.asset.kind != AssetKind::Shares) continue;
		credit.auctions.push_back({info.id, info.asset.issuer, ShareCount{info.asset.quantity}, info.stake, info.reserve, info.value_now, info.own_bid, info.bid_refusal});
	}
	for (const TenderOfferInfo &info : GetTenderOffers(id)) {
		DirectorTenderOffer offer;
		offer.id = info.offer.id;
		offer.bidder = info.offer.bidder;
		offer.target = info.offer.target;
		offer.price = info.offer.price;
		offer.sought = info.offer.sought;
		offer.condition = info.offer.condition;
		offer.best = info.best;
		offer.raises_left = info.raises_left;
		offer.success_chance = info.success_chance;
		offer.months_left = static_cast<uint8_t>(std::min<uint>(info.months_left, UINT8_MAX));
		offer.market_price = info.market_price;
		offer.fair_value = info.fair_value;
		offer.bidder_stake = info.bidder_stake;
		offer.stake_if_filled = info.stake_if_filled;
		offer.viewer_free = info.viewer_free;
		offer.viewer_tendered = info.viewer_tendered;
		offer.lender = info.offer.lender;
		credit.tenders_open.push_back(offer);
	}
	for (const CompanyForSale &sale : GetCompaniesForSale(id)) {
		credit.for_sale.push_back({sale.company, sale.price, sale.asked && sale.refusal == INVALID_STRING_ID});
	}
}

/**
 * Describe a company's credit position: its banks, rating and balance sheet, its instruments, the market
 * for control, and its standing with the court.
 * @param c The company.
 * @return The credit position; only DirectorCredit::banking (false) without banking.
 */
DirectorCredit GatherDirectorCredit(const Company *c)
{
	DirectorCredit credit;
	const CompanyID id = c->index;
	credit.tenders = AreTenderOffersEnabled();
	credit.banking = IsBankingEnabled();
	if (credit.tenders) GatherMarketForControl(id, credit);
	if (!credit.banking) return credit;
	credit.company_loans = AreCompanyLoansEnabled();
	credit.base_rate = GetBaseInterestRate();
	const CompanyBalanceSheet sheet = GetCompanyBalanceSheet(id, StockQueryBasis::Now);
	const BalanceSheetSummary summary = GetBalanceSheetSummary(sheet);
	credit.grade = GetCompanyCreditGrade(id);
	credit.asset_value = summary.asset_value;
	credit.ebit = summary.ebit;
	credit.vehicles = sheet.vehicles;
	credit.annual_interest = summary.annual_interest_cost;
	for (const Lender lender : {Lender::CrownSavings, Lender::UnionCommercial, Lender::MeridianCapital}) credit.banks[to_underlying(lender)] = GatherBank(c, lender);
	GatherInstruments(id, credit);
	credit.distress = GatherDistress(id);
	return credit;
}

/**
 * Describe the credit side of another company as a director sees it: its rating, debt and asset value, the
 * cheapest bank that lends to it, its standing with the court, whether it is in play, and what it owes the
 * director's company.
 * @param self The director's company.
 * @param c The other company.
 * @param credit The director's own credit position (its loans).
 * @param rival The description to fill in.
 */
static void GatherRivalCredit(CompanyID self, const Company *c, const DirectorCredit &credit, DirectorRival &rival)
{
	const CompanyID id = c->index;
	rival.max_loan = c->GetMaxLoan();
	rival.crown_loan = c->current_loan;
	rival.in_play = IsCompanyInTender(id);
	rival.cooling_off = GetTenderCooldownEnd(self, id) > TimerGameEconomy::date;
	if (!credit.banking) return;
	rival.grade = GetCompanyCreditGrade(id);
	rival.bank_debt = GetCompanyBankDebt(id);
	rival.in_arrears = IsCompanyInArrears(id);
	rival.rung = GetInsolvencyStatus(id, StockQueryBasis::LastValuation).rung;
	const BalanceSheetSummary summary = GetBalanceSheetSummary(GetCompanyBalanceSheet(id, StockQueryBasis::LastValuation));
	rival.asset_value = summary.asset_value;
	rival.debt_ratio = summary.asset_value > 0 ? MulDivSaturating(static_cast<int64_t>(summary.total_debt), BASIS_POINTS_PER_UNIT, static_cast<int64_t>(summary.asset_value), Rounding::Up) : (summary.total_debt > 0 ? INT64_MAX : 0);
	for (const Lender lender : {Lender::UnionCommercial, Lender::MeridianCapital}) {
		const BankFacilityTerms terms = GetBankFacilityTerms(id, lender, StockQueryBasis::LastValuation);
		if (terms.drawn > 0 && (rival.debt_rate == 0 || terms.rate_now.total < rival.debt_rate)) rival.debt_rate = terms.rate_now.total;
		if (terms.draw_refusal != BankRefusal::None || terms.available <= 0) continue;
		if (rival.bank_rate == 0 || terms.rate_now.total < rival.bank_rate) rival.bank_rate = terms.rate_now.total;
	}
	for (const DirectorCompanyLoan &loan : credit.loans) {
		if (loan.as_lender && loan.counterparty == id) rival.lent += loan.principal;
	}
	if (rival.held > 0) rival.pledged = GetHoldingPledgeStatus(self, id).pledged;
}

/**
 * Find what another company could pledge for a loan: its largest holding (by market value) of a third
 * company, below #DIRECTOR_SECURITY_MAX_STAKE, and how much of it is free of pledges.
 * @param self The director's company (its own shares are no security for its loan).
 * @param holder The other company.
 * @param registers Every company's shareholders, by company.
 * @param rival The description to fill in.
 */
static void GatherRivalSecurity(CompanyID self, CompanyID holder, const std::array<StockShareholders, MAX_COMPANIES> &registers, DirectorRival &rival)
{
	Money best = 0;
	for (const Company *issuer : Company::Iterate()) {
		const CompanyID id = issuer->index;
		if (id == self || id == holder) continue;
		const StockShareholders &register_of = registers[id.base()];
		const ShareCount held = register_of.companies[holder.base()];
		if (held <= 0 || GetStockStakeShare(held, register_of.total) >= DIRECTOR_SECURITY_MAX_STAKE) continue;
		const SharePrice price = GetStockQuote(id).price;
		const Money value = GetSharesValue(held, price, Rounding::Down);
		if (value <= best) continue;
		best = value;
		rival.security_issuer = id;
		rival.security_price = price;
	}
	if (rival.security_issuer != CompanyID::Invalid()) rival.security_free = GetHoldingPledgeStatus(holder, rival.security_issuer).free;
}

/**
 * Describe another company as a director sees it.
 * @param self The director's company.
 * @param c The other company.
 * @param credit The director's own credit position.
 * @param registers Every company's shareholders, by company.
 * @return What the director sees of it.
 */
static DirectorRival GatherRival(CompanyID self, const Company *c, const DirectorCredit &credit, const std::array<StockShareholders, MAX_COMPANIES> &registers)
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
	GatherRivalCredit(self, c, credit, rival);
	if (credit.banking) GatherRivalSecurity(self, id, registers, rival);
	if (!rival.listed) return rival;

	rival.buy_max = GetRangeMax(GetStockTradeRange(self, StockTradeAction::Buy, id));
	if (rival.held > 0) rival.sell_max = GetRangeMax(GetStockTradeRange(self, StockTradeAction::Sell, id));
	const ShareCount toehold_missing = GetSharesForStake(rival.total_shares, DIRECTOR_TOEHOLD_STAKE) - rival.held;
	if (toehold_missing > 0) rival.toehold_cost = GetStockStakeCost(self, id, toehold_missing);
	/* A merger quote values the target from its vehicles: ask only when the director controls it. */
	if (GetStockStakeLevel(self, id) == StakeLevel::Control) {
		const StockOrderPreview merger = PreviewStockMerger(self, id, StockQueryBasis::Now);
		rival.merger_allowed = merger.quote.IsAllowed();
		rival.merger_refusal = merger.quote.refusal;
		rival.merger_cost = merger.quote.value;
		rival.merger_repayment = std::max<Money>(-merger.quote.cash - merger.quote.value, 0);
		rival.merger_target_cash = -merger.quote.cash - merger.acquirer_cash_needed;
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
 * Build everything a director decides on.
 * @param c The director's company.
 * @param state Its director.
 * @param markets The markets' quotes for the company.
 * @return The snapshot; draws one random number of the game.
 */
DirectorSnapshot BuildDirectorSnapshot(const Company *c, const DirectorState &state, const GameDirectorMarkets &markets)
{
	DirectorSnapshot snapshot;
	snapshot.personality = state.personality;
	snapshot.aggression = GetFinanceDirectorAggression();
	snapshot.board_meeting = IsBoardMonth(c->index);
	snapshot.phase = GetClimatePhase();
	snapshot.market_multiple = GetMarketPriceEarningsMultiple();
	snapshot.own = GatherDirectorOwnCompany(c, markets.GetCapitalQuotes());
	snapshot.credit = GatherDirectorCredit(c);
	std::array<StockShareholders, MAX_COMPANIES> registers{};
	for (const Company *other : Company::Iterate()) registers[other->index.base()] = GetStockShareholders(other->index);
	for (const Company *other : Company::Iterate()) {
		if (other->index != c->index) snapshot.rivals.push_back(GatherRival(c->index, other, snapshot.credit, registers));
	}
	snapshot.memory = state.memory;
	snapshot.random = Random();
	return snapshot;
}
