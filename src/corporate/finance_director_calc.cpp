/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file finance_director_calc.cpp The finance director's review: the assessments, the review's budget and
 * helpers, and the order in which the rule modules decide.
 *
 * One monthly review (DecideDirectorActions()) runs the modules below in this priority order over one
 * #DirectorReview. Each module is in a file of its own and each rule in it says why it acts. Every rule
 * that pays, lends or borrows draws on the review's #DirectorBudget: own money (the spare cash beyond
 * every debt, the reserve and the escrow), cash at hand beyond the reserve and the escrow, and the
 * borrowing room the personality's debt ceiling leaves. A module never spends what an earlier one
 * committed, so the order is the priority:
 *
 *  1. Distress (finance_director_distress.cpp): arrears are cured first, or the company files; on
 *     probation the restructured loan is repaid early.
 *  2. Liquidity (finance_director_equity.cpp): a dividend the cash or the profits do not cover is cut;
 *     investments are sold when the business needs cash.
 *  3. Obligations (finance_director_capital.cpp): what falls due soon (a called loan, a cut line, a
 *     maturity) is met in time; Meridian Capital's covenants are kept clear.
 *  4. Answers (finance_director_lending.cpp, finance_director_takeover.cpp): loan offers and requests
 *     addressed to the company, and tender offers for its holdings.
 *  5. Defence (finance_director_equity.cpp): a threatening stake or offer is answered.
 *  6. Capital structure (finance_director_capital.cpp): borrowing for the business, paying down idle or
 *     excess debt, bonds, pledges.
 *  7. Board meeting (finance_director_equity.cpp): listing, issues, dividend policy.
 *  8. Takeovers (finance_director_takeover.cpp): mergers, tender offers, raids, auction lots for a raid,
 *     companies in liquidation.
 *  9. Lending (finance_director_lending.cpp): loans offered to rivals.
 * 10. Investments (finance_director_invest.cpp): the portfolio, auction lots as investments.
 *
 * In distress (arrears, the court, probation) only the modules that cure or protect run: nothing
 * discretionary happens before the arrears are paid. Every price comes from the markets
 * (#DirectorMarkets): no rule re-derives a system's pricing, and every action is within what the
 * systems accept now (the snapshot's ranges, the markets' quotes), so the shell's commands do not refuse it.
 */

#include "../stdafx.h"
#include "finance_director_review.h"
#include "stock_calc.h"

#include "../safeguards.h"

/** Multiplier of the seed mixing in DeriveDirectorPersonality(): the 32 bit golden ratio, which spreads neighbouring seeds over the whole range. */
static constexpr uint32_t PERSONALITY_SEED_MULTIPLIER = 0x9E37'79B1;
/** Shift of the seed mixing: folds the high bits, which the multiplication fills best, onto the low ones. */
static constexpr int PERSONALITY_SEED_SHIFT = 16;

/**
 * Get the profile of a personality.
 * @param personality The personality; must be valid.
 * @return Its row of #_director_profiles.
 */
const DirectorProfile &GetDirectorProfile(DirectorPersonality personality)
{
	assert(to_underlying(personality) < DIRECTOR_PERSONALITY_COUNT);
	return _director_profiles[std::min<size_t>(to_underlying(personality), DIRECTOR_PERSONALITY_COUNT - 1)];
}

/**
 * Get how a personality uses credit.
 * @param personality The personality; must be valid.
 * @return Its row of #_director_credit_profiles.
 */
const DirectorCreditProfile &GetDirectorCreditProfile(DirectorPersonality personality)
{
	assert(to_underlying(personality) < DIRECTOR_PERSONALITY_COUNT);
	return _director_credit_profiles[std::min<size_t>(to_underlying(personality), DIRECTOR_PERSONALITY_COUNT - 1)];
}

/**
 * Get what an aggression level allows.
 * @param aggression The level; must be valid.
 * @return Its row of #_director_aggression_profiles.
 */
const DirectorAggressionProfile &GetDirectorAggressionProfile(DirectorAggression aggression)
{
	assert(to_underlying(aggression) < DIRECTOR_AGGRESSION_COUNT);
	return _director_aggression_profiles[std::min<size_t>(to_underlying(aggression), DIRECTOR_AGGRESSION_COUNT - 1)];
}

/**
 * Draw a personality; every personality is equally likely.
 * @param random A full-range random number.
 * @return The personality.
 */
DirectorPersonality DrawDirectorPersonality(uint32_t random)
{
	return static_cast<DirectorPersonality>(ScaleRandomNumber(random, DIRECTOR_PERSONALITY_COUNT));
}

/**
 * Draw the personality of a newly founded AI company: one of the personalities the fewest other AI
 * companies have, each of those equally likely. A game with three AIs or more therefore has every
 * personality, and so a contest: somebody who raids, somebody who dilutes, somebody who holds.
 * @param random A full-range random number of the game.
 * @param existing How many other AI companies have each personality.
 * @return The personality.
 */
DirectorPersonality DrawDirectorPersonality(uint32_t random, const DirectorPersonalityCounts &existing)
{
	const uint32_t fewest = *std::ranges::min_element(existing);
	uint32_t candidates = 0;
	for (uint32_t count : existing) {
		if (count == fewest) candidates++;
	}
	uint32_t pick = ScaleRandomNumber(random, candidates);
	for (size_t personality = 0; personality < existing.size(); personality++) {
		if (existing[personality] != fewest) continue;
		if (pick == 0) return static_cast<DirectorPersonality>(personality);
		pick--;
	}
	NOT_REACHED();
}

/**
 * Derive a personality from a number that is saved with the company, for savegames without
 * director data. Mixing first spreads seeds that differ in few bits over all personalities.
 * @param seed The number, e.g. the random part of the founder's name.
 * @return The personality.
 */
DirectorPersonality DeriveDirectorPersonality(uint32_t seed)
{
	uint32_t mixed = seed * PERSONALITY_SEED_MULTIPLIER;
	mixed ^= mixed >> PERSONALITY_SEED_SHIFT;
	mixed *= PERSONALITY_SEED_MULTIPLIER;
	return DrawDirectorPersonality(mixed);
}

/* Assessments. */

/**
 * Work out how much cash a company can spare. The business keeps a reserve at hand: half its
 * maximum loan, or half a year of operating costs (the variable interest included) if that is more.
 * Borrowed money is never spare, nor is cash held in escrow for a tender offer: script AIs often sit on
 * a large loan to build, so only cash beyond the escrow, the total debt (every creditor's) and the
 * reserve is. A company in arrears needs cash until its creditors have collected them: it sells
 * investments, and its dividend is stopped by the exchange.
 * @param own The company.
 * @return Its cash position.
 */
DirectorFinances AssessDirectorFinances(const DirectorOwnCompany &own)
{
	DirectorFinances finances;
	const Money base_reserve = ApplyBasisPoints(own.max_loan, DIRECTOR_RESERVE_MAX_LOAN_SHARE, Rounding::Up);
	const Money cost_reserve = MulDivSaturating(static_cast<int64_t>(std::max<Money>(own.quarterly_costs, 0)), DIRECTOR_RESERVE_QUARTERS, 1, Rounding::Up);
	finances.reserve = std::max(base_reserve, cost_reserve);
	const Money usable = own.cash - std::max<Money>(own.escrow, 0);
	finances.liquid = usable - finances.reserve;
	finances.spare = usable - own.loan - finances.reserve;
	finances.short_of_capital = finances.spare < 0 && own.loan >= ApplyBasisPoints(own.max_loan, DIRECTOR_SHORT_OF_CAPITAL_LOAN_SHARE, Rounding::Up);
	finances.needs_cash = finances.short_of_capital || usable < finances.reserve || own.arrears > 0;
	/* Cash below the reserve means negative spare cash: the shortfall is what brings it back to zero, and at least the arrears. */
	finances.shortfall = finances.needs_cash ? std::max<Money>(std::max<Money>(-finances.spare, 0), own.arrears) : Money{0};
	return finances;
}

/**
 * Work out how dangerous the largest holding of another company is. A holder that could buy
 * control from the float is a contest from 10 % and serious from 25 %; it is critical once the
 * monthly volume lets it complete control within #DIRECTOR_CRITICAL_THREAT_MONTHS, once it has
 * control, or once it bids for control in a tender offer that may succeed. A holder that cannot reach
 * control, because the founder and others keep half, is only watched.
 * @param own The director's company.
 * @param bidder The bidder of the best tender offer for the company that may give it control; invalid for none.
 * @return The threat.
 */
DirectorThreatAssessment AssessDirectorThreat(const DirectorOwnCompany &own, CompanyID bidder)
{
	DirectorThreatAssessment threat;
	if (!own.listed || own.total_shares <= 0) return threat;
	if (bidder != CompanyID::Invalid() && bidder != own.id && bidder < MAX_COMPANIES) {
		threat.holder = bidder;
		threat.stake = GetStakeShare(own.held_by[bidder.base()], own.total_shares);
		threat.level = DirectorThreat::Critical;
		return threat;
	}

	ShareCount largest{0};
	for (CompanyID id = CompanyID::Begin(); id < MAX_COMPANIES; ++id) {
		if (id == own.id || own.held_by[id.base()] <= largest) continue;
		largest = own.held_by[id.base()];
		threat.holder = id;
	}
	threat.stake = GetStakeShare(largest, own.total_shares);
	const StakeLevel level = GetStakeLevel(largest, own.total_shares);
	if (level < StakeLevel::Disclosure) {
		threat.holder = CompanyID::Invalid();
		return threat;
	}

	if (HasMergerControl(largest, own.total_shares)) {
		threat.level = DirectorThreat::Critical;
		return threat;
	}
	if (!CouldWinControl(largest, own.public_float, own.total_shares) || level < StakeLevel::Insider) {
		threat.level = DirectorThreat::Watch;
		return threat;
	}

	const ShareCount missing = ShareCount{own.total_shares.base() / 2 + 1} - largest;
	const ShareCount per_month = std::max(GetMonthlyVolumeCap(own.total_shares), ShareCount{1});
	const int64_t months = MulDivSaturating(missing.base(), 1, per_month.base(), Rounding::Up);
	if (months <= DIRECTOR_CRITICAL_THREAT_MONTHS) {
		threat.level = DirectorThreat::Critical;
	} else {
		threat.level = level >= StakeLevel::Tender ? DirectorThreat::Serious : DirectorThreat::Contested;
	}
	return threat;
}

/**
 * Get what a director expects of a rival's shares over the next year: the dividend yield, and the
 * change of the settled price the exchange's outlook gives (the fading of the sentiment). Being
 * below fair value is no part of it: the market's mood is as likely to sink further as to recover,
 * so only the news, which fades, and the dividend, which is paid, promise anything.
 * @param rival The rival.
 * @return The expected return.
 */
BasisPoints GetDirectorExpectedReturn(const DirectorRival &rival)
{
	return rival.outlook + rival.dividend_yield;
}

/**
 * Get the most total debt a director takes on by its own action: its personality's ceiling, plus what
 * aggressive directors add, of the company's asset value.
 * @param snapshot What the director sees.
 * @return The ceiling; zero without banking or without asset value.
 */
Money GetDirectorDebtCeiling(const DirectorSnapshot &snapshot)
{
	if (!snapshot.credit.banking) return 0;
	const BasisPoints share = GetDirectorCreditProfile(snapshot.personality).debt_ceiling + GetDirectorAggressionProfile(snapshot.aggression).debt_ceiling_bonus;
	return ApplyBasisPoints(std::max<Money>(snapshot.credit.asset_value, 0), share, Rounding::Down);
}

/* The review. */

/**
 * Prepare a review: the budget starts with the spare cash, the cash at hand beyond the reserve and the
 * escrow, and the borrowing room below the debt ceiling.
 * @param snapshot What the director sees.
 * @param markets The markets, for every price.
 */
DirectorReview::DirectorReview(const DirectorSnapshot &snapshot, const DirectorMarkets &markets) :
	snapshot(snapshot), markets(markets), own(snapshot.own), credit(snapshot.credit), profile(GetDirectorProfile(snapshot.personality)),
	credit_profile(GetDirectorCreditProfile(snapshot.personality)), aggression(GetDirectorAggressionProfile(snapshot.aggression)),
	finances(AssessDirectorFinances(snapshot.own)), min_trade(ApplyBasisPoints(this->finances.reserve, DIRECTOR_MIN_TRADE_RESERVE_SHARE, Rounding::Up)),
	dividend(snapshot.own.dividend_per_share), founder_shares(snapshot.own.founder_shares), total_shares(snapshot.own.total_shares)
{
	this->decision.memory = snapshot.memory;
	this->budget.own = std::max<Money>(this->finances.spare, 0);
	this->budget.liquid = this->finances.liquid;
	this->budget.credit = std::max<Money>(GetDirectorDebtCeiling(snapshot) - snapshot.own.loan, 0);
	/* Standing bids are paid at the auction's close and loans offered when the borrower accepts: that money is committed already. */
	Money committed = 0;
	for (const DirectorAuction &lot : snapshot.credit.auctions) committed += lot.own_bid;
	for (const DirectorLoanOffer &offer : snapshot.credit.offers) {
		if (offer.from == snapshot.own.id && offer.by_lender) committed += offer.terms.principal;
	}
	this->budget.own -= committed;
	this->budget.liquid -= committed;
}

/**
 * Add an action.
 * @param action The action.
 */
void DirectorReview::Push(const DirectorAction &action)
{
	this->decision.actions.push_back(action);
}

/**
 * Find another company in the snapshot.
 * @param id The company.
 * @return The company, or nullptr when it is not there.
 */
const DirectorRival *DirectorReview::FindRival(CompanyID id) const
{
	for (const DirectorRival &rival : this->snapshot.rivals) {
		if (rival.id == id) return &rival;
	}
	return nullptr;
}

/**
 * Get what buying shares of another company costs.
 * @param rival The company.
 * @param shares The shares.
 * @return The cost with fees; the most money there is when the exchange would refuse the purchase for another reason than the cash.
 */
Money DirectorReview::GetPurchaseCost(const DirectorRival &rival, int64_t shares) const
{
	if (shares <= 0) return 0;
	const StockQuote quote = this->markets.QuoteTrade(StockTradeAction::Buy, rival.id, ShareCount{shares});
	if (!quote.IsAllowed() && quote.refusal != StockRefusal::NotEnoughCash) return std::numeric_limits<int64_t>::max();
	return -quote.cash;
}

/**
 * Get what selling shares of another company raises.
 * @param rival The company.
 * @param shares The shares.
 * @return The proceeds after fees; zero when the exchange would refuse the sale.
 */
Money DirectorReview::GetSaleProceeds(const DirectorRival &rival, int64_t shares) const
{
	if (shares <= 0) return 0;
	const StockQuote quote = this->markets.QuoteTrade(StockTradeAction::Sell, rival.id, ShareCount{shares});
	return quote.IsAllowed() ? quote.cash : Money{0};
}

/**
 * Get what buying back own shares costs.
 * @param shares The shares.
 * @return The cost with fees; the most money there is when the exchange would refuse the buyback for another reason than the cash.
 */
Money DirectorReview::GetBuybackCost(int64_t shares) const
{
	if (shares <= 0) return 0;
	const StockQuote quote = this->markets.PreviewCapital(StockCapitalAction::Buyback, shares).quote;
	if (!quote.IsAllowed() && quote.refusal != StockRefusal::NotEnoughCash) return std::numeric_limits<int64_t>::max();
	return -quote.cash;
}

/**
 * Get the quarterly payout of a dividend on the shares outstanding at the start of the review.
 * New shares of this review (issue, injection) bring more cash than their dividend; shares
 * bought back take none; so the budget counts the dividend on these shares.
 * @param dividend The dividend per share.
 * @return The payout.
 */
Money DirectorReview::GetPayout(SharePrice dividend) const
{
	return GetDividendPayout(this->own.total_shares, dividend);
}

/**
 * Buy shares of another company, within the budget.
 * @param rival The company.
 * @param shares The shares.
 * @param reason Why.
 * @param detail The figure behind the reason.
 */
void DirectorReview::Buy(const DirectorRival &rival, int64_t shares, DirectorReason reason, BasisPoints detail)
{
	const Money cost = this->GetPurchaseCost(rival, shares);
	this->Push({DirectorActionKind::Buy, reason, rival.id, shares, rival.price, -cost, detail});
	this->budget.own -= cost;
	this->budget.liquid -= cost;
	this->traded.Set(rival.id);
	this->decision.memory.months_held[rival.id] = 0;
}

/**
 * Sell shares of another company. The proceeds are cash at hand, never own money to spend: a sale for
 * cash pays what the business needs.
 * @param rival The company.
 * @param shares The shares.
 * @param reason Why.
 * @param detail The figure behind the reason.
 * @return The proceeds.
 */
Money DirectorReview::Sell(const DirectorRival &rival, int64_t shares, DirectorReason reason, BasisPoints detail)
{
	const Money proceeds = this->GetSaleProceeds(rival, shares);
	this->Push({DirectorActionKind::Sell, reason, rival.id, shares, rival.price, proceeds, detail});
	this->budget.liquid += proceeds;
	this->traded.Set(rival.id);
	return proceeds;
}

/**
 * Buy back own shares: at most what lifts the founder's stake to a target, within the monthly
 * volume and a spending limit. The exchange charges at least fair value.
 * @param reason Why.
 * @param holder The holder a defence answers, or invalid.
 * @param detail The figure behind the reason.
 * @param target_stake The founder stake to reach.
 * @param spend Most the buyback may cost.
 */
void DirectorReview::BuyBack(DirectorReason reason, CompanyID holder, BasisPoints detail, BasisPoints target_stake, Money spend)
{
	const StockRange &range = this->own.buyback_range;
	if (this->buyback_decided || range.IsEmpty() || spend <= 0 || target_stake <= 0) return;
	if (GetStakeShare(this->founder_shares, this->total_shares) >= target_stake) return;

	/* After buying back b shares the founder holds F / (T - b), which reaches the target when b >= T - F / target. */
	const int64_t wanted = this->total_shares.base() - MulDivSaturating(this->founder_shares.base(), BASIS_POINTS_PER_UNIT, target_stake.base(), Rounding::Down);
	auto cost = [&](int64_t shares) { return this->GetBuybackCost(shares); };
	const int64_t shares = GetDirectorAffordableCount(std::min(wanted, range.max), spend, cost);
	if (shares < range.min || cost(shares) < this->min_trade) return;

	const StockQuote quote = this->markets.PreviewCapital(StockCapitalAction::Buyback, shares).quote;
	this->Push({DirectorActionKind::Buyback, reason, holder, shares, quote.price, quote.cash, detail});
	this->budget.own += quote.cash;
	this->budget.liquid += quote.cash;
	this->total_shares -= ShareCount{shares};
	this->buyback_decided = true;
}

/**
 * Set the dividend; once the next dividend is committed, the budget follows the change.
 * @param dividend The new dividend per share.
 * @param reason Why.
 * @param other The holder a defence answers, or invalid.
 * @param detail The figure behind the reason.
 */
void DirectorReview::SetDividend(SharePrice dividend, DirectorReason reason, CompanyID other, BasisPoints detail)
{
	this->Push({DirectorActionKind::SetDividend, reason, other, dividend.base(), this->dividend, -this->GetPayout(dividend), detail});
	if (this->dividend_reserved) this->budget.own += this->GetPayout(this->dividend) - this->GetPayout(dividend);
	if (dividend < this->dividend) this->decision.memory.months_since_dividend_cut = 0;
	this->dividend = dividend;
	this->dividend_decided = true;
}

/**
 * Borrow from a bank: the cash is at hand, the borrowing room shrinks.
 * @param lender The bank.
 * @param amount The principal.
 * @param reason Why.
 * @param detail The figure behind the reason (the rate, a debt ratio).
 */
void DirectorReview::Draw(Lender lender, Money amount, DirectorReason reason, BasisPoints detail)
{
	DirectorAction action{DirectorActionKind::Draw, reason, CompanyID::Invalid(), static_cast<int64_t>(amount), SharePrice{0}, amount, detail};
	action.lender = lender;
	this->Push(action);
	this->budget.liquid += amount;
	this->budget.credit -= amount;
	this->borrowed += amount;
	this->bank_change[to_underlying(lender)] += amount;
}

/**
 * Borrow from a bank to pay for a deal (a raid's shares, a merger, a company for sale): the money is committed
 * to the deal, so it counts as money the deal may spend.
 * @param lender The bank.
 * @param amount The principal.
 * @param detail The debt against the asset value afterwards.
 */
void DirectorReview::DrawForDeal(Lender lender, Money amount, BasisPoints detail)
{
	this->Draw(lender, amount, DirectorReason::BorrowForDeal, detail);
	this->budget.own += amount;
}

/**
 * Repay a bank out of the cash at hand. The borrowing room it frees is not reused in the same review.
 * @param lender The bank.
 * @param amount The principal.
 * @param reason Why.
 * @param detail The figure behind the reason.
 */
void DirectorReview::Repay(Lender lender, Money amount, DirectorReason reason, BasisPoints detail)
{
	DirectorAction action{DirectorActionKind::Repay, reason, CompanyID::Invalid(), static_cast<int64_t>(amount), SharePrice{0}, -amount, detail};
	action.lender = lender;
	this->Push(action);
	this->budget.liquid -= amount;
	this->borrowed -= amount;
	this->bank_change[to_underlying(lender)] -= amount;
}

/**
 * Repay a loan from a company out of the cash at hand, when the system accepts the repayment.
 * @param loan The loan.
 * @param amount The principal.
 * @param reason Why.
 */
void DirectorReview::RepayCompanyLoan(const DirectorCompanyLoan &loan, Money amount, DirectorReason reason)
{
	CompanyLoanTerms terms;
	terms.principal = amount;
	if (amount <= 0 || !this->markets.QuoteLoan(CompanyLoanAction::Repay, CompanyID::Invalid(), loan.id, terms).IsAllowed()) return;
	DirectorAction action{DirectorActionKind::RepayLoan, reason, loan.counterparty, static_cast<int64_t>(amount), SharePrice{0}, -amount, loan.rate};
	action.subject = loan.id;
	this->Push(action);
	this->budget.liquid -= amount;
	this->borrowed -= amount;
	this->loans_repaid.emplace_back(loan.id, amount);
}

/**
 * Get what the company owes a bank after this review's draws and repayments.
 * @param lender The bank.
 * @return The principal.
 */
Money DirectorReview::GetBankDrawn(Lender lender) const
{
	return std::max<Money>(this->credit.banks[to_underlying(lender)].drawn + this->bank_change[to_underlying(lender)], 0);
}

/**
 * Get what the company may repay a bank in this review: what it owed at the start, less what the review
 * repaid. Money drawn in the same review is not repaid again at once (no churn).
 * @param lender The bank.
 * @return The principal.
 */
Money DirectorReview::GetRepayableBankDebt(Lender lender) const
{
	return std::min(this->credit.banks[to_underlying(lender)].drawn, this->GetBankDrawn(lender));
}

/**
 * Get what a bank still lends after this review's draws (repayments do not free a limit within the review).
 * @param lender The bank.
 * @return What may be drawn.
 */
Money DirectorReview::GetBankAvailable(Lender lender) const
{
	return std::max<Money>(this->credit.banks[to_underlying(lender)].available - std::max<Money>(this->bank_change[to_underlying(lender)], 0), 0);
}

/**
 * Get what the company owes on a loan from a company after this review's repayments.
 * @param loan The loan.
 * @return The principal.
 */
Money DirectorReview::GetLoanOwed(const DirectorCompanyLoan &loan) const
{
	Money owed = loan.principal;
	for (const auto &[id, amount] : this->loans_repaid) {
		if (id == loan.id) owed -= amount;
	}
	return std::max<Money>(owed, 0);
}

/**
 * Get how many shares of a holding may be sold now: the free part (pledged shares cannot be sold), within the month's volume.
 * @param rival The issuer.
 * @return The shares.
 */
int64_t DirectorReview::GetSellableShares(const DirectorRival &rival) const
{
	return std::min<int64_t>((rival.held - rival.pledged).base(), rival.sell_max);
}

/**
 * Check whether a holding serves a purpose beyond its return: the raid's target, a company it controls, or
 * the target of its own open tender offer. It is sold last.
 * @param rival The issuer.
 * @return True when strategic.
 */
bool DirectorReview::IsStrategicHolding(const DirectorRival &rival) const
{
	if (rival.id == this->decision.memory.raid_target || HasMergerControl(rival.held, rival.total_shares)) return true;
	for (const DirectorTenderOffer &offer : this->credit.tenders_open) {
		if (offer.bidder == this->own.id && offer.target == rival.id) return true;
	}
	return false;
}

/**
 * Sell free holdings until an amount is raised, the least important first: investments in company
 * order, then (when allowed) strategic stakes. Each holding is sold once, within the month's volume.
 * @param missing The amount to raise.
 * @param reason Why.
 * @param strategic_too Whether strategic holdings may be sold as well.
 * @return What the sales raise.
 */
Money DirectorReview::RaiseCashFromHoldings(Money missing, DirectorReason reason, bool strategic_too)
{
	Money raised = 0;
	for (const bool strategic : {false, true}) {
		if (strategic && !strategic_too) break;
		for (const DirectorRival &rival : this->snapshot.rivals) {
			if (raised >= missing) return raised;
			if (this->traded.Test(rival.id) || this->IsStrategicHolding(rival) != strategic) continue;
			const int64_t sellable = this->GetSellableShares(rival);
			if (sellable <= 0) continue;
			const int64_t shares = GetDirectorSharesRaising(sellable, missing - raised, [&](int64_t count) { return this->GetSaleProceeds(rival, count); });
			if (shares > 0) raised += this->Sell(rival, shares, reason, BASIS_POINTS_NONE);
		}
	}
	return raised;
}

/**
 * Get the company's total debt after this review's borrowing and repayments.
 * @return The debt.
 */
Money DirectorReview::GetTotalDebt() const
{
	return this->own.loan + this->borrowed;
}

/**
 * Get a debt as a share of the company's asset value.
 * @param debt The debt.
 * @return The ratio; the largest ratio there is without asset value.
 */
BasisPoints DirectorReview::GetDebtRatio(Money debt) const
{
	if (this->credit.asset_value <= 0) return debt > 0 ? BasisPoints{INT32_MAX} : BASIS_POINTS_NONE;
	return ToBasisPoints(static_cast<int64_t>(debt), static_cast<int64_t>(this->credit.asset_value), Rounding::Up);
}

/**
 * Get the most total debt the director takes on by its own action (GetDirectorDebtCeiling()).
 * @return The ceiling.
 */
Money DirectorReview::GetDebtCeiling() const
{
	return GetDirectorDebtCeiling(this->snapshot);
}

/**
 * Get the total debt the director thinks healthy at this point of the cycle: it borrows for the business
 * up to it and pays down above it.
 * @return The target; zero without banking.
 */
Money DirectorReview::GetDebtTarget() const
{
	if (!this->credit.banking) return 0;
	const BasisPoints share = this->credit_profile.debt_target[std::min<size_t>(to_underlying(this->snapshot.phase), CLIMATE_PHASE_COUNT - 1)];
	return std::min(ApplyBasisPoints(std::max<Money>(this->credit.asset_value, 0), share, Rounding::Down), this->GetDebtCeiling());
}

/**
 * Check whether the director may prey on rivals: tender offers, purchases of companies in liquidation,
 * loans to win a rival. Passive directors never do.
 * @return True when the setting allows it.
 */
bool DirectorReview::MayPrey() const
{
	return this->aggression.preys;
}

/**
 * Get the cash the raid of a director that borrows for raids spends on shares this month (Raid()): the
 * shares it may still buy towards #DIRECTOR_RAID_STAKE. Such a raid pays with the cash at hand before it
 * draws, so that cash is not idle: repaid, the raid would only borrow it again.
 * @return The amount; zero when the director is not raiding on borrowed money.
 */
Money DirectorReview::GetRaidSpend() const
{
	if (!this->credit_profile.borrows_for_raids || !this->MayPrey()) return 0;
	const DirectorRival *target = this->FindRival(this->decision.memory.raid_target);
	if (target == nullptr || HasMergerControl(target->held, target->total_shares)) return 0;
	for (const DirectorTenderOffer &offer : this->credit.tenders_open) {
		if (offer.target == target->id) return 0;
	}
	const int64_t most = std::min((GetSharesForStake(target->total_shares, DIRECTOR_RAID_STAKE) - target->held).base(), target->buy_max);
	return most > 0 ? this->GetPurchaseCost(*target, most) : Money{0};
}

/**
 * Check whether the company is in distress: in arrears with any creditor, before the court, or on
 * probation. Then only the modules that cure or protect run.
 * @return True in distress.
 */
bool DirectorReview::IsDistressed() const
{
	return this->own.arrears > 0 || this->credit.distress.rung != InsolvencyRung::Solvent;
}

/**
 * Check whether Meridian Capital's covenants are close to breaking: the company is
 * #DIRECTOR_COVENANT_GRADE_HEADROOM grades from the grade covenant, or its leverage headroom is less than
 * #DIRECTOR_COVENANT_DEBT_HEADROOM of the loan (or of the reserve, without a loan). The director borrows
 * nothing more from Meridian then, and pays its loan down.
 * @return True when tight.
 */
bool DirectorReview::IsMeridianCovenantTight() const
{
	const DirectorBank &meridian = this->credit.banks[to_underlying(Lender::MeridianCapital)];
	if (!meridian.covenants) return false;
	return meridian.covenant_grade_headroom <= DIRECTOR_COVENANT_GRADE_HEADROOM ||
			meridian.covenant_debt_headroom < ApplyBasisPoints(std::max<Money>(meridian.drawn, this->finances.reserve), DIRECTOR_COVENANT_DEBT_HEADROOM, Rounding::Up);
}

/**
 * Choose the bank to borrow from: the cheapest that lends the amount now, else the one that lends the
 * most. The Crown's loan is the script AI's to manage; Meridian Capital's dear money only for a
 * personality that takes it.
 * @param amount What is to be borrowed.
 * @param for_deal Whether it pays for a deal rather than for the business (no difference yet in the banks, kept for the log).
 * @return The bank, or std::nullopt when none lends anything.
 */
std::optional<Lender> DirectorReview::GetCheapestLender(Money amount, [[maybe_unused]] bool for_deal) const
{
	if (!this->credit.banking) return std::nullopt;
	std::optional<Lender> best;
	for (const Lender lender : {Lender::UnionCommercial, Lender::MeridianCapital}) {
		if (lender == Lender::MeridianCapital && (!this->credit_profile.uses_meridian || this->IsMeridianCovenantTight())) continue;
		const DirectorBank &bank = this->credit.banks[to_underlying(lender)];
		const Money available = this->GetBankAvailable(lender);
		if (bank.draw_refusal != BankRefusal::None || available <= 0) continue;
		if (!best.has_value()) {
			best = lender;
			continue;
		}
		const DirectorBank &chosen = this->credit.banks[to_underlying(*best)];
		const Money chosen_available = this->GetBankAvailable(*best);
		const bool covers = available >= amount;
		const bool chosen_covers = chosen_available >= amount;
		if ((covers && !chosen_covers) || (covers == chosen_covers && (covers ? bank.rate < chosen.rate : available > chosen_available))) best = lender;
	}
	return best;
}

/**
 * Count the months the memory measures.
 * @param review The review.
 */
static void AgeDirectorMemory(DirectorReview &review)
{
	DirectorMemory &memory = review.decision.memory;
	auto age = [](uint8_t &months) {
		if (months < UINT8_MAX) months++;
	};
	age(memory.months_since_dividend_cut);
	age(memory.months_since_defence);
	age(memory.months_since_borrowing);
	age(memory.months_since_bond);
	age(memory.months_since_deal);
	age(memory.months_since_loan_offer);
	if (!review.own.listed && !review.own.ipo_range.IsEmpty()) {
		age(memory.months_eligible);
	} else {
		memory.months_eligible = 0;
	}
	for (CompanyID id = CompanyID::Begin(); id < MAX_COMPANIES; ++id) {
		const DirectorRival *rival = review.FindRival(id);
		if (rival != nullptr && rival->held > 0) {
			age(memory.months_held[id]);
		} else {
			memory.months_held[id] = 0;
		}
	}
}

/** One rule module and whether it runs while the company is in distress. */
struct DirectorModule {
	void (*review)(DirectorReview &review); ///< The module.
	bool in_distress; ///< Whether it runs in distress: it cures, protects or only answers.
};

/** The modules, in priority order: an earlier module spends first. */
static constexpr std::array<DirectorModule, 11> DIRECTOR_MODULES{{
	{ReviewDistress, true},
	{ReviewLiquidity, true},
	{ReviewObligations, true},
	{ReviewLoanAnswers, true},
	{ReviewTenderHoldings, true},
	{ReviewDefence, false},
	{ReviewCapitalStructure, false},
	{ReviewBoardMeeting, false},
	{ReviewTakeovers, false},
	{ReviewLending, false},
	{ReviewInvestments, false},
}};

/**
 * Decide what a finance director does in one monthly review: the modules in their priority order, each
 * spending from what the ones before left; in distress only those that cure or protect.
 * @param snapshot What the director sees.
 * @param markets The markets, which price every action the director considers.
 * @return The actions, in execution order, and the director's memory for the next review.
 */
DirectorDecision DecideDirectorActions(const DirectorSnapshot &snapshot, const DirectorMarkets &markets)
{
	DirectorReview review(snapshot, markets);
	AgeDirectorMemory(review);
	const bool distressed = review.IsDistressed();
	for (const DirectorModule &module : DIRECTOR_MODULES) {
		if (distressed && !module.in_distress) continue;
		module.review(review);
		if (review.ended) break;
	}
	return review.decision;
}

/**
 * Decide what a director does before the insolvency court, ahead of its review. In proceedings the
 * court decides and every capital-market action is refused: the director stands aside. A company in
 * arrears that will default next month (it may still restructure) and cannot raise the arrears from its
 * cash and the sale of its shareholdings files for restructuring now: the settlement comes a month
 * sooner, with a month less of arrears, instead of drifting into the court's hands at the default. A
 * company that may still pay never files, and one that may not restructure (liquidation awaits) cannot.
 * @param view What the director sees of its company's standing.
 * @return The decision.
 */
DirectorCourtDecision DecideDirectorCourtAction(const DirectorInsolvencyView &view)
{
	if (view.rung == InsolvencyRung::Restructuring || view.rung == InsolvencyRung::Liquidation) return DirectorCourtDecision::StandAside;
	if (view.rung != InsolvencyRung::Arrears || !view.may_file || view.arrears <= 0) return DirectorCourtDecision::CarryOn;
	if (view.months_to_deadline > DIRECTOR_FILE_MONTHS_BEFORE_DEFAULT) return DirectorCourtDecision::CarryOn;
	if (std::max<Money>(view.cash, 0) + std::max<Money>(view.sellable, 0) >= view.arrears) return DirectorCourtDecision::CarryOn;
	return DirectorCourtDecision::File;
}

/**
 * Decide whether a director tenders its company's shares to a tender offer: the obviously sensible sale.
 * It tenders every free share when the offer pays at least #DIRECTOR_TENDER_MIN_PREMIUM over what they are
 * worth (the higher of the market price without the offer and the fair value), unless the company could
 * contend for the target itself (a quarter of its shares, the level from which it may bid) or the director
 * raids it. It never takes a tender back: an offer's price only rises.
 * @param view What the director sees of the offer.
 * @return The shares to tender in all; zero to leave the tender as it is.
 */
ShareCount DecideDirectorTender(const DirectorTenderView &view)
{
	if (view.raid_target || view.free <= 0 || view.tendered >= view.free) return ShareCount{0};
	if (view.stake >= GetStakeThreshold(StakeLevel::Tender)) return ShareCount{0};
	const SharePrice worth = std::max(view.market_price, view.fair_value);
	if (view.offer_price < ScaleSharePrice(worth, BASIS_POINTS_FULL + DIRECTOR_TENDER_MIN_PREMIUM, Rounding::Up)) return ShareCount{0};
	return view.free;
}

/* Kinds of action, for the tests and the log. */

/**
 * Check whether an action is discretionary: it spends the company's own money or takes on a new risk,
 * which a company in distress never does before its arrears are cured.
 * @param action The action.
 * @return True for purchases, bids, loans made, offers, mergers, buybacks, issues of bonds, borrowing for
 *         the business or a deal, pledges and dividend rises; false for what cures, protects or answers.
 */
bool IsDirectorActionDiscretionary(const DirectorAction &action)
{
	switch (action.kind) {
		case DirectorActionKind::Buy:
		case DirectorActionKind::Merge:
		case DirectorActionKind::Bid:
		case DirectorActionKind::OfferLoan:
		case DirectorActionKind::RequestLoan:
		case DirectorActionKind::LaunchTender:
		case DirectorActionKind::RaiseTender:
		case DirectorActionKind::BuyCompany:
		case DirectorActionKind::Buyback:
		case DirectorActionKind::IssueBond:
		case DirectorActionKind::Pledge:
		case DirectorActionKind::Ipo:
		case DirectorActionKind::Issue:
			return true;
		case DirectorActionKind::AcceptLoan:
			return action.reason == DirectorReason::AcceptRequest;
		case DirectorActionKind::Draw:
			return action.reason == DirectorReason::BorrowForBusiness || action.reason == DirectorReason::BorrowForDeal;
		case DirectorActionKind::SetDividend:
			return SharePrice{action.amount} > action.price;
		default:
			return false;
	}
}

/**
 * Check whether an action adds to the company's debt.
 * @param action The action.
 * @return True for draws, bonds sold, loans asked for or taken, and a tender offer's financing.
 */
bool IsDirectorActionBorrowing(const DirectorAction &action)
{
	switch (action.kind) {
		case DirectorActionKind::Draw:
		case DirectorActionKind::IssueBond:
		case DirectorActionKind::RequestLoan:
			return true;
		case DirectorActionKind::AcceptLoan:
			return action.reason == DirectorReason::AcceptOffer;
		case DirectorActionKind::LaunchTender:
		case DirectorActionKind::RaiseTender:
			return action.borrow > 0;
		default:
			return false;
	}
}

/**
 * Check whether an action preys on a rival: it is a step towards control of another company, or a loan
 * made because a default would deliver the borrower. Passive directors never take one.
 * @param action The action.
 * @return True for raids, tender offers, mergers, purchases of companies, auction lots for a raid, loans to weak rivals and loans asked for a raid.
 */
bool IsDirectorActionPredatory(const DirectorAction &action)
{
	switch (action.kind) {
		case DirectorActionKind::LaunchTender:
		case DirectorActionKind::RaiseTender:
		case DirectorActionKind::Merge:
		case DirectorActionKind::BuyCompany:
			return true;
		case DirectorActionKind::Buy:
			return action.reason == DirectorReason::BuyTowardsControl || action.reason == DirectorReason::BuyToehold;
		case DirectorActionKind::Bid:
			return action.reason == DirectorReason::BidForStake;
		case DirectorActionKind::OfferLoan:
			return action.reason == DirectorReason::OfferToWeakRival;
		case DirectorActionKind::RequestLoan:
			return action.reason == DirectorReason::AskForDealLoan;
		default:
			return false;
	}
}
