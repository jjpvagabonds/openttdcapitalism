/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file tender_book.cpp The book of tender offers: launch, raise, withdraw, tender, the contest and the close. */

#include "../stdafx.h"
#include "credit_calc.h"
#include "stock_calc.h"
#include "tender_book.h"

#include "../safeguards.h"

/**
 * Add a bank settlement to a tender settlement.
 * @param settlement The tender settlement.
 * @param bank The bank settlement.
 */
static void AppendBank(TenderSettlement &settlement, const BankSettlement &bank)
{
	settlement.debt.bank.flows.insert(settlement.debt.bank.flows.end(), bank.flows.begin(), bank.flows.end());
	settlement.debt.bank.events.insert(settlement.debt.bank.events.end(), bank.events.begin(), bank.events.end());
}

/**
 * Add a stock settlement to a tender settlement.
 * @param settlement The tender settlement.
 * @param stock The stock settlement.
 */
static void AppendStock(TenderSettlement &settlement, const StockSettlement &stock)
{
	settlement.stock.flows.insert(settlement.stock.flows.end(), stock.flows.begin(), stock.flows.end());
	settlement.stock.stake_changes.insert(settlement.stock.stake_changes.end(), stock.stake_changes.begin(), stock.stake_changes.end());
}

/**
 * Get the court order a company is under.
 * @param company The company.
 * @param banks The credit market, which keeps the court orders.
 * @return The order; none for a company the banks do not know.
 */
static CourtRestriction GetTenderCourt(CompanyID company, const CreditMarket &banks)
{
	return banks.HasCompany(company) ? banks.Get(company).record.court : CourtRestriction::None;
}

/**
 * Get a company's figures as they are after the cash flows of a settlement that are not booked yet.
 * @param company The company.
 * @param env The game.
 * @param settlement The settlement so far.
 * @return The figures.
 */
CompanyAccounts GetTenderAccountsAfter(CompanyID company, const DebtEnvironment &env, const TenderSettlement &settlement)
{
	CompanyAccounts accounts = env.GetAccounts(company);
	for (const StockCashFlow &flow : settlement.stock.flows) {
		if (flow.party == StockParty::Company && flow.company == company) ApplyCashToCompanyAccounts(accounts, flow.amount);
	}
	for (const BankCashFlow &flow : settlement.debt.bank.flows) {
		if (flow.company == company) ApplyCashToCompanyAccounts(accounts, flow.amount);
	}
	for (const DebtCashFlow &flow : settlement.debt.flows) {
		if (flow.party == DebtParty::Company && flow.company == company) ApplyCashToCompanyAccounts(accounts, flow.amount);
	}
	for (const TenderCashFlow &flow : settlement.flows) {
		if (flow.party == TenderParty::Company && flow.company == company) ApplyCashToCompanyAccounts(accounts, flow.amount);
	}
	return accounts;
}

/** Drop every offer and cooldown. */
void TenderBook::Clear()
{
	this->offers.clear();
	this->cooldowns.clear();
	this->results.clear();
	this->next_id = 1;
}

/**
 * Keep the ends of offers in the record of recent takeovers: the newest #TENDER_RESULTS_KEPT, oldest first.
 * @param events The events of a settlement; those that end an offer are kept.
 * @param today The day they happened.
 */
void TenderBook::RecordResults(std::span<const TenderEvent> events, TimerGameEconomy::Date today)
{
	for (const TenderEvent &event : events) {
		switch (event.kind) {
			case TenderEventKind::Succeeded:
			case TenderEventKind::ConditionFailed:
			case TenderEventKind::Outbid:
			case TenderEventKind::Withdrawn:
			case TenderEventKind::Void:
				break;
			default:
				continue;
		}
		TenderResult result;
		result.offer = event.offer;
		result.kind = event.kind;
		result.bidder = event.bidder;
		result.target = event.target;
		result.price = event.price;
		if (event.kind == TenderEventKind::Succeeded) result.bought = event.shares;
		result.tendered = event.public_tendered + event.companies_tendered;
		result.condition = event.condition;
		result.stake_after = event.stake_after;
		result.amount = event.amount;
		result.ended = today;
		this->results.push_back(result);
	}
	if (this->results.size() > TENDER_RESULTS_KEPT) this->results.erase(this->results.begin(), this->results.end() - TENDER_RESULTS_KEPT);
}

/**
 * Find an open offer.
 * @param id The offer.
 * @return The offer, or nullptr when no such offer is open.
 */
const TenderOffer *TenderBook::Find(uint32_t id) const
{
	for (const TenderOffer &offer : this->offers) {
		if (offer.id == id) return &offer;
	}
	return nullptr;
}

/**
 * Find an open offer for changing it.
 * @param id The offer.
 * @return The offer, or nullptr when no such offer is open.
 */
TenderOffer *TenderBook::FindMutable(uint32_t id)
{
	for (TenderOffer &offer : this->offers) {
		if (offer.id == id) return &offer;
	}
	return nullptr;
}

/**
 * Get the open offers for a company.
 * @param target The company.
 * @return The offers, in the order of their numbers.
 */
std::vector<const TenderOffer *> TenderBook::ForTarget(CompanyID target) const
{
	std::vector<const TenderOffer *> found;
	for (const TenderOffer &offer : this->offers) {
		if (offer.target == target) found.push_back(&offer);
	}
	return found;
}

/**
 * Check whether a company is in play: an offer for its shares is open.
 * @param target The company.
 * @return True while an offer is open.
 */
bool TenderBook::IsInPlay(CompanyID target) const
{
	return std::ranges::any_of(this->offers, [target](const TenderOffer &offer) { return offer.target == target; });
}

/**
 * Find a bidder's open offer for a target.
 * @param bidder The bidder.
 * @param target The target.
 * @return The offer, or nullptr.
 */
const TenderOffer *TenderBook::FindBidFor(CompanyID bidder, CompanyID target) const
{
	for (const TenderOffer &offer : this->offers) {
		if (offer.bidder == bidder && offer.target == target) return &offer;
	}
	return nullptr;
}

/**
 * Get the best price an open offer for a company pays.
 * @param target The company.
 * @param excluded An offer not to count (the one being raised or withdrawn); zero for none.
 * @return The best price; zero without an offer.
 */
SharePrice TenderBook::GetBestPrice(CompanyID target, uint32_t excluded) const
{
	SharePrice best{0};
	for (const TenderOffer &offer : this->offers) {
		if (offer.target == target && offer.id != excluded) best = std::max(best, offer.price);
	}
	return best;
}

/**
 * Count a company's open offers.
 * @param bidder The company.
 * @return The number.
 */
size_t TenderBook::CountOffersBy(CompanyID bidder) const
{
	return static_cast<size_t>(std::ranges::count(this->offers, bidder, &TenderOffer::bidder));
}

/**
 * Get the cash a company holds in escrow for its open offers: it stays in its accounts, but it may not
 * spend it on anything else.
 * @param bidder The company.
 * @return The escrow.
 */
Money TenderBook::GetEscrow(CompanyID bidder) const
{
	Money escrow = 0;
	for (const TenderOffer &offer : this->offers) {
		if (offer.bidder == bidder) escrow += offer.escrow;
	}
	return escrow;
}

/**
 * Get the lending value each bank counts for the shares a company's open offers will buy: the bank that
 * finances an offer lends against them as if they were pledged (CompanyAccounts::committed_collateral).
 * @param bidder The company.
 * @return The lending value by bank.
 */
std::array<Money, LENDER_COUNT> TenderBook::GetCommittedCollateral(CompanyID bidder) const
{
	std::array<Money, LENDER_COUNT> collateral{};
	for (const TenderOffer &offer : this->offers) {
		if (offer.bidder == bidder && IsValidLender(offer.lender)) collateral[to_underlying(offer.lender)] += offer.collateral;
	}
	return collateral;
}

/**
 * Check whether a bidder waits after a failed offer before it may bid for a target again.
 * @param bidder The bidder.
 * @param target The target.
 * @param today Today.
 * @return True while it waits.
 */
bool TenderBook::IsCoolingOff(CompanyID bidder, CompanyID target, TimerGameEconomy::Date today) const
{
	return today < this->GetCooldownEnd(bidder, target);
}

/**
 * Get the first day a bidder may bid for a target again.
 * @param bidder The bidder.
 * @param target The target.
 * @return The day; zero when it need not wait.
 */
TimerGameEconomy::Date TenderBook::GetCooldownEnd(CompanyID bidder, CompanyID target) const
{
	TimerGameEconomy::Date until{};
	for (const TenderCooldown &cooldown : this->cooldowns) {
		if (cooldown.bidder == bidder && cooldown.target == target) until = std::max(until, cooldown.until);
	}
	return until;
}

/**
 * Get the shares of a company a holder may tender: its holding less what it pledged (or a creditor seized).
 * @param holder The holder.
 * @param target The company.
 * @param models The models.
 * @return The shares; never negative.
 */
ShareCount TenderBook::GetFreeShares(CompanyID holder, CompanyID target, const TenderModels &models) const
{
	if (!models.stock.HasCompany(target) || holder >= MAX_COMPANIES) return ShareCount{0};
	const ShareCount held = models.stock.Get(target).holdings[holder];
	const ShareCount pledged{models.debt.liens.GetPledged(holder, {AssetKind::Shares, target, 0})};
	return std::max(held - pledged, ShareCount{0});
}

/**
 * Get what the public's decision to tender to an offer for a company at a price depends on.
 * @param target The company; must be registered.
 * @param price The offer's price.
 * @param models The models.
 * @return The inputs.
 */
TenderAcceptanceInputs TenderBook::GetAcceptanceInputs(CompanyID target, SharePrice price, const TenderModels &models) const
{
	const StockIssuer &issuer = models.stock.Get(target);
	TenderAcceptanceInputs inputs;
	inputs.offer_price = price;
	inputs.market_price = issuer.GetUndisturbedPrice();
	inputs.fair_value = issuer.valuation.fair_value;
	inputs.dividend_bonus = GetDividendRecordAdjustment(issuer.dividend_record);
	inputs.credit_adjustment = models.banks.HasCompany(target) ? GetCreditValuationAdjustment(models.banks.Get(target).record.grade) : BASIS_POINTS_NONE;
	return inputs;
}

/**
 * Get the highest price an offer for a company may name now: the price at which the whole float is
 * expected to tender (GetTenderFullAcceptancePrice() of the public's reservation price). More buys no
 * shares; it only hands money to whoever tenders, which would make an offer between friends a gift that
 * nothing caps (a bidder about to default paying its creditors' money to a friend's holding). When the
 * lowest price allowed is higher (the step over a rival), that step is allowed: a contest is never stuck.
 * @param target The company; must be registered.
 * @param min_price The lowest price allowed now.
 * @param models The models.
 * @return The highest price; never below the lowest one.
 */
SharePrice TenderBook::GetMaximumPrice(CompanyID target, SharePrice min_price, const TenderModels &models) const
{
	const SharePrice reservation = EstimatePublicAcceptance(this->GetAcceptanceInputs(target, min_price, models)).reservation_price;
	return std::max(min_price, GetTenderFullAcceptancePrice(reservation));
}

/**
 * Get what decides whether an offer succeeds at its close as things stand: the public float and its
 * expected acceptance, what the holders tendered (as far as they still hold it free of pledges), the
 * bidder's holding and the condition.
 * @param offer The offer; its target must be registered.
 * @param models The models.
 * @return The inputs.
 */
TenderOutcomeInputs TenderBook::GetOutcomeInputs(const TenderOffer &offer, const TenderModels &models) const
{
	const StockIssuer &issuer = models.stock.Get(offer.target);
	TenderOutcomeInputs inputs;
	inputs.public_float = issuer.public_shares;
	for (CompanyID holder = CompanyID::Begin(); holder < MAX_COMPANIES; ++holder) {
		if (holder == offer.bidder || offer.tendered[holder] <= 0) continue;
		inputs.companies_tendered += std::min(offer.tendered[holder], this->GetFreeShares(holder, offer.target, models));
	}
	inputs.held = issuer.holdings[offer.bidder];
	inputs.total_shares = issuer.total_shares;
	inputs.sought = offer.sought;
	inputs.condition = offer.condition;
	inputs.expected = GetPublicAcceptance(this->GetAcceptanceInputs(offer.target, offer.price, models));
	return inputs;
}

/**
 * Get the chance an offer succeeds at its close as things stand (GetTenderSuccessChance()).
 * @param offer The offer.
 * @param models The models.
 * @return The chance.
 */
BasisPoints TenderBook::GetSuccessChance(const TenderOffer &offer, const TenderModels &models) const
{
	return GetTenderSuccessChance(this->GetOutcomeInputs(offer, models));
}

/**
 * Let the market price a company by the best open offer for it (StockMarket::SetBidSupport()): towards
 * the offer's price by its chance of success and the share of a tendered holding it buys; back to the
 * undisturbed price when no offer is open.
 * @param target The company.
 * @param models The models.
 */
void TenderBook::UpdateBidSupport(CompanyID target, TenderModels &models) const
{
	if (!models.stock.HasCompany(target)) return;
	const TenderOffer *best = nullptr;
	for (const TenderOffer *offer : this->ForTarget(target)) {
		if (best == nullptr || offer->price > best->price) best = offer;
	}
	if (best == nullptr) {
		models.stock.SetBidSupport(target, SharePrice{0}, BASIS_POINTS_NONE);
		return;
	}
	const TenderOutcomeInputs inputs = this->GetOutcomeInputs(*best, models);
	models.stock.SetBidSupport(target, best->price, GetBidSupportWeight(GetTenderSuccessChance(inputs), GetTenderFillRatio(inputs)));
}

/**
 * Get the day the offers for a target close after a launch or a raise today: about three months after
 * the first launch; a rival offer or a raise keeps every offer for the target open long enough to be
 * answered, but never beyond the contest's last day, so nobody can stall it.
 * @param target The target.
 * @param context The date and the calendar.
 * @return The closing day (the first of a month).
 */
TimerGameEconomy::Date TenderBook::GetClosingDay(CompanyID target, const CreditContext &context) const
{
	assert(context.month_start != nullptr);
	const std::vector<const TenderOffer *> open = this->ForTarget(target);
	if (open.empty()) return context.month_start(context.today, TENDER_OFFER_MONTHS);
	TimerGameEconomy::Date current = open.front()->closes;
	TimerGameEconomy::Date first = open.front()->launched;
	for (const TenderOffer *offer : open) {
		current = std::max(current, offer->closes);
		first = std::min(first, offer->launched);
	}
	const TimerGameEconomy::Date answer = context.month_start(context.today, TENDER_ANSWER_MONTHS);
	const TimerGameEconomy::Date last = context.month_start(first, TENDER_CONTEST_MAX_MONTHS);
	return std::max(current, std::min(answer, last));
}

/**
 * Set the closing day of every open offer for a target: they close together.
 * @param target The target.
 * @param closes The day.
 */
void TenderBook::SetClosingDay(CompanyID target, TimerGameEconomy::Date closes)
{
	for (TenderOffer &offer : this->offers) {
		if (offer.target == target) offer.closes = closes;
	}
}

/**
 * Check whether a company may bid: not under a court order, not in arrears with any creditor.
 * @param bidder The company.
 * @param models The models.
 * @param env The game.
 * @return TenderRefusal::None, or why it may not.
 */
TenderRefusal TenderBook::CheckBidder(CompanyID bidder, const TenderModels &models, const DebtEnvironment &env) const
{
	if (GetTenderCourt(bidder, models.banks) != CourtRestriction::None) return TenderRefusal::CourtOrder;
	if (models.banks.HasCompany(bidder) && (models.debt.IsInArrears(bidder, models.banks) || GetCrownOverdraftArrears(env.GetAccounts(bidder)) > 0)) return TenderRefusal::InArrears;
	return TenderRefusal::None;
}

/**
 * Check and price the financing of a launch or a raise: what the bank lends against the shares the offer
 * will buy, and whether the cash covers the rest of the escrow and the fee. The bank counts the shares
 * sought, at the market price without any offer, as if pledged, up to what it lends for the offer: it
 * lends against the shares it will receive, never more.
 * @param bidder The bidder.
 * @param request The action (lender and amount to borrow).
 * @param shares The shares sought after the action.
 * @param collateral_before The lending value the bank counted for the offer before (a raise); zero for a launch.
 * @param borrowed_before What the bank lent for the offer before (a raise); zero for a launch.
 * @param escrow_added Cash the action adds to the escrow.
 * @param models The models.
 * @param env The game.
 * @param context The climate and the date.
 * @param quote The quote to fill in (borrow, limit, collateral, cash); its fee must be set.
 * @return TenderRefusal::None, or why the financing does not stand.
 */
TenderRefusal TenderBook::QuoteFinancing(CompanyID bidder, const TenderRequest &request, ShareCount shares, Money collateral_before, Money borrowed_before, Money escrow_added, const TenderModels &models, const DebtEnvironment &env, const CreditContext &context, TenderQuote &quote) const
{
	if (request.borrow < 0 || request.borrow > escrow_added) return TenderRefusal::InvalidAmount;
	quote.borrow = request.borrow;
	if (request.lender != Lender::End) {
		if (!IsValidLender(request.lender) || GetLenderProfile(request.lender).collateral_advance <= BASIS_POINTS_NONE) return TenderRefusal::NoPledgesTaken;
		const LenderProfile &profile = GetLenderProfile(request.lender);
		const Money lending_value = GetCollateralLendingValue(profile, GetSharesValue(shares, models.stock.Get(request.target).GetUndisturbedPrice(), Rounding::Down));
		CompanyAccounts accounts = env.GetAccounts(bidder);
		/* The most the bank would lend: as if every share sought were pledged. */
		CompanyAccounts most = accounts;
		most.collateral[to_underlying(request.lender)] += std::max<Money>(lending_value - collateral_before, 0);
		const BankFacilityTerms terms = models.banks.GetFacilityTerms(bidder, request.lender, most, context);
		quote.borrow_limit = terms.draw_refusal == BankRefusal::None ? std::max<Money>(terms.available, 0) : Money{0};
		quote.collateral = std::min(lending_value, borrowed_before + request.borrow);
		if (request.borrow > 0) {
			accounts.collateral[to_underlying(request.lender)] += std::max<Money>(quote.collateral - collateral_before, 0);
			BankRequest draw;
			draw.company = bidder;
			draw.lender = request.lender;
			draw.action = BankAction::Draw;
			draw.amount = request.borrow;
			draw.accounts = accounts;
			draw.context = context;
			const BankQuote bank = models.banks.Quote(draw);
			if (!bank.IsAllowed()) {
				quote.bank_refusal = bank.refusal;
				return TenderRefusal::FinancingRefused;
			}
		}
	} else if (request.borrow != 0) {
		return TenderRefusal::InvalidAmount;
	}
	quote.cash_needed = escrow_added + quote.fee - request.borrow;
	quote.cash_available = env.GetAvailableCash(bidder);
	if (quote.cash_available < quote.cash_needed) return TenderRefusal::NotEnoughCash;
	return TenderRefusal::None;
}

/**
 * Check and price a tender action.
 * @param request The action.
 * @param models The models.
 * @param env The game.
 * @param context The climate, the date and the calendar.
 * @return The quote.
 */
TenderQuote TenderBook::Quote(const TenderRequest &request, const TenderModels &models, const DebtEnvironment &env, const CreditContext &context) const
{
	if (!env.IsCompany(request.actor) || !models.stock.HasCompany(request.actor)) return TenderQuote::Refused(TenderRefusal::InvalidCompany);
	switch (request.action) {
		case TenderAction::Launch: return this->QuoteLaunch(request, models, env, context);
		case TenderAction::Raise: return this->QuoteRaise(request, models, env, context);
		case TenderAction::Withdraw: return this->QuoteWithdraw(request, models);
		case TenderAction::Tender:
		case TenderAction::Untender: return this->QuoteTender(request, models);
		default: return TenderQuote::Refused(TenderRefusal::InvalidAction);
	}
}

/**
 * Quote a launch: a holder of a quarter of the target's shares (or anyone, once the target is in play)
 * offers a price at the minimum premium over the market (and the step over the best rival) for shares
 * the public and the other holders own, with an optional condition, financed in full.
 * @param request The launch.
 * @param models The models.
 * @param env The game.
 * @param context The climate, the date and the calendar.
 * @return The quote.
 */
TenderQuote TenderBook::QuoteLaunch(const TenderRequest &request, const TenderModels &models, const DebtEnvironment &env, const CreditContext &context) const
{
	const CompanyID bidder = request.actor;
	const CompanyID target = request.target;
	if (!env.IsCompany(target) || !models.stock.HasCompany(target)) return TenderQuote::Refused(TenderRefusal::InvalidCompany);
	if (bidder == target) return TenderQuote::Refused(TenderRefusal::OwnCompany);
	const StockIssuer &issuer = models.stock.Get(target);
	if (!issuer.listed) return TenderQuote::Refused(TenderRefusal::NotListed);
	if (GetTenderCourt(target, models.banks) == CourtRestriction::Proceedings) return TenderQuote::Refused(TenderRefusal::TargetInCourt);
	const TenderRefusal bidder_refusal = this->CheckBidder(bidder, models, env);
	if (bidder_refusal != TenderRefusal::None) return TenderQuote::Refused(bidder_refusal);
	if (this->FindBidFor(bidder, target) != nullptr) return TenderQuote::Refused(TenderRefusal::AlreadyBidding);
	if (this->CountOffersBy(bidder) >= TENDER_MAX_OFFERS_PER_BIDDER) return TenderQuote::Refused(TenderRefusal::TooManyOffers);
	if (this->IsCoolingOff(bidder, target, context.today)) return TenderQuote::Refused(TenderRefusal::CoolingOff);

	const bool in_play = this->IsInPlay(target);
	const ShareCount held = issuer.holdings[bidder];
	if (!in_play && GetStakeLevel(held, issuer.total_shares) < TENDER_MIN_STAKE_LEVEL) return TenderQuote::Refused(TenderRefusal::StakeTooSmall);

	TenderQuote quote;
	quote.market_price = issuer.GetUndisturbedPrice();
	quote.best_rival_price = this->GetBestPrice(target);
	quote.min_price = GetTenderMinimumPrice(quote.market_price, quote.best_rival_price);
	quote.max_price = this->GetMaximumPrice(target, quote.min_price, models);
	quote.available = issuer.public_shares + issuer.GetSharesHeldByCompanies() - held;
	quote.shares = request.shares;
	if (request.price <= 0 || request.price > STOCK_MAX_PRICE || request.shares <= 0) return TenderQuote::Refused(TenderRefusal::InvalidAmount);
	if (request.condition < 0 || request.condition >= BASIS_POINTS_FULL) return TenderQuote::Refused(TenderRefusal::InvalidAmount);
	if (request.price < quote.min_price) {
		quote.refusal = in_play && request.price >= GetTenderMinimumPrice(quote.market_price, SharePrice{0}) ? TenderRefusal::BelowRivalOffer : TenderRefusal::PriceTooLow;
		return quote;
	}
	if (request.price > quote.max_price) {
		quote.refusal = TenderRefusal::PriceTooHigh;
		return quote;
	}
	if (request.shares > quote.available) {
		quote.refusal = TenderRefusal::TooManyShares;
		return quote;
	}
	if (request.shares < GetTenderMinimumSought(issuer.total_shares, quote.available)) {
		quote.refusal = TenderRefusal::TooFewShares;
		return quote;
	}
	if (!IsTenderConditionReachable(held, request.shares, issuer.total_shares, request.condition)) {
		quote.refusal = TenderRefusal::ConditionUnreachable;
		return quote;
	}

	quote.consideration = GetTenderConsideration(request.price, request.shares);
	quote.escrow_added = quote.consideration;
	quote.fee = GetTenderAdviserFee(quote.consideration);
	quote.failure_cost = GetTenderFailureCost(quote.consideration);
	quote.closes = this->GetClosingDay(target, context);
	quote.refusal = this->QuoteFinancing(bidder, request, request.shares, 0, 0, quote.escrow_added, models, env, context, quote);
	return quote;
}

/**
 * Quote a raise: the bidder improves its open offer (price, shares sought, condition) and may worsen none
 * of them; a new price beats both its old one and the best rival's by the minimum step. The extra escrow
 * is financed in full like a launch; the bank that financed the offer may lend more.
 * @param request The raise.
 * @param models The models.
 * @param env The game.
 * @param context The climate, the date and the calendar.
 * @return The quote.
 */
TenderQuote TenderBook::QuoteRaise(const TenderRequest &request, const TenderModels &models, const DebtEnvironment &env, const CreditContext &context) const
{
	const TenderOffer *offer = this->Find(request.offer);
	if (offer == nullptr) return TenderQuote::Refused(TenderRefusal::UnknownOffer);
	if (offer->bidder != request.actor) return TenderQuote::Refused(TenderRefusal::NotBidder);
	if (!models.stock.HasCompany(offer->target)) return TenderQuote::Refused(TenderRefusal::InvalidCompany);
	const TenderRefusal bidder_refusal = this->CheckBidder(request.actor, models, env);
	if (bidder_refusal != TenderRefusal::None) return TenderQuote::Refused(bidder_refusal);
	if (offer->raises >= TENDER_MAX_RAISES) return TenderQuote::Refused(TenderRefusal::NoRaisesLeft);
	if (request.price <= 0 || request.price > STOCK_MAX_PRICE || request.shares <= 0 || request.condition < 0 || request.condition >= BASIS_POINTS_FULL) return TenderQuote::Refused(TenderRefusal::InvalidAmount);

	const StockIssuer &issuer = models.stock.Get(offer->target);
	const ShareCount held = issuer.holdings[offer->bidder];
	TenderQuote quote;
	quote.market_price = issuer.GetUndisturbedPrice();
	quote.best_rival_price = this->GetBestPrice(offer->target, offer->id);
	quote.min_price = ClampSharePrice(ScaleSharePrice(std::max(offer->price, quote.best_rival_price), BASIS_POINTS_FULL + TENDER_MIN_STEP, Rounding::Up));
	quote.max_price = this->GetMaximumPrice(offer->target, quote.min_price, models);
	quote.available = issuer.public_shares + issuer.GetSharesHeldByCompanies() - held;
	quote.shares = request.shares;

	const bool better_price = request.price > offer->price;
	const bool better_shares = request.shares > offer->sought;
	const bool better_condition = request.condition < offer->condition;
	if (request.price < offer->price || request.shares < offer->sought || request.condition > offer->condition || (!better_price && !better_shares && !better_condition)) {
		quote.refusal = TenderRefusal::NotBetter;
		return quote;
	}
	if (better_price && request.price < quote.min_price) {
		quote.refusal = quote.best_rival_price >= offer->price ? TenderRefusal::BelowRivalOffer : TenderRefusal::NotBetter;
		return quote;
	}
	if (better_price && request.price > quote.max_price) {
		quote.refusal = TenderRefusal::PriceTooHigh;
		return quote;
	}
	if (request.shares > quote.available) {
		quote.refusal = TenderRefusal::TooManyShares;
		return quote;
	}
	if (!IsTenderConditionReachable(held, request.shares, issuer.total_shares, request.condition)) {
		quote.refusal = TenderRefusal::ConditionUnreachable;
		return quote;
	}

	/* One bank finances an offer: the one chosen at the launch, or one chosen now. */
	TenderRequest financing = request;
	financing.target = offer->target;
	if (offer->lender != Lender::End) {
		if (request.lender != Lender::End && request.lender != offer->lender) {
			quote.refusal = TenderRefusal::InvalidAmount;
			return quote;
		}
		financing.lender = offer->lender;
	}
	quote.consideration = GetTenderConsideration(request.price, request.shares);
	quote.escrow_added = std::max<Money>(quote.consideration - offer->escrow, 0);
	quote.fee = GetTenderAdviserFee(quote.escrow_added);
	quote.failure_cost = GetTenderFailureCost(quote.consideration);
	quote.closes = this->GetClosingDay(offer->target, context);
	quote.refusal = this->QuoteFinancing(request.actor, financing, request.shares, offer->collateral, offer->borrowed, quote.escrow_added, models, env, context, quote);
	return quote;
}

/**
 * Quote a withdrawal: an offer is binding (a bid cannot be a free bluff), but a bidder a rival has outbid
 * may step aside before the close; it pays the cost of a failed offer and waits before bidding again.
 * @param request The withdrawal.
 * @param models The models.
 * @return The quote.
 */
TenderQuote TenderBook::QuoteWithdraw(const TenderRequest &request, [[maybe_unused]] const TenderModels &models) const
{
	const TenderOffer *offer = this->Find(request.offer);
	if (offer == nullptr) return TenderQuote::Refused(TenderRefusal::UnknownOffer);
	if (offer->bidder != request.actor) return TenderQuote::Refused(TenderRefusal::NotBidder);
	TenderQuote quote;
	quote.best_rival_price = this->GetBestPrice(offer->target, offer->id);
	quote.consideration = offer->escrow;
	quote.failure_cost = GetTenderFailureCost(offer->escrow);
	if (quote.best_rival_price <= offer->price) quote.refusal = TenderRefusal::WithdrawalNotAllowed;
	return quote;
}

/**
 * Quote a tender or its withdrawal by a holder of the target's shares. A holder tenders what it holds
 * free of pledges (pledged shares belong to the creditor's security); it may take them back until the
 * close. What is tendered stays the holder's until the close.
 * @param request The action; for a tender the shares to tender in all.
 * @param models The models.
 * @return The quote.
 */
TenderQuote TenderBook::QuoteTender(const TenderRequest &request, const TenderModels &models) const
{
	const TenderOffer *offer = this->Find(request.offer);
	if (offer == nullptr) return TenderQuote::Refused(TenderRefusal::UnknownOffer);
	if (offer->bidder == request.actor) return TenderQuote::Refused(TenderRefusal::IsBidder);
	if (!models.stock.HasCompany(offer->target)) return TenderQuote::Refused(TenderRefusal::InvalidCompany);
	TenderQuote quote;
	if (request.action == TenderAction::Untender) {
		quote.shares = offer->tendered[request.actor];
		if (quote.shares <= 0) quote.refusal = TenderRefusal::NothingTendered;
		return quote;
	}
	/* A holder before the court does not dispose of its assets: the court does. */
	if (GetTenderCourt(request.actor, models.banks) == CourtRestriction::Proceedings) return TenderQuote::Refused(TenderRefusal::CourtOrder);
	if (request.shares <= 0) return TenderQuote::Refused(TenderRefusal::InvalidAmount);
	quote.shares = request.shares;
	const ShareCount held = models.stock.Get(offer->target).holdings[request.actor];
	if (held <= 0 || request.shares > held) {
		quote.refusal = TenderRefusal::NoShares;
	} else if (request.shares > this->GetFreeShares(request.actor, offer->target, models)) {
		quote.refusal = TenderRefusal::Pledged;
	}
	quote.consideration = GetSharesValue(request.shares, offer->price, Rounding::Down);
	return quote;
}

/**
 * Book the advisers' fee of a launch or a raise.
 * @param bidder The bidder.
 * @param fee The fee.
 * @param settlement The settlement to add it to.
 */
void TenderBook::PayFee(CompanyID bidder, Money fee, TenderSettlement &settlement) const
{
	if (fee <= 0) return;
	settlement.flows.push_back({TenderParty::Company, bidder, -fee});
	settlement.flows.push_back({TenderParty::Fees, CompanyID::Invalid(), fee});
}

/**
 * Draw the financing of an offer from its bank, counting the shares the offer will buy as pledged.
 * @param bidder The bidder.
 * @param lender The bank.
 * @param amount What to draw.
 * @param collateral_added The lending value the offer adds for the bank.
 * @param models The models.
 * @param env The game.
 * @param context The climate and the date.
 * @param settlement The settlement to add the draw to.
 */
void TenderBook::DrawFinancing(CompanyID bidder, Lender lender, Money amount, Money collateral_added, TenderModels &models, const DebtEnvironment &env, const CreditContext &context, TenderSettlement &settlement) const
{
	if (amount <= 0 || !IsValidLender(lender)) return;
	BankRequest draw;
	draw.company = bidder;
	draw.lender = lender;
	draw.action = BankAction::Draw;
	draw.amount = amount;
	draw.accounts = GetTenderAccountsAfter(bidder, env, settlement);
	draw.accounts.collateral[to_underlying(lender)] += std::max<Money>(collateral_added, 0);
	draw.context = context;
	AppendBank(settlement, models.banks.Execute(draw));
}

/**
 * Repay what a bank lent for an offer that no longer needs it (out of the escrow, which the offer's end
 * released). A bank that charges into the overdraft is not involved (it takes no pledges). When the cash
 * no longer covers it (running costs ate into the escrow) as much as the cash covers is repaid; the rest
 * stays an ordinary loan of the bank.
 * @param bidder The bidder.
 * @param lender The bank.
 * @param amount What to repay.
 * @param models The models.
 * @param env The game.
 * @param context The climate and the date.
 * @param settlement The settlement to add the repayment to.
 */
void TenderBook::RepayFinancing(CompanyID bidder, Lender lender, Money amount, TenderModels &models, const DebtEnvironment &env, const CreditContext &context, TenderSettlement &settlement) const
{
	if (amount <= 0 || !IsValidLender(lender) || !models.banks.HasCompany(bidder) || !env.IsCompany(bidder)) return;
	const Money drawn = models.banks.Get(bidder).facilities[to_underlying(lender)].drawn;
	BankRequest repay;
	repay.company = bidder;
	repay.lender = lender;
	repay.action = BankAction::Repay;
	repay.amount = std::min(amount, drawn);
	repay.accounts = GetTenderAccountsAfter(bidder, env, settlement);
	repay.context = context;
	for (int attempt = 0; attempt < 2 && repay.amount > 0; attempt++) {
		const BankQuote quote = models.banks.Quote(repay);
		if (quote.IsAllowed()) {
			AppendBank(settlement, models.banks.Execute(repay));
			return;
		}
		if (quote.refusal != BankRefusal::NotEnoughCash) return;
		/* Less than all of it, so that no month's interest falls due with a repayment in full. */
		repay.amount = std::min(repay.amount, std::max<Money>(repay.accounts.available_cash, 0));
		if (repay.amount >= drawn) repay.amount = drawn - 1;
	}
}

/**
 * Take an offer out of the book: it closes or ends. Its escrow is released with it.
 * @param id The offer; it must be open.
 * @return The offer.
 */
TenderOffer TenderBook::TakeOffer(uint32_t id)
{
	auto it = std::ranges::find(this->offers, id, &TenderOffer::id);
	assert(it != this->offers.end());
	TenderOffer offer = *it;
	this->offers.erase(it);
	return offer;
}

/**
 * End an offer that buys nothing (taken out of the book already): its financing is repaid from the
 * released escrow; an offer that failed by its bidder's doing costs it and makes it wait before bidding
 * for the same target again.
 * @param offer The offer.
 * @param kind Why it ends.
 * @param repay Whether the bank's financing is repaid (not for a bidder before the court: its creditors are stayed).
 * @param penalise Whether the bidder pays the cost of a failed offer and waits.
 * @param models The models.
 * @param env The game.
 * @param context The climate and the date.
 * @param settlement The settlement to add to.
 */
void TenderBook::EndOffer(const TenderOffer &offer, TenderEventKind kind, bool repay, bool penalise, TenderModels &models, const DebtEnvironment &env, const CreditContext &context, TenderSettlement &settlement)
{
	TenderEvent event{kind, offer.id, offer.bidder, offer.target, CompanyID::Invalid(), offer.price, ShareCount{0}, 0, offer.condition};
	if (penalise && env.IsCompany(offer.bidder)) {
		const Money cost = GetTenderFailureCost(offer.escrow);
		settlement.flows.push_back({TenderParty::Company, offer.bidder, -cost});
		settlement.flows.push_back({TenderParty::Fees, CompanyID::Invalid(), cost});
		event.amount = cost;
		assert(context.month_start != nullptr);
		this->cooldowns.push_back({offer.bidder, offer.target, context.month_start(context.today, TENDER_COOLDOWN_MONTHS)});
	}
	if (repay) this->RepayFinancing(offer.bidder, offer.lender, offer.borrowed, models, env, context, settlement);
	settlement.events.push_back(event);
}

/**
 * Execute a tender action exactly as quoted.
 * @param request The action; it must be allowed.
 * @param models The models.
 * @param env The game.
 * @param context The climate, the date and the calendar.
 * @return What it changed outside the book.
 */
TenderSettlement TenderBook::Execute(const TenderRequest &request, TenderModels &models, const DebtEnvironment &env, const CreditContext &context)
{
	const TenderQuote quote = this->Quote(request, models, env, context);
	TenderSettlement settlement;
	assert(quote.IsAllowed());
	if (!quote.IsAllowed()) return settlement; // Asserts are off in release builds; never execute a refused action.

	switch (request.action) {
		case TenderAction::Launch: {
			const bool contested = this->IsInPlay(request.target);
			this->DrawFinancing(request.actor, request.lender, quote.borrow, quote.collateral, models, env, context, settlement);
			this->PayFee(request.actor, quote.fee, settlement);
			TenderOffer offer;
			offer.id = this->next_id++;
			offer.bidder = request.actor;
			offer.target = request.target;
			offer.price = request.price;
			offer.sought = request.shares;
			offer.condition = request.condition;
			offer.launched = context.today;
			offer.closes = quote.closes;
			offer.escrow = quote.consideration;
			if (quote.borrow > 0) {
				offer.lender = request.lender;
				offer.borrowed = quote.borrow;
				offer.collateral = quote.collateral;
			}
			this->offers.push_back(offer);
			this->SetClosingDay(request.target, quote.closes);
			settlement.events.push_back({contested ? TenderEventKind::Contested : TenderEventKind::Launched, offer.id, offer.bidder, offer.target, CompanyID::Invalid(), offer.price, offer.sought, offer.escrow, offer.condition,
					ShareCount{0}, ShareCount{0}, BASIS_POINTS_NONE, BASIS_POINTS_NONE, quote.closes});
			this->UpdateBidSupport(request.target, models);
			break;
		}

		case TenderAction::Raise: {
			TenderOffer &offer = *this->FindMutable(request.offer);
			const Lender lender = offer.lender != Lender::End ? offer.lender : request.lender;
			const Money collateral_added = std::max<Money>(quote.collateral - offer.collateral, 0);
			const TenderOffer before = offer;
			this->DrawFinancing(request.actor, lender, quote.borrow, collateral_added, models, env, context, settlement);
			this->PayFee(request.actor, quote.fee, settlement);
			TenderOffer &raised = *this->FindMutable(before.id);
			raised.price = request.price;
			raised.sought = request.shares;
			raised.condition = request.condition;
			raised.escrow = quote.consideration;
			raised.raises++;
			if (quote.borrow > 0 || before.lender != Lender::End) {
				raised.lender = lender;
				raised.borrowed = before.borrowed + quote.borrow;
				raised.collateral = quote.collateral;
			}
			this->SetClosingDay(raised.target, quote.closes);
			settlement.events.push_back({TenderEventKind::Raised, raised.id, raised.bidder, raised.target, CompanyID::Invalid(), raised.price, raised.sought, raised.escrow, raised.condition,
					ShareCount{0}, ShareCount{0}, BASIS_POINTS_NONE, BASIS_POINTS_NONE, quote.closes});
			this->UpdateBidSupport(raised.target, models);
			break;
		}

		case TenderAction::Withdraw: {
			const TenderOffer offer = this->TakeOffer(request.offer);
			this->EndOffer(offer, TenderEventKind::Withdrawn, true, true, models, env, context, settlement);
			this->UpdateBidSupport(offer.target, models);
			break;
		}

		case TenderAction::Tender:
		case TenderAction::Untender: {
			TenderOffer &offer = *this->FindMutable(request.offer);
			const bool tender = request.action == TenderAction::Tender;
			offer.tendered[request.actor] = tender ? request.shares : ShareCount{0};
			settlement.events.push_back({tender ? TenderEventKind::Tendered : TenderEventKind::Untendered, offer.id, offer.bidder, offer.target, request.actor, offer.price, quote.shares, 0, offer.condition});
			this->UpdateBidSupport(offer.target, models);
			break;
		}

		default: NOT_REACHED();
	}
	return settlement;
}

/**
 * Get the targets whose offers close today (or should have: a damaged savegame).
 * @param today Today.
 * @return The targets, in company order.
 */
std::vector<CompanyID> TenderBook::GetTargetsDue(TimerGameEconomy::Date today) const
{
	std::vector<CompanyID> due;
	for (const TenderOffer &offer : this->offers) {
		if (offer.closes <= today && std::ranges::find(due, offer.target) == due.end()) due.push_back(offer.target);
	}
	std::ranges::sort(due);
	return due;
}

/**
 * Close every offer for a target. The offers are taken in order of price (the best first; on equal
 * prices the earlier). The public's deviation from its expected acceptance is drawn once for the day.
 * The first offer whose condition the tendered shares meet buys them at its price (pro rata when more
 * are tendered than it seeks): the public's shares and those the other holders tendered to it and still
 * hold free of pledges. An offer that fails buys nothing; the public's shares are then weighed against
 * the next offer at its own price, so an offer with a condition nobody can meet blocks nobody. Once an
 * offer succeeded the others are outbid. Every offer that bought nothing costs its bidder and makes it
 * wait; every escrow is released, the financing of what was not bought repaid, and the shares bought are
 * pledged to the bank that financed them. The market prices the target without any offer again.
 * @param target The target.
 * @param random A random number of the game for the public's deviation.
 * @param models The models.
 * @param env The game.
 * @param context The climate, the date and the calendar.
 * @return The settlement.
 */
TenderSettlement TenderBook::Close(CompanyID target, uint32_t random, TenderModels &models, const DebtEnvironment &env, const CreditContext &context)
{
	TenderSettlement settlement;
	std::vector<TenderOffer> closing;
	for (const TenderOffer *offer : this->ForTarget(target)) closing.push_back(*offer);
	std::ranges::sort(closing, [](const TenderOffer &a, const TenderOffer &b) {
		if (a.price != b.price) return a.price > b.price;
		if (a.launched != b.launched) return a.launched < b.launched;
		return a.id < b.id;
	});
	for (const TenderOffer &offer : closing) this->TakeOffer(offer.id);
	if (closing.empty() || !models.stock.HasCompany(target)) return settlement;

	const BasisPoints noise = DrawAcceptanceNoise(random);
	bool sold = false;
	for (const TenderOffer &offer : closing) {
		if (sold || !env.IsCompany(offer.bidder) || !models.stock.HasCompany(offer.bidder)) {
			this->EndOffer(offer, sold ? TenderEventKind::Outbid : TenderEventKind::Void, true, sold, models, env, context, settlement);
			continue;
		}
		const TenderOutcomeInputs inputs = this->GetOutcomeInputs(offer, models);
		const TenderOutcome outcome = GetTenderOutcome(inputs, noise);
		if (!outcome.succeeds) {
			this->EndOffer(offer, TenderEventKind::ConditionFailed, true, true, models, env, context, settlement);
			settlement.events.back().public_tendered = outcome.public_tendered;
			settlement.events.back().companies_tendered = outcome.available - outcome.public_tendered;
			settlement.events.back().stake_before = GetStakeShare(inputs.held, inputs.total_shares);
			settlement.events.back().stake_after = settlement.events.back().stake_before;
			continue;
		}

		/* What each tenderer sold: the public first, then the companies in index order. */
		std::vector<ShareCount> tendered{outcome.public_tendered};
		for (CompanyID holder = CompanyID::Begin(); holder < MAX_COMPANIES; ++holder) {
			const bool counts = holder != offer.bidder && offer.tendered[holder] > 0;
			tendered.push_back(counts ? std::min(offer.tendered[holder], this->GetFreeShares(holder, target, models)) : ShareCount{0});
		}
		const std::vector<ShareCount> bought = AllocateProRata(offer.sought, tendered);
		CompanyShares from_holders{};
		ShareCount total_bought = bought[0];
		for (CompanyID holder = CompanyID::Begin(); holder < MAX_COMPANIES; ++holder) {
			from_holders[holder] = bought[holder.base() + 1];
			total_bought += from_holders[holder];
		}
		AppendStock(settlement, models.stock.ExecuteTenderPurchase(target, offer.bidder, offer.price, bought[0], from_holders));

		/* The bank keeps lending against the shares bought; the rest of its financing is repaid from the escrow. */
		const Money kept = GetAcquisitionDebtKept(offer.borrowed, total_bought, offer.sought);
		this->RepayFinancing(offer.bidder, offer.lender, offer.borrowed - kept, models, env, context, settlement);
		if (kept > 0) models.debt.PledgeAcquired(offer.bidder, offer.lender, {AssetKind::Shares, target, total_bought.base()}, context, settlement.debt);

		Money paid = 0;
		for (const StockCashFlow &flow : settlement.stock.flows) {
			if (flow.party == StockParty::Company && flow.company == offer.bidder && flow.category == LedgerCategory::TenderOffers) paid -= flow.amount;
		}
		const StockIssuer &issuer = models.stock.Get(target);
		settlement.events.push_back({TenderEventKind::Succeeded, offer.id, offer.bidder, target, CompanyID::Invalid(), offer.price, total_bought, paid, offer.condition,
				outcome.public_tendered, outcome.available - outcome.public_tendered, GetStakeShare(inputs.held, inputs.total_shares),
				GetStakeShare(issuer.holdings[offer.bidder], issuer.total_shares)});
		sold = true;
	}
	this->UpdateBidSupport(target, models);
	return settlement;
}

/**
 * End the offers a company is part of because it ceases to exist, merges or goes before the court: its
 * own offers end without repaying their financing (a company that ceased to exist has no bank left, and
 * one before the court pays no creditor ahead of the others); offers for its shares end and their
 * bidders' financing is repaid from the released escrow, without cost (not the bidders' doing); what it
 * tendered to other offers is withdrawn.
 * @param company The company.
 * @param repay_bids_for_it Whether the financing of offers for its shares is repaid (false when the bidders themselves are gone).
 * @param models The models.
 * @param env The game.
 * @param context The climate and the date.
 * @return The settlement.
 */
TenderSettlement TenderBook::VoidForCompany(CompanyID company, bool repay_bids_for_it, TenderModels &models, const DebtEnvironment &env, const CreditContext &context)
{
	TenderSettlement settlement;
	std::vector<uint32_t> ending;
	for (const TenderOffer &offer : this->offers) {
		if (offer.bidder == company || offer.target == company) ending.push_back(offer.id);
	}
	std::vector<CompanyID> targets;
	for (uint32_t id : ending) {
		const TenderOffer offer = this->TakeOffer(id);
		const bool own = offer.bidder == company;
		this->EndOffer(offer, TenderEventKind::Void, !own && repay_bids_for_it, false, models, env, context, settlement);
		if (std::ranges::find(targets, offer.target) == targets.end()) targets.push_back(offer.target);
	}
	for (TenderOffer &offer : this->offers) {
		if (company < MAX_COMPANIES && offer.tendered[company] > 0) {
			offer.tendered[company] = ShareCount{0};
			if (std::ranges::find(targets, offer.target) == targets.end()) targets.push_back(offer.target);
		}
	}
	std::ranges::sort(targets);
	for (CompanyID target : targets) {
		if (target != company) this->UpdateBidSupport(target, models);
	}
	if (models.stock.HasCompany(company)) models.stock.SetBidSupport(company, SharePrice{0}, BASIS_POINTS_NONE);
	return settlement;
}

/**
 * End a bidder's offers because it went before the court: nothing is repaid (the court's stay), nothing
 * is charged; the escrow becomes part of the estate.
 * @param bidder The bidder.
 * @param models The models.
 * @return The settlement (the events).
 */
TenderSettlement TenderBook::VoidBidsOf(CompanyID bidder, TenderModels &models)
{
	TenderSettlement settlement;
	std::vector<uint32_t> ending;
	for (const TenderOffer &offer : this->offers) {
		if (offer.bidder == bidder) ending.push_back(offer.id);
	}
	for (uint32_t id : ending) {
		const TenderOffer offer = this->TakeOffer(id);
		settlement.events.push_back({TenderEventKind::Void, offer.id, offer.bidder, offer.target, CompanyID::Invalid(), offer.price, ShareCount{0}, 0, offer.condition});
		this->UpdateBidSupport(offer.target, models);
	}
	return settlement;
}

/**
 * Forget the waiting periods that are over.
 * @param today Today.
 */
void TenderBook::ExpireCooldowns(TimerGameEconomy::Date today)
{
	std::erase_if(this->cooldowns, [today](const TenderCooldown &cooldown) { return cooldown.until <= today; });
}

/**
 * Forget a company that ceased to exist: its waiting periods and those of bidders for it. Its offers
 * were ended before (VoidForCompany()).
 * @param company The company.
 */
void TenderBook::RemoveCompany(CompanyID company)
{
	std::erase_if(this->cooldowns, [company](const TenderCooldown &cooldown) { return cooldown.bidder == company || cooldown.target == company; });
	std::erase_if(this->offers, [company](const TenderOffer &offer) { return offer.bidder == company || offer.target == company; });
	for (TenderOffer &offer : this->offers) {
		if (company < MAX_COMPANIES) offer.tendered[company] = ShareCount{0};
	}
	/* The record keeps what happened, but no longer names a company that is gone: its number may be reused. */
	for (TenderResult &result : this->results) {
		if (result.bidder == company) result.bidder = CompanyID::Invalid();
		if (result.target == company) result.target = CompanyID::Invalid();
	}
}

/**
 * Check every invariant of the book: numbers ascending and below the next number, distinct parties,
 * the escrow the consideration, the financing within it, nothing tendered by the bidder or the target,
 * one offer per bidder and target, a common closing day per target, no more raises than allowed.
 * @return A description of the first broken invariant, or std::nullopt.
 */
std::optional<std::string> TenderBook::FindInconsistency() const
{
	if (this->results.size() > TENDER_RESULTS_KEPT) return fmt::format("{} results kept", this->results.size());
	uint32_t previous = 0;
	for (const TenderOffer &offer : this->offers) {
		if (offer.id <= previous || offer.id >= this->next_id) return fmt::format("offer {}: number out of order", offer.id);
		previous = offer.id;
		if (offer.bidder == offer.target || offer.bidder >= MAX_COMPANIES || offer.target >= MAX_COMPANIES) return fmt::format("offer {}: invalid parties", offer.id);
		if (offer.price <= 0 || offer.sought <= 0 || offer.condition < 0 || offer.condition >= BASIS_POINTS_FULL) return fmt::format("offer {}: invalid terms", offer.id);
		if (offer.escrow != GetTenderConsideration(offer.price, offer.sought)) return fmt::format("offer {}: escrow {} for a consideration of {}", offer.id, offer.escrow, GetTenderConsideration(offer.price, offer.sought));
		if (offer.borrowed < 0 || offer.borrowed > offer.escrow || offer.collateral < 0) return fmt::format("offer {}: financing {} of {}", offer.id, offer.borrowed, offer.escrow);
		if (offer.lender == Lender::End ? (offer.borrowed != 0 || offer.collateral != 0) : !IsValidLender(offer.lender)) return fmt::format("offer {}: financing without a bank", offer.id);
		if (offer.tendered[offer.bidder] != 0 || offer.tendered[offer.target] != 0) return fmt::format("offer {}: tendered by a party", offer.id);
		for (const ShareCount &shares : offer.tendered) {
			if (shares < 0) return fmt::format("offer {}: negative tender", offer.id);
		}
		if (offer.raises > TENDER_MAX_RAISES || offer.closes <= offer.launched) return fmt::format("offer {}: raises {}, closes {} launched {}", offer.id, offer.raises, offer.closes, offer.launched);
		for (const TenderOffer &other : this->offers) {
			if (other.id == offer.id || other.target != offer.target) continue;
			if (other.bidder == offer.bidder) return fmt::format("offer {}: two offers of company {} for company {}", offer.id, offer.bidder, offer.target);
			if (other.closes != offer.closes) return fmt::format("offer {}: closes {} unlike offer {} for the same target", offer.id, offer.closes, other.id);
		}
	}
	return std::nullopt;
}
