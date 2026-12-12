/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file finance_director_takeover.cpp The director's rules on control of other companies: answering
 * tender offers for its holdings, merging what it controls, launching, raising and withdrawing tender
 * offers, raiding through the market, auction lots that add to a raid, and companies in liquidation.
 *
 * Every step towards control is predatory: passive directors take none. A deal is digested before the
 * next (#DIRECTOR_DEAL_DIGEST_MONTHS, and the debt back within the director's view of what is healthy).
 * A tender offer is priced from what the bidder's bankers expect the public to tender (the preview's
 * chance of success), never above what the target is worth to the bidder (fair value plus its control
 * premium), and financed so that the company can carry the result.
 */

#include "../stdafx.h"
#include "finance_director_review.h"
#include "stock_calc.h"
#include "tender_calc.h"

#include "../safeguards.h"

/**
 * Check whether the director raids at all: its personality, and the aggression setting.
 * @param r The review.
 * @return True when it may build stakes towards control.
 */
static bool MayRaid(const DirectorReview &r)
{
	return r.aggression.raids && (r.profile.raid == DirectorRaidStyle::Vulnerable || (r.profile.raid == DirectorRaidStyle::Bargains && r.aggression.bargain_hunters_raid));
}

/**
 * Check whether control of a company is within reach now: the director controls it already, or its
 * holding and the float together could give control.
 * @param rival The company.
 * @return True when control can be bought.
 */
static bool IsControlWithinReach(const DirectorRival &rival)
{
	return HasMergerControl(rival.held, rival.total_shares) || CouldWinControl(rival.held, rival.public_float, rival.total_shares);
}

/**
 * Check whether a company is worth a raid at all: listed, earning, outside the court, of a kind the
 * setting lets directors raid, and either within reach of control or close to it: the shares the director
 * cannot buy from the float, its founder's and other companies', are less than
 * #DIRECTOR_TOEHOLD_LOCKED_STAKE, so a toehold can wait for the next dilution.
 * @param r The review.
 * @param rival The company.
 * @return True when it can be raided.
 */
static bool IsRaidable(const DirectorReview &r, const DirectorRival &rival)
{
	if (!rival.listed || rival.rung == InsolvencyRung::Restructuring || rival.rung == InsolvencyRung::Liquidation) return false;
	if (rival.human && !r.aggression.raids_human_companies) return false;
	const ShareCount locked = rival.total_shares - rival.held - rival.public_float;
	return IsControlWithinReach(rival) || GetStakeShare(locked, rival.total_shares) < DIRECTOR_TOEHOLD_LOCKED_STAKE;
}

/**
 * Check whether the director digests a deal: one was made recently, or the debt is still above what the
 * director thinks healthy. No new deal until it is digested.
 * @param r The review.
 * @return True while digesting.
 */
static bool IsDigesting(const DirectorReview &r)
{
	if (r.decision.memory.months_since_deal < DIRECTOR_DEAL_DIGEST_MONTHS) return true;
	/* The script AI's Crown loan is its own business; the rest of the debt must be back within what the director thinks healthy. */
	return r.credit.banking && r.GetTotalDebt() - r.credit.banks[to_underlying(Lender::CrownSavings)].drawn > r.GetDebtTarget();
}

/**
 * Get what control of a company is worth to the director, per share: its fair value plus the personality's
 * control premium. Nobody pays more than that in a tender offer.
 * @param r The review.
 * @param fair_value The company's fair value per share.
 * @return The most the director pays per share for control.
 */
static SharePrice GetControlWorth(const DirectorReview &r, SharePrice fair_value)
{
	return ScaleSharePrice(fair_value, BASIS_POINTS_FULL + r.credit_profile.control_premium, Rounding::Down);
}

/* Answers. */

/**
 * Answer the tender offers for shares the company holds (DecideDirectorTender()): every free share goes to
 * an offer that pays well over what the shares are worth, unless the company contends for the target itself
 * (a quarter of its shares, a raid, an offer of its own).
 * @param r The review.
 */
void ReviewTenderHoldings(DirectorReview &r)
{
	for (const DirectorTenderOffer &offer : r.credit.tenders_open) {
		if (offer.bidder == r.own.id || offer.target == r.own.id || offer.viewer_free <= 0) continue;
		bool contending = false;
		for (const DirectorTenderOffer &own_offer : r.credit.tenders_open) {
			if (own_offer.bidder == r.own.id && own_offer.target == offer.target) contending = true;
		}
		if (contending) continue;
		const DirectorRival *target = r.FindRival(offer.target);
		DirectorTenderView view;
		view.offer_price = offer.price;
		view.market_price = offer.market_price;
		view.fair_value = offer.fair_value;
		view.stake = target != nullptr ? GetStakeShare(target->held, target->total_shares) : BASIS_POINTS_NONE;
		view.raid_target = r.decision.memory.raid_target == offer.target;
		view.free = offer.viewer_free;
		view.tendered = offer.viewer_tendered;
		const ShareCount shares = DecideDirectorTender(view);
		if (shares <= 0) continue;
		DirectorAction action{DirectorActionKind::TenderShares, DirectorReason::TenderSharesToOffer, offer.target, shares.base(), offer.price, Money{0},
				GetPriceGap(offer.price, std::max(offer.market_price, offer.fair_value))};
		action.subject = offer.id;
		r.Push(action);
	}
}

/* Mergers. */

/**
 * Merge a controlled company once the buy-out and its debts, net of its cash, fit the money the director
 * may commit: its own, and for a personality that runs on debt also the borrowing room (drawn first, from
 * the cheapest bank that lends it). The merged company's debt must stay within the director's ceiling for
 * both companies' assets. The merger is one transaction: the target's own cash pays its part of the buy-out.
 * @param r The review.
 * @param target The company.
 * @return True when the merger is decided; the review ends with it.
 */
static bool Merge(DirectorReview &r, const DirectorRival &target)
{
	if (!target.merger_allowed && target.merger_refusal != StockRefusal::NotEnoughCash) return false;
	const Money net_cost = target.merger_cost + target.loan - target.cash;
	Money draw = std::max<Money>(net_cost - std::max<Money>(r.budget.own, 0), 0);
	/* The cash the buy-out (and the banks' repayment) needs beyond what the target's own cash pays must be there after what this review paid and raised so far: draw what is missing. */
	const Money cash_now = r.own.cash - r.own.escrow + (r.budget.liquid - r.finances.liquid);
	const Money cash_needed = std::max<Money>(target.merger_cost + target.merger_repayment - target.merger_target_cash, 0);
	draw = std::max(draw, cash_needed - std::max<Money>(cash_now, 0));
	if (draw > 0) {
		if (!r.MayPrey() || draw > r.budget.credit) return false;
		const Money debt_after = r.GetTotalDebt() + draw + target.loan;
		const BasisPoints share = r.credit_profile.debt_ceiling + r.aggression.debt_ceiling_bonus;
		if (debt_after > ApplyBasisPoints(r.credit.asset_value + target.asset_value, share, Rounding::Down)) return false;
		const std::optional<Lender> lender = r.GetCheapestLender(draw, true);
		if (!lender.has_value() || r.GetBankAvailable(*lender) < draw) return false;
		r.DrawForDeal(*lender, draw, r.GetDebtRatio(debt_after));
	}
	r.Push({DirectorActionKind::Merge, DirectorReason::MergeControlled, target.id, 0, target.price, -net_cost, GetStakeShare(target.held, target.total_shares)});
	r.budget.own = std::max<Money>(r.budget.own - net_cost, 0);
	r.decision.memory.raid_target = CompanyID::Invalid();
	r.decision.memory.months_since_deal = 0;
	r.ended = true;
	return true;
}

/* Tender offers. */

/** How a director would launch or raise a tender offer. */
struct DirectorTenderPlan {
	bool feasible = false; ///< Whether an offer the bankers expect to succeed is affordable at a price below the target's worth.
	SharePrice price{0}; ///< The price.
	ShareCount sought{0}; ///< Shares sought.
	Lender lender = Lender::End; ///< The bank financing it.
	Money borrow = 0; ///< What the bank lends.
	Money own_cash = 0; ///< What the company pays itself (escrow and fee less the financing).
	BasisPoints chance{0}; ///< The bankers' chance of success.
};

/**
 * Build the request of a launch or a raise.
 * @param action Launch or raise.
 * @param offer The offer (raise).
 * @param target The target (launch).
 * @param price The price.
 * @param sought Shares sought.
 * @param lender The bank financing it, or Lender::End.
 * @param borrow What the bank lends.
 * @return The request.
 */
static TenderRequest MakeTenderRequest(TenderAction action, uint32_t offer, CompanyID target, SharePrice price, ShareCount sought, Lender lender, Money borrow)
{
	TenderRequest request;
	request.action = action;
	request.offer = offer;
	request.target = target;
	request.price = price;
	request.shares = sought;
	request.condition = DIRECTOR_TENDER_CONDITION;
	request.lender = lender;
	request.borrow = borrow;
	return request;
}

/**
 * Plan an offer at a price: the financing that covers what the own money does not, within the bank's
 * limit and the borrowing room, and the bankers' chance of success.
 * @param r The review.
 * @param request The request; its lender and borrow are filled in.
 * @param own_money The most own money the director commits.
 * @return The preview; refused when unaffordable.
 */
static TenderPreview PreviewFinancedTender(const DirectorReview &r, TenderRequest &request, Money own_money)
{
	request.borrow = 0;
	TenderPreview probe = r.markets.PreviewTender(request);
	if (probe.quote.refusal != TenderRefusal::NotEnoughCash && !probe.quote.IsAllowed()) return probe;
	const Money needed = probe.quote.escrow_added + probe.quote.fee;
	const Money borrow = request.lender == Lender::End ? Money{0} : std::clamp<Money>(needed - own_money, 0, std::min(probe.quote.borrow_limit, std::max<Money>(r.budget.credit, 0)));
	if (needed - borrow > own_money) {
		TenderPreview refused;
		refused.quote = TenderQuote::Refused(TenderRefusal::NotEnoughCash);
		return refused;
	}
	if (borrow == 0 && probe.quote.IsAllowed()) return probe;
	request.borrow = borrow;
	return r.markets.PreviewTender(request);
}

/**
 * Plan a tender offer for control: the lowest price, between the system's minimum and what the target is
 * worth to the director, at which the bankers give the offer the personality's chance of success, for the
 * shares that lift the bidder to #DIRECTOR_TENDER_STAKE, on condition of more than half, financed by the
 * bank that lends against the shares (the cheapest that covers it), with the own money the budget allows.
 * The company must carry the result: the interest afterwards at most a third of its earnings before
 * interest (#DIRECTOR_DEAL_MIN_INTEREST_COVER).
 * @param r The review.
 * @param target The target.
 * @param action Launch or raise.
 * @param offer The offer (raise).
 * @param sought Shares sought (raise: those of the offer; launch: zero to choose).
 * @param lender The bank that finances it, or Lender::End for an offer paid in cash.
 * @return The plan.
 */
static DirectorTenderPlan PlanTender(const DirectorReview &r, const DirectorRival &target, TenderAction action, uint32_t offer, ShareCount sought, Lender lender)
{
	DirectorTenderPlan plan;
	const SharePrice worth = GetControlWorth(r, target.fair_value);
	const Money own_money = std::min(std::max<Money>(r.budget.own, 0), std::max<Money>(r.budget.liquid, 0));
	if (worth <= 0) return plan;

	/* A first probe at the worth: the system's lowest and highest price and what may be sought. */
	TenderRequest request = MakeTenderRequest(action, offer, target.id, worth, sought > 0 ? sought : ShareCount{1}, lender, 0);
	const TenderQuote first = r.markets.PreviewTender(request).quote;
	if (first.refusal != TenderRefusal::None && first.refusal != TenderRefusal::NotEnoughCash && first.refusal != TenderRefusal::TooFewShares && first.refusal != TenderRefusal::ConditionUnreachable && first.refusal != TenderRefusal::PriceTooHigh) return plan;
	if (first.min_price > worth || first.min_price <= 0) return plan;
	/* Above the price at which the whole float tenders more buys nothing (and the exchange refuses it): bid no higher. */
	const SharePrice top = first.max_price > 0 ? std::min(worth, first.max_price) : worth;
	if (sought <= 0) {
		const ShareCount goal = GetSharesForStake(target.total_shares, DIRECTOR_TENDER_STAKE) - target.held;
		sought = std::min(std::max(goal, GetTenderMinimumSought(target.total_shares, first.available)), first.available);
	}
	if (sought <= 0 || !IsTenderConditionReachable(target.held, sought, target.total_shares, DIRECTOR_TENDER_CONDITION)) return plan;
	request.shares = sought;

	/* The chance rises with the price: the lowest price whose chance is enough, by bisection. */
	request.price = top;
	TenderPreview at_worth = PreviewFinancedTender(r, request, own_money);
	if (!at_worth.quote.IsAllowed() || at_worth.success_chance < r.credit_profile.tender_min_chance) return plan;
	SharePrice lo = first.min_price;
	SharePrice hi = top;
	TenderPreview best = at_worth;
	Money best_borrow = request.borrow;
	for (int step = 0; step < DIRECTOR_TENDER_PRICE_STEPS && hi.base() - lo.base() > DIRECTOR_TENDER_PRICE_RESOLUTION.base(); step++) {
		const SharePrice mid{lo.base() + (hi.base() - lo.base()) / 2};
		request.price = mid;
		const TenderPreview preview = PreviewFinancedTender(r, request, own_money);
		if (preview.quote.IsAllowed() && preview.success_chance >= r.credit_profile.tender_min_chance) {
			hi = mid;
			best = preview;
			best_borrow = request.borrow;
		} else {
			lo = mid;
		}
	}

	/* The company carries the result: its interest afterwards against its earnings before interest. */
	const Money extra_interest = lender == Lender::End ? Money{0} : ApplyBasisPoints(best_borrow, r.credit.banks[to_underlying(lender)].rate, Rounding::Up);
	if (r.credit.ebit < Money{MulDivSaturating(static_cast<int64_t>(r.credit.annual_interest + extra_interest), DIRECTOR_DEAL_MIN_INTEREST_COVER, 1, Rounding::Up)}) return plan;

	plan.feasible = true;
	plan.price = hi;
	plan.sought = sought;
	plan.lender = best_borrow > 0 ? lender : Lender::End;
	plan.borrow = best_borrow;
	plan.own_cash = best.quote.cash_needed;
	plan.chance = best.success_chance;
	return plan;
}

/**
 * Plan an offer with the cheapest money that pays for it: the company's own cash first, then the banks
 * that lend against shares and that the personality takes money from, the cheaper first. The price an
 * offer needs does not depend on its financing, so the first feasible plan is the cheapest.
 * @param r The review.
 * @param target The target.
 * @param action Launch or raise.
 * @param offer The offer (raise).
 * @param sought Shares sought (raise), or zero.
 * @param lender The bank of an offer being raised (only it may finance the raise), or Lender::End to choose.
 * @return The plan; not feasible when none is.
 */
static DirectorTenderPlan PlanBestTender(const DirectorReview &r, const DirectorRival &target, TenderAction action, uint32_t offer, ShareCount sought, Lender lender)
{
	std::vector<Lender> lenders{Lender::End};
	if (lender != Lender::End) {
		lenders.push_back(lender);
	} else if (r.credit.banking) {
		for (const Lender candidate : {Lender::UnionCommercial, Lender::MeridianCapital}) {
			if (candidate == Lender::MeridianCapital && !r.credit_profile.uses_meridian) continue;
			if (r.credit.banks[to_underlying(candidate)].draw_refusal == BankRefusal::None) lenders.push_back(candidate);
		}
		std::stable_sort(lenders.begin() + 1, lenders.end(), [&r](Lender a, Lender b) { return r.credit.banks[to_underlying(a)].rate < r.credit.banks[to_underlying(b)].rate; });
	}
	for (const Lender candidate : lenders) {
		const DirectorTenderPlan plan = PlanTender(r, target, action, offer, sought, candidate);
		if (plan.feasible) return plan;
	}
	return {};
}

/**
 * Push a planned launch or raise and commit its money.
 * @param r The review.
 * @param plan The plan.
 * @param kind Launch or raise.
 * @param reason Why.
 * @param target The target.
 * @param offer The offer (raise).
 */
static void PushTender(DirectorReview &r, const DirectorTenderPlan &plan, DirectorActionKind kind, DirectorReason reason, CompanyID target, uint32_t offer)
{
	DirectorAction action{kind, reason, target, plan.sought.base(), plan.price, -plan.own_cash, plan.chance};
	action.subject = offer;
	action.condition = DIRECTOR_TENDER_CONDITION;
	action.lender = plan.lender;
	action.borrow = plan.borrow;
	r.Push(action);
	r.budget.own -= plan.own_cash;
	r.budget.liquid -= plan.own_cash;
	r.budget.credit -= plan.borrow;
	r.borrowed += plan.borrow;
}

/**
 * Raise or withdraw the director's own open offers. Outbid, it raises to the lowest price the bankers
 * expect to succeed while that is below what the target is worth to it and raises are left; otherwise it
 * withdraws (an outbid offer may), paying the failure cost now instead of tying the escrow up until the
 * close. A best offer whose chance fell below the personality's threshold in its last month is raised the
 * same way.
 * @param r The review.
 */
static void ReviewOwnOffers(DirectorReview &r)
{
	for (const DirectorTenderOffer &offer : r.credit.tenders_open) {
		if (offer.bidder != r.own.id) continue;
		const DirectorRival *target = r.FindRival(offer.target);
		if (target == nullptr) continue;
		const bool weak = offer.best && offer.success_chance < r.credit_profile.tender_min_chance && offer.months_left <= 1;
		if (offer.best && !weak) continue;
		if (offer.raises_left > 0 && r.MayPrey()) {
			const DirectorTenderPlan plan = PlanBestTender(r, *target, TenderAction::Raise, offer.id, offer.sought, offer.lender);
			if (plan.feasible && plan.price > offer.price) {
				PushTender(r, plan, DirectorActionKind::RaiseTender, DirectorReason::TenderRaise, offer.target, offer.id);
				continue;
			}
		}
		if (offer.best) continue;
		DirectorAction action{DirectorActionKind::WithdrawTender, DirectorReason::TenderWithdraw, offer.target, 0, offer.price, Money{0}, GetPriceGap(offer.price, offer.fair_value)};
		action.subject = offer.id;
		r.Push(action);
	}
}

/**
 * Check whether a company may be bid for in a tender offer now: worth a raid, earning, the director's
 * company not waiting after a failed offer for it, and either holding a quarter of its shares or the
 * target in play already. A bargain hunter bids only for a target well below its fair value.
 * @param r The review.
 * @param rival The company.
 * @return True when an offer may be planned.
 */
static bool IsTenderCandidate(const DirectorReview &r, const DirectorRival &rival)
{
	if (!IsRaidable(r, rival) || rival.annual_earnings <= 0 || rival.cooling_off) return false;
	if (HasMergerControl(rival.held, rival.total_shares)) return false;
	for (const DirectorTenderOffer &offer : r.credit.tenders_open) {
		if (offer.bidder == r.own.id && offer.target == rival.id) return false;
	}
	if (!rival.in_play && GetStakeLevel(rival.held, rival.total_shares) < StakeLevel::Tender) return false;
	if (r.profile.raid == DirectorRaidStyle::Bargains && GetPriceGap(rival.price, rival.fair_value) > BasisPoints{-DIRECTOR_RAID_BARGAIN_DISCOUNT.base()}) return false;
	return true;
}

/**
 * Launch a tender offer: for the raid's target first, then for any company in play that is worth more to
 * the director than the best offer (a contest). Control must be in reach through the offer, the bankers must
 * expect it to succeed at a price below the target's worth, and the company must carry the financing.
 * @param r The review.
 * @return True when an offer is launched.
 */
static bool LaunchTender(DirectorReview &r)
{
	if (!r.credit.tenders || !r.MayPrey() || !MayRaid(r) || IsDigesting(r)) return false;
	std::vector<const DirectorRival *> candidates;
	if (const DirectorRival *target = r.FindRival(r.decision.memory.raid_target); target != nullptr) candidates.push_back(target);
	for (const DirectorRival &rival : r.snapshot.rivals) {
		if (rival.id != r.decision.memory.raid_target) candidates.push_back(&rival);
	}
	for (const DirectorRival *rival : candidates) {
		if (!IsTenderCandidate(r, *rival)) continue;
		const DirectorTenderPlan plan = PlanBestTender(r, *rival, TenderAction::Launch, 0, ShareCount{0}, Lender::End);
		if (!plan.feasible) continue;
		PushTender(r, plan, DirectorActionKind::LaunchTender, rival->in_play ? DirectorReason::TenderContest : DirectorReason::TenderForControl, rival->id, 0);
		r.decision.memory.raid_target = rival->id;
		r.decision.memory.months_since_deal = 0;
		return true;
	}
	return false;
}

/* Raids through the market. */

/**
 * Get the bank a raid borrows from and what it may borrow there: only a personality that runs on debt, only
 * while the setting lets directors prey, never while a deal is digested; up to the debt the director thinks
 * healthy at this point of the cycle (so a raid borrows while money is cheap, not late in a boom).
 * @param r The review.
 * @return The bank and the amount; std::nullopt when the raid is paid in cash.
 */
static std::optional<std::pair<Lender, Money>> GetRaidCredit(const DirectorReview &r)
{
	const Money room = std::min(r.budget.credit, r.GetDebtTarget() - r.GetTotalDebt());
	if (!r.credit_profile.borrows_for_raids || !r.MayPrey() || IsDigesting(r) || room <= 0) return std::nullopt;
	const std::optional<Lender> lender = r.GetCheapestLender(room, true);
	if (!lender.has_value()) return std::nullopt;
	const Money most = std::min(room, r.GetBankAvailable(*lender));
	if (most <= 0) return std::nullopt;
	return std::make_pair(*lender, most);
}

/**
 * Get how much a raid may commit: the aggression setting's share of the spare cash, and for a personality
 * that runs on debt what it may borrow for it.
 * @param r The review.
 * @return The raid budget; zero without spare cash or credit.
 */
static Money GetRaidBudget(const DirectorReview &r)
{
	const std::optional<std::pair<Lender, Money>> credit = GetRaidCredit(r);
	return ApplyBasisPoints(std::max<Money>(r.finances.spare, 0), r.aggression.raid_budget_share, Rounding::Down) + (credit.has_value() ? credit->second : Money{0});
}

/**
 * Choose a new raid target among the companies worth a raid that earn money, trade no higher above fair
 * value than the setting allows (a bargain hunter needs them well below, and within reach of control: only
 * raiders buy toeholds), and in which the raid budget buys a toehold at the exchange's estimate. Companies
 * within reach of control come first, then the cheapest relative to fair value.
 * @param r The review.
 * @return The target, or nullptr.
 */
static const DirectorRival *ChooseRaidTarget(const DirectorReview &r)
{
	const DirectorRival *best = nullptr;
	bool best_in_reach = false;
	BasisPoints best_gap{0};
	Money best_cost = 0;
	for (const DirectorRival &rival : r.snapshot.rivals) {
		if (!IsRaidable(r, rival) || rival.annual_earnings <= 0) continue;
		if (rival.toehold_cost > GetRaidBudget(r)) continue;
		const bool in_reach = IsControlWithinReach(rival);
		const BasisPoints gap = GetPriceGap(rival.price, rival.fair_value);
		if (gap > r.aggression.raid_max_premium) continue;
		if (r.profile.raid == DirectorRaidStyle::Bargains && (!in_reach || gap > BasisPoints{-DIRECTOR_RAID_BARGAIN_DISCOUNT.base()})) continue;
		const bool better = best == nullptr || (in_reach && !best_in_reach) ||
				(in_reach == best_in_reach && (gap < best_gap || (gap == best_gap && rival.toehold_cost < best_cost)));
		if (!better) continue;
		best = &rival;
		best_in_reach = in_reach;
		best_gap = gap;
		best_cost = rival.toehold_cost;
	}
	return best;
}

/**
 * Raid through the market. A raider (and, when directors are aggressive, a bargain-hunting opportunist)
 * picks a rival in which its raid budget buys a toehold. When the rival's founder and other companies hold
 * less than half, the float can give control: the raider buys as much as the monthly volume and the raid
 * budget allow until it holds #DIRECTOR_RAID_STAKE (from a quarter on, a tender offer may finish the job
 * sooner), and merges the target once the buy-out and its net debts fit. When they hold half but less than
 * #DIRECTOR_TOEHOLD_LOCKED_STAKE, the raider buys a toehold of #DIRECTOR_TOEHOLD_STAKE and waits for the
 * founder to dilute. A raid is dropped once the target is out of reach; the stake then counts as an investment.
 * @param r The review.
 */
static void Raid(DirectorReview &r)
{
	DirectorMemory &memory = r.decision.memory;
	if (!MayRaid(r)) {
		memory.raid_target = CompanyID::Invalid();
		return;
	}

	const DirectorRival *target = r.FindRival(memory.raid_target);
	if (target != nullptr && !IsRaidable(r, *target)) target = nullptr;
	if (target == nullptr) target = ChooseRaidTarget(r);
	memory.raid_target = target != nullptr ? target->id : CompanyID::Invalid();
	if (target == nullptr) return;

	if (HasMergerControl(target->held, target->total_shares)) {
		/* A merger that cannot be (the vehicle limits): the raid is over, the controlled stake stays. */
		if (!Merge(r, *target) && !target->merger_allowed && target->merger_refusal != StockRefusal::NotEnoughCash) memory.raid_target = CompanyID::Invalid();
		return;
	}
	if (r.traded.Test(target->id)) return;
	for (const DirectorTenderOffer &offer : r.credit.tenders_open) {
		/* Nobody trades a company in play: the offer decides. */
		if (offer.target == target->id) return;
	}

	/* Towards control when the float can give it, otherwise a toehold that waits. */
	const bool in_reach = IsControlWithinReach(*target);
	const ShareCount goal = GetSharesForStake(target->total_shares, in_reach ? DIRECTOR_RAID_STAKE : DIRECTOR_TOEHOLD_STAKE);
	const int64_t most = std::min((goal - target->held).base(), target->buy_max);
	const Money own_spend = std::max<Money>(std::min(ApplyBasisPoints(r.budget.own, r.aggression.raid_budget_share, Rounding::Down), r.budget.liquid), 0);
	const std::optional<std::pair<Lender, Money>> credit = GetRaidCredit(r);
	const Money spend = own_spend + (credit.has_value() ? credit->second : Money{0});
	auto cost = [&](int64_t count) { return r.GetPurchaseCost(*target, count); };
	const int64_t shares = GetDirectorAffordableCount(most, spend, cost);
	if (shares <= 0 || cost(shares) < r.min_trade) return;
	/* A raid on borrowed money pays with the cash at hand first (GetRaidSpend()): a draw while cash sits idle
	 * would be repaid from it next month. The cash beyond the raid's own money is debt kept for the deal: it
	 * counts against the raid's credit like a draw. */
	const Money cash = credit.has_value() ? std::max<Money>(r.budget.liquid, 0) : own_spend;
	const Money draw = cost(shares) - cash;
	const Money kept = std::min(cost(shares), cash) - std::min(cost(shares), own_spend);
	if (draw > 0) {
		const BankPreview preview = r.markets.PreviewBank(credit->first, BankAction::Draw, draw);
		if (!preview.quote.IsAllowed() || preview.loan_called) return;
		r.DrawForDeal(credit->first, draw, r.GetDebtRatio(r.GetTotalDebt() + draw));
	}
	r.Buy(*target, shares, in_reach ? DirectorReason::BuyTowardsControl : DirectorReason::BuyToehold, GetStakeShare(target->held + ShareCount{shares}, target->total_shares));
	r.decision.actions.back().borrow = kept;
	r.budget.own += kept;
}

/**
 * Merge every company the director controls (a tender offer that succeeded, a raid) once it can pay for it;
 * the review ends with the first merger.
 * @param r The review.
 * @return True when a merger is decided.
 */
static bool MergeControlled(DirectorReview &r)
{
	if (!MayRaid(r)) return false;
	for (const DirectorRival &rival : r.snapshot.rivals) {
		if (!HasMergerControl(rival.held, rival.total_shares)) continue;
		if (Merge(r, rival)) return true;
	}
	return false;
}

/* Auctions and companies for sale. */

/**
 * Bid for an auction lot that adds to a raid: shares of the raid's target, or a lot that lifts the stake in
 * a raidable company to a quarter, from where a tender offer may be launched. The lot is worth more to a
 * raider than to an investor: it bids up to its value plus half its control premium, out of its own money.
 * @param r The review.
 */
static void BidForStakes(DirectorReview &r)
{
	if (!r.credit.banking || !MayRaid(r)) return;
	for (const DirectorAuction &lot : r.credit.auctions) {
		if (lot.own_bid > 0 || lot.bid_refusal != DebtRefusal::None) continue;
		const DirectorRival *issuer = r.FindRival(lot.issuer);
		if (issuer == nullptr || !IsRaidable(r, *issuer) || issuer->annual_earnings <= 0) continue;
		const BasisPoints stake_after = GetStakeShare(issuer->held, issuer->total_shares) + lot.stake;
		if (lot.issuer != r.decision.memory.raid_target && stake_after < GetStakeThreshold(StakeLevel::Tender)) continue;
		const Money most = ApplyBasisPoints(lot.value, BASIS_POINTS_FULL + BasisPoints{r.credit_profile.control_premium.base() / 2}, Rounding::Down);
		const Money bid = std::min({most, std::max<Money>(r.budget.own, 0), std::max<Money>(r.budget.liquid, 0)});
		if (bid < lot.reserve) continue;
		DirectorAction action{DirectorActionKind::Bid, DirectorReason::BidForStake, lot.issuer, static_cast<int64_t>(bid), SharePrice{0}, -bid, stake_after};
		action.subject = lot.id;
		r.Push(action);
		r.budget.own -= bid;
		r.budget.liquid -= bid;
		if (r.decision.memory.raid_target == CompanyID::Invalid()) r.decision.memory.raid_target = lot.issuer;
		return;
	}
}

/**
 * Buy a company in liquidation as a going concern when its business earns money, its price is earned back
 * within #DIRECTOR_PURCHASE_MAX_EARNINGS_YEARS, and the director can pay for it: its own money, and for a
 * personality that runs on debt the borrowing room (drawn first).
 * @param r The review.
 * @return True when a purchase is decided; the review ends with it.
 */
static bool BuyCompanyForSale(DirectorReview &r)
{
	if (!r.MayPrey() || IsDigesting(r)) return false;
	for (const DirectorCompanyForSale &sale : r.credit.for_sale) {
		if (!sale.may_buy || sale.price <= 0) continue;
		const DirectorRival *company = r.FindRival(sale.company);
		if (company == nullptr || company->annual_earnings <= 0) continue;
		if (sale.price > Money{MulDivSaturating(static_cast<int64_t>(company->annual_earnings), DIRECTOR_PURCHASE_MAX_EARNINGS_YEARS, 1, Rounding::Down)}) continue;
		const Money own_money = std::min(std::max<Money>(r.budget.own, 0), std::max<Money>(r.budget.liquid, 0));
		const Money draw = std::max<Money>(sale.price - own_money, 0);
		if (draw > 0) {
			if (!r.credit_profile.uses_meridian || draw > r.budget.credit) continue;
			const std::optional<Lender> lender = r.GetCheapestLender(draw, true);
			if (!lender.has_value() || r.GetBankAvailable(*lender) < draw) continue;
			r.DrawForDeal(*lender, draw, r.GetDebtRatio(r.GetTotalDebt() + draw));
		}
		r.Push({DirectorActionKind::BuyCompany, DirectorReason::BuyCompanyForSale, sale.company, static_cast<int64_t>(sale.price), SharePrice{0}, -sale.price,
				ToBasisPoints(static_cast<int64_t>(company->annual_earnings), static_cast<int64_t>(sale.price), Rounding::Down)});
		r.budget.own -= sale.price;
		r.budget.liquid -= sale.price;
		r.decision.memory.months_since_deal = 0;
		r.ended = true;
		return true;
	}
	return false;
}

/**
 * Takeovers, in order: merge what is controlled; raise or withdraw the company's own offers (a director that
 * raids); buy a company in liquidation; launch a tender offer; else raid through the market; then lots at
 * auction that add to a raid.
 * @param r The review.
 */
void ReviewTakeovers(DirectorReview &r)
{
	if (MergeControlled(r)) return;
	/* Only a director that bids manages offers: one that never bids leaves an offer of its company (a player's order) alone. */
	if (MayRaid(r)) ReviewOwnOffers(r);
	if (BuyCompanyForSale(r)) return;
	if (!LaunchTender(r)) Raid(r);
	if (r.ended) return;
	BidForStakes(r);
}
