/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file tender_query.cpp Queries of tender offers (tender_func.h). */

#include "../stdafx.h"
#include "bank_base.h"
#include "bank_func.h"
#include "debt_base.h"
#include "stock_base.h"
#include "tender_base.h"

#include "../company_base.h"
#include "../strings_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Get the months from today to a closing day, for the windows and the news.
 * @param date The day.
 * @return The months; at least one.
 */
static uint GetTenderMonthsTo(TimerGameEconomy::Date date)
{
	const TimerGameEconomy::YearMonthDay today = TimerGameEconomy::ConvertDateToYMD(TimerGameEconomy::date);
	const TimerGameEconomy::YearMonthDay then = TimerGameEconomy::ConvertDateToYMD(date);
	return static_cast<uint>(std::max<int32_t>((then.year.base() - today.year.base()) * 12 + then.month - today.month, 1));
}

/**
 * Get every open offer as a company sees it: the terms and the financing, the market's view, the
 * public's expected acceptance and its range, what the companies tendered, the chance of success, and
 * the viewer's own holding and tender.
 * @param viewer The viewing company; may be a spectator.
 * @return The offers, in the order of their numbers.
 */
std::vector<TenderOfferInfo> GetTenderOffers(CompanyID viewer)
{
	std::vector<TenderOfferInfo> infos;
	if (!AreTenderOffersEnabled()) return infos;
	const TenderModels models = GetTenderModels();
	for (const TenderOffer &offer : _tender_book.offers) {
		if (!_stock_market.HasCompany(offer.target)) continue;
		const StockIssuer &issuer = _stock_market.Get(offer.target);
		TenderOfferInfo info;
		info.offer = offer;
		info.market_price = issuer.GetUndisturbedPrice();
		info.quoted_price = issuer.GetSettledPrice();
		info.fair_value = issuer.valuation.fair_value;
		info.premium_market = GetPriceGap(offer.price, info.market_price);
		info.premium_fair = GetPriceGap(offer.price, info.fair_value);
		info.best = true;
		for (const TenderOffer *other : _tender_book.ForTarget(offer.target)) {
			if (other->price > offer.price || (other->price == offer.price && other->id < offer.id)) info.best = false;
		}
		info.raises_left = static_cast<uint8_t>(TENDER_MAX_RAISES - std::min(offer.raises, TENDER_MAX_RAISES));
		info.bidder_stake = GetStakeShare(issuer.holdings[offer.bidder], issuer.total_shares);
		info.stake_if_filled = GetStakeShare(issuer.holdings[offer.bidder] + offer.sought, issuer.total_shares);
		info.acceptance = EstimatePublicAcceptance(_tender_book.GetAcceptanceInputs(offer.target, offer.price, models));
		const TenderOutcomeInputs inputs = _tender_book.GetOutcomeInputs(offer, models);
		info.companies_tendered = inputs.companies_tendered;
		info.success_chance = GetTenderSuccessChance(inputs);
		if (viewer < MAX_COMPANIES && Company::IsValidID(viewer)) {
			info.viewer_held = issuer.holdings[viewer];
			info.viewer_free = _tender_book.GetFreeShares(viewer, offer.target, models);
			info.viewer_tendered = offer.tendered[viewer];
		}
		info.months_left = GetTenderMonthsTo(offer.closes);
		info.failure_cost = GetTenderFailureCost(offer.escrow);
		infos.push_back(info);
	}
	return infos;
}

/**
 * Get the prices and the shares a bid may name now: for a launch, the minimum premium (or the step over the
 * best rival), the shares there are to seek, the fewest it must seek, and those that give control; for a
 * raise, its offer as it stands and the lowest new price. The highest price worth naming is the one at
 * which the public is expected to tender all it ever tenders (GetTenderFullAcceptancePrice()).
 * @param company The bidder.
 * @param action TenderAction::Launch or TenderAction::Raise.
 * @param target The target (launch).
 * @param offer The offer (raise).
 * @return The range; with the refusal when no bid is possible whatever its terms.
 */
TenderBidRange GetTenderBidRange(CompanyID company, TenderAction action, CompanyID target, uint32_t offer)
{
	TenderBidRange range;
	TenderRequest probe;
	probe.action = action;
	probe.target = target;
	probe.offer = offer;
	/* The lowest price and one share: every check before the price runs, and the price itself is refused with the minimum filled in. */
	probe.price = SharePrice{1};
	probe.shares = ShareCount{1};
	if (action == TenderAction::Raise) {
		const TenderOffer *open = _tender_book.Find(offer);
		if (open == nullptr || !AreTenderOffersEnabled()) {
			range.refusal = TenderRefusal::UnknownOffer;
			return range;
		}
		range.offer = *open;
		target = open->target;
		probe.shares = open->sought;
		probe.condition = open->condition;
	} else if (action != TenderAction::Launch) {
		range.refusal = TenderRefusal::InvalidAction;
		return range;
	}
	const TenderQuote quote = QuoteTenderAction(company, probe);
	if (quote.min_price <= 0) {
		range.refusal = quote.refusal == TenderRefusal::None ? TenderRefusal::InvalidAction : quote.refusal;
		return range;
	}
	const StockIssuer &issuer = _stock_market.Get(target);
	range.market_price = quote.market_price;
	range.fair_value = issuer.valuation.fair_value;
	range.raise_price = quote.min_price;
	range.min_price = action == TenderAction::Raise ? range.offer.price : quote.min_price;
	/* The exchange's own ceiling (TenderBook::GetMaximumPrice()): beating a rival by the step is always within it. */
	range.full_price = std::max(range.min_price, quote.max_price);
	range.total_shares = issuer.total_shares;
	range.held = issuer.holdings[company];
	range.available = quote.available;
	range.step = GetTenderMinimumSought(range.total_shares, range.available);
	range.min_sought = action == TenderAction::Raise ? range.offer.sought : range.step;
	range.control_shares = GetTenderSharesForCondition(range.held, range.total_shares, GetStakeThreshold(StakeLevel::Control));
	range.stake_now = GetStakeShare(range.held, range.total_shares);
	range.max_stake = GetStakeShare(range.held + range.available, range.total_shares);
	return range;
}

/**
 * Get the waiting periods of a bidder whose offers failed: the targets it may not bid for yet, and until when.
 * @param bidder The bidder.
 * @return The waiting periods, in the order they began.
 */
std::vector<TenderCooldown> GetTenderCooldowns(CompanyID bidder)
{
	std::vector<TenderCooldown> list;
	if (!AreTenderOffersEnabled()) return list;
	for (const TenderCooldown &cooldown : _tender_book.cooldowns) {
		if (cooldown.bidder == bidder && cooldown.until > TimerGameEconomy::date) list.push_back(cooldown);
	}
	return list;
}

/**
 * Get the record of recent takeovers: how the last offers ended (bought, failed, outbid, withdrawn, void).
 * @return The results, oldest first; public facts every company may see.
 */
std::span<const TenderResult> GetTenderResults()
{
	return _tender_book.results;
}

/**
 * Check and price a tender action exactly as #CMD_TENDER_OFFER does.
 * @param company The acting company.
 * @param request The action; its actor is ignored (the company acts).
 * @return The quote.
 */
TenderQuote QuoteTenderAction(CompanyID company, const TenderRequest &request)
{
	const TenderRefusal refusal = CheckTenderActor(company);
	if (refusal != TenderRefusal::None) return TenderQuote::Refused(refusal);
	/* Without banking there is no bank to finance an offer: it is paid in cash. */
	if (request.lender != Lender::End && !IsBankingEnabled()) {
		TenderQuote quote = TenderQuote::Refused(TenderRefusal::FinancingRefused);
		quote.bank_refusal = BankRefusal::BankingDisabled;
		return quote;
	}
	TenderRequest checked = request;
	checked.actor = company;
	const GameDebtEnvironment env(StockQueryBasis::Now);
	return _tender_book.Quote(checked, GetTenderModels(), env, GetCreditContext());
}

/**
 * Preview a tender action: its quote, and what executing it on copies of the models leaves behind (the
 * offer's chance of success, the market's reaction), the public's expected acceptance at the price, the
 * bidder's stake now and if the offer fills, the most each bank would lend for it, and the cash left.
 * @param company The acting company.
 * @param request The action; its actor is ignored.
 * @return The preview; only the quote for a refused action.
 */
TenderPreview PreviewTenderAction(CompanyID company, const TenderRequest &request)
{
	TenderPreview preview;
	preview.quote = QuoteTenderAction(company, request);
	if (!preview.quote.IsAllowed()) return preview;

	TenderRequest executed = request;
	executed.actor = company;
	StockMarket stock = _stock_market;
	CreditMarket banks = _credit_market;
	DebtMarket debt = _debt_market;
	TenderBook book = _tender_book;
	TenderModels models{stock, banks, debt};
	const GameDebtEnvironment env(StockQueryBasis::Now, debt, banks);
	const CreditContext context = GetCreditContext();
	book.Execute(executed, models, env, context);

	const uint32_t id = request.action == TenderAction::Launch ? book.next_id - 1 : request.offer;
	const TenderOffer *offer = book.Find(id);
	const TenderOffer *before = _tender_book.Find(request.offer);
	const CompanyID target = offer != nullptr ? offer->target : (before != nullptr ? before->target : request.target);
	if (offer != nullptr) {
		preview.success_chance = book.GetSuccessChance(*offer, models);
		preview.acceptance = EstimatePublicAcceptance(book.GetAcceptanceInputs(offer->target, offer->price, models));
		const StockIssuer &issuer = stock.Get(offer->target);
		preview.stake_before = GetStakeShare(issuer.holdings[offer->bidder], issuer.total_shares);
		preview.stake_if_filled = GetStakeShare(issuer.holdings[offer->bidder] + offer->sought, issuer.total_shares);
	}
	if (stock.HasCompany(target)) preview.quoted_price_after = stock.Get(target).GetSettledPrice();
	if (request.action == TenderAction::Tender && offer != nullptr) {
		preview.proceeds_if_filled = GetSharesValue(request.shares, offer->price, Rounding::Down);
		preview.fill_ratio = GetTenderFillRatio(book.GetOutcomeInputs(*offer, models));
		preview.expected_proceeds = ApplyBasisPoints(preview.proceeds_if_filled, preview.fill_ratio, Rounding::Down);
	}
	if (request.action == TenderAction::Launch || request.action == TenderAction::Raise) {
		preview.cash_after = preview.quote.cash_available - preview.quote.cash_needed;
		preview.premium_market = GetPriceGap(request.price, preview.quote.market_price);
		if (stock.HasCompany(target)) preview.premium_fair = GetPriceGap(request.price, stock.Get(target).valuation.fair_value);
		for (const LenderProfile &profile : _lender_profiles) {
			if (profile.collateral_advance <= BASIS_POINTS_NONE || !IsBankingEnabled()) continue;
			TenderRequest probe = executed;
			probe.lender = profile.lender;
			probe.borrow = 0;
			preview.financing_limits[to_underlying(profile.lender)] = _tender_book.Quote(probe, GetTenderModels(), GameDebtEnvironment(StockQueryBasis::Now), context).borrow_limit;
		}
	}
	return preview;
}

/**
 * Estimate what the public tenders to an offer for a company at a price: its reservation price, the
 * premium over it, the expected acceptance and its range. This is what a careful bidder's bankers tell
 * it; the close draws within the range.
 * @param target The company.
 * @param price The price per share.
 * @return The estimate; empty for a company the exchange does not know.
 */
TenderAcceptanceEstimate GetTenderAcceptanceEstimate(CompanyID target, SharePrice price)
{
	if (!_stock_market.HasCompany(target)) return {};
	return EstimatePublicAcceptance(_tender_book.GetAcceptanceInputs(target, price, GetTenderModels()));
}

/**
 * Get what each defence would cost a company now: an injection of the founder's fortune (at the quoted
 * price, which the offer lifts, while the score counts the new shares at the market price without it),
 * a buyback (at the quoted price, never below fair value, at most the month's volume), a dividend (out of
 * retained profits only); and why an issue is refused.
 * @param target The company.
 * @return The costs; not in play when no offer is open.
 */
TenderDefenceCosts GetTenderDefenceCosts(CompanyID target)
{
	TenderDefenceCosts costs;
	if (!AreTenderOffersEnabled() || !_stock_market.HasCompany(target) || !Company::IsValidID(target)) return costs;
	const StockIssuer &issuer = _stock_market.Get(target);
	const TenderModels models = GetTenderModels();
	costs.in_play = _tender_book.IsInPlay(target);
	costs.market_price = issuer.GetUndisturbedPrice();
	costs.quoted_price = issuer.GetSettledPrice();
	const TenderOffer *best = nullptr;
	for (const TenderOffer *offer : _tender_book.ForTarget(target)) {
		if (best == nullptr || offer->price > best->price) best = offer;
	}
	if (best != nullptr) {
		costs.best_offer = best->price;
		costs.best_bidder = best->bidder;
		costs.best_condition = best->condition;
		costs.best_success_chance = _tender_book.GetSuccessChance(*best, models);
	}
	costs.fortune = issuer.fortune;
	costs.injection_price = std::max(issuer.GetSettledPrice(), issuer.valuation.fair_value);
	if (issuer.listed && costs.injection_price > 0) {
		costs.injection_shares = ShareCount{MulDivSaturating(static_cast<int64_t>(issuer.fortune), SHARE_PRICE_SCALE, costs.injection_price.base(), Rounding::Down)};
		const Money paid = GetSharesValue(costs.injection_shares, costs.injection_price, Rounding::Up);
		costs.injection_score_cost = std::max<Money>(paid - GetSharesValue(costs.injection_shares, costs.market_price, Rounding::Down), 0);
		if (best != nullptr) costs.best_stake_if_filled_after_injection = GetStakeShare(issuer.holdings[best->bidder] + best->sought, issuer.total_shares + costs.injection_shares);
	}
	costs.buyback = GetStockCapitalActionRange(target, StockCapitalAction::Buyback, StockQueryBasis::LastValuation);
	if (!costs.buyback.IsEmpty()) {
		const StockQuote quote = QuoteStockCapitalAction(target, StockCapitalAction::Buyback, costs.buyback.max, StockQueryBasis::LastValuation);
		costs.buyback_cost = -quote.cash;
		costs.buyback_premium = GetPriceGap(quote.price, costs.market_price);
	}
	costs.dividend = GetStockCapitalActionRange(target, StockCapitalAction::SetDividend, StockQueryBasis::LastValuation);
	costs.issue_refusal = QuoteStockCapitalAction(target, StockCapitalAction::Issue, 1, StockQueryBasis::LastValuation).refusal;
	return costs;
}

/**
 * Get what a holder gets by tendering its free shares to an offer: the proceeds if all are bought, the
 * share a tendered share is expected to be bought (pro rata when the offer is over-subscribed), what that
 * is expected to bring, and what the shares are worth if the offer fails.
 * @param holder The holder.
 * @param offer The offer.
 * @return The view; with the refusal when it may not tender.
 */
TenderHolderView GetTenderHolderView(CompanyID holder, uint32_t offer)
{
	TenderHolderView view;
	const TenderOffer *open = _tender_book.Find(offer);
	if (!AreTenderOffersEnabled() || open == nullptr || !_stock_market.HasCompany(open->target) || holder >= MAX_COMPANIES) {
		view.refusal = TenderRefusal::UnknownOffer;
		return view;
	}
	const TenderModels models = GetTenderModels();
	const StockIssuer &issuer = _stock_market.Get(open->target);
	view.held = issuer.holdings[holder];
	view.free = _tender_book.GetFreeShares(holder, open->target, models);
	view.pledged = view.held - view.free;
	view.tendered = open->tendered[holder];
	view.price = open->price;
	view.market_price = issuer.GetUndisturbedPrice();
	view.proceeds_if_filled = GetSharesValue(view.free, open->price, Rounding::Down);
	const TenderOutcomeInputs inputs = _tender_book.GetOutcomeInputs(*open, models);
	view.fill_ratio = GetTenderFillRatio(inputs);
	view.success_chance = GetTenderSuccessChance(inputs);
	view.expected_proceeds = ApplyBasisPoints(view.proceeds_if_filled, view.fill_ratio, Rounding::Down);
	view.market_value = GetSharesValue(view.free, view.market_price, Rounding::Down);
	TenderRequest request;
	request.action = TenderAction::Tender;
	request.offer = offer;
	request.shares = std::max(view.free, ShareCount{1});
	view.refusal = QuoteTenderAction(holder, request).refusal;
	return view;
}

/**
 * Get the first day a bidder whose offer failed may bid for a target again.
 * @param bidder The bidder.
 * @param target The target.
 * @return The day; zero when it need not wait.
 */
TimerGameEconomy::Date GetTenderCooldownEnd(CompanyID bidder, CompanyID target)
{
	return _tender_book.GetCooldownEnd(bidder, target);
}

/**
 * Get the error message of a refusal.
 * @param refusal The refusal; not TenderRefusal::None.
 * @return The message, without parameters.
 */
StringID GetTenderRefusalMessage(TenderRefusal refusal)
{
	static constexpr std::array<StringID, to_underlying(TenderRefusal::End)> MESSAGES{
		STR_ERROR_TENDER_INVALID_ACTION, STR_ERROR_STOCK_EXCHANGE_DISABLED, STR_ERROR_STOCK_INVALID_COMPANY, STR_ERROR_TENDER_INVALID_ACTION, STR_ERROR_TENDER_INVALID_AMOUNT,
		STR_ERROR_TENDER_OWN_COMPANY, STR_ERROR_STOCK_NOT_LISTED, STR_ERROR_TENDER_TARGET_IN_COURT, STR_ERROR_INSOLVENCY_COURT_ORDER, STR_ERROR_TENDER_IN_ARREARS,
		STR_ERROR_TENDER_STAKE_TOO_SMALL, STR_ERROR_TENDER_ALREADY_BIDDING, STR_ERROR_TENDER_TOO_MANY_OFFERS, STR_ERROR_TENDER_COOLING_OFF, STR_ERROR_TENDER_PRICE_TOO_LOW,
		STR_ERROR_TENDER_BELOW_RIVAL, STR_ERROR_TENDER_TOO_FEW_SHARES, STR_ERROR_TENDER_TOO_MANY_SHARES, STR_ERROR_TENDER_CONDITION_UNREACHABLE, STR_ERROR_TENDER_NOT_ENOUGH_CASH,
		STR_ERROR_TENDER_FINANCING_REFUSED, STR_ERROR_DEBT_NO_PLEDGES_TAKEN, STR_ERROR_TENDER_UNKNOWN_OFFER, STR_ERROR_TENDER_NOT_BIDDER, STR_ERROR_TENDER_NO_RAISES_LEFT,
		STR_ERROR_TENDER_NOT_BETTER, STR_ERROR_TENDER_WITHDRAWAL_NOT_ALLOWED, STR_ERROR_TENDER_IS_BIDDER, STR_ERROR_TENDER_NO_SHARES, STR_ERROR_STOCK_PLEDGED,
		STR_ERROR_TENDER_NOTHING_TENDERED, STR_ERROR_TENDER_PRICE_TOO_HIGH,
	};
	return to_underlying(refusal) < MESSAGES.size() ? MESSAGES[to_underlying(refusal)] : STR_ERROR_TENDER_INVALID_ACTION;
}

/**
 * Get a refusal as a sentence for a window or tooltip, with the rules filled in.
 * @param refusal The refusal; not TenderRefusal::None.
 * @param bank_refusal For TenderRefusal::FinancingRefused: the bank's reason.
 * @param lender For TenderRefusal::FinancingRefused: the bank.
 * @return The sentence.
 */
std::string GetTenderRefusalReason(TenderRefusal refusal, BankRefusal bank_refusal, Lender lender)
{
	switch (refusal) {
		case TenderRefusal::ExchangeDisabled: return GetString(STR_STOCK_REFUSAL_EXCHANGE_DISABLED);
		case TenderRefusal::InvalidCompany: return GetString(STR_STOCK_REFUSAL_INVALID_COMPANY);
		case TenderRefusal::InvalidAmount: return GetString(STR_TENDER_REFUSAL_INVALID_AMOUNT);
		case TenderRefusal::OwnCompany: return GetString(STR_TENDER_REFUSAL_OWN_COMPANY);
		case TenderRefusal::NotListed: return GetString(STR_STOCK_REFUSAL_NOT_LISTED);
		case TenderRefusal::TargetInCourt: return GetString(STR_TENDER_REFUSAL_TARGET_IN_COURT);
		case TenderRefusal::CourtOrder: return GetString(STR_TENDER_REFUSAL_COURT_ORDER);
		case TenderRefusal::InArrears: return GetString(STR_TENDER_REFUSAL_IN_ARREARS);
		case TenderRefusal::StakeTooSmall: return GetString(STR_TENDER_REFUSAL_STAKE_TOO_SMALL, GetStakeThreshold(TENDER_MIN_STAKE_LEVEL).base() / BASIS_POINTS_PER_PERCENT);
		case TenderRefusal::AlreadyBidding: return GetString(STR_TENDER_REFUSAL_ALREADY_BIDDING);
		case TenderRefusal::TooManyOffers: return GetString(STR_TENDER_REFUSAL_TOO_MANY_OFFERS, TENDER_MAX_OFFERS_PER_BIDDER);
		case TenderRefusal::CoolingOff: return GetString(STR_TENDER_REFUSAL_COOLING_OFF, TENDER_COOLDOWN_MONTHS);
		case TenderRefusal::PriceTooLow: return GetString(STR_TENDER_REFUSAL_PRICE_TOO_LOW, TENDER_MIN_PREMIUM.base() / BASIS_POINTS_PER_PERCENT);
		case TenderRefusal::BelowRivalOffer: return GetString(STR_TENDER_REFUSAL_BELOW_RIVAL, TENDER_MIN_STEP.base() / BASIS_POINTS_PER_PERCENT);
		case TenderRefusal::TooFewShares: return GetString(STR_TENDER_REFUSAL_TOO_FEW_SHARES, TENDER_MIN_SOUGHT.base() / BASIS_POINTS_PER_PERCENT);
		case TenderRefusal::TooManyShares: return GetString(STR_TENDER_REFUSAL_TOO_MANY_SHARES);
		case TenderRefusal::ConditionUnreachable: return GetString(STR_TENDER_REFUSAL_CONDITION_UNREACHABLE);
		case TenderRefusal::NotEnoughCash: return GetString(STR_TENDER_REFUSAL_NOT_ENOUGH_CASH, TENDER_ADVISER_FEE.base(), 2);
		case TenderRefusal::FinancingRefused: return GetString(STR_TENDER_REFUSAL_FINANCING_REFUSED, GetBankRefusalReason(bank_refusal, lender));
		case TenderRefusal::NoPledgesTaken: return GetString(STR_TENDER_REFUSAL_NO_PLEDGES_TAKEN);
		case TenderRefusal::UnknownOffer: return GetString(STR_TENDER_REFUSAL_UNKNOWN_OFFER);
		case TenderRefusal::NotBidder: return GetString(STR_TENDER_REFUSAL_NOT_BIDDER);
		case TenderRefusal::NoRaisesLeft: return GetString(STR_TENDER_REFUSAL_NO_RAISES_LEFT, TENDER_MAX_RAISES);
		case TenderRefusal::NotBetter: return GetString(STR_TENDER_REFUSAL_NOT_BETTER, TENDER_MIN_STEP.base() / BASIS_POINTS_PER_PERCENT);
		case TenderRefusal::WithdrawalNotAllowed: return GetString(STR_TENDER_REFUSAL_WITHDRAWAL_NOT_ALLOWED);
		case TenderRefusal::IsBidder: return GetString(STR_TENDER_REFUSAL_IS_BIDDER);
		case TenderRefusal::NoShares: return GetString(STR_TENDER_REFUSAL_NO_SHARES);
		case TenderRefusal::Pledged: return GetString(STR_TENDER_REFUSAL_PLEDGED);
		case TenderRefusal::NothingTendered: return GetString(STR_TENDER_REFUSAL_NOTHING_TENDERED);
		case TenderRefusal::PriceTooHigh: return GetString(STR_TENDER_REFUSAL_PRICE_TOO_HIGH, TENDER_MIN_STEP.base() / BASIS_POINTS_PER_PERCENT);
		default: return GetString(STR_TENDER_REFUSAL_INVALID_ACTION);
	}
}

/**
 * Get the name of a refusal, for debug output and the console.
 * @param refusal The refusal.
 * @return Its name.
 */
std::string_view GetTenderRefusalName(TenderRefusal refusal)
{
	static constexpr std::array<std::string_view, to_underlying(TenderRefusal::End)> NAMES{
		"allowed", "exchange disabled", "invalid company", "invalid action", "invalid amount", "own company", "not listed", "target before the court", "court order",
		"in arrears", "stake too small", "already bidding", "too many offers", "cooling off", "price too low", "below the rival offer", "too few shares", "too many shares",
		"condition unreachable", "not enough cash", "financing refused", "no pledges taken", "unknown offer", "not the bidder", "no raises left", "not better",
		"withdrawal not allowed", "is the bidder", "no shares", "pledged", "nothing tendered", "price too high",
	};
	return to_underlying(refusal) < NAMES.size() ? NAMES[to_underlying(refusal)] : "invalid";
}
