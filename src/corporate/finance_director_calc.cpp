/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file finance_director_calc.cpp The rules of the finance director: why a director does what it does.
 *
 * One monthly review (DirectorReview::Run()) applies the rules below in this order. Each rule is
 * one method and its comment says why it acts. Every rule that spends draws on the review's budget,
 * which starts as the spare cash (AssessDirectorFinances()) less the next dividend, so a director
 * never spends what the transport business needs, whatever the script AI is doing with the rest.
 * Every price comes from the exchange (#DirectorExchange): no rule re-derives the exchange's pricing.
 *
 *  1. Liquidity: a dividend the spare cash or the retained profits do not cover is cut; investments are sold when the business needs cash.
 *  2. Defence: a threatening stake is answered by a founder injection, a buyback or a dividend rise, by personality.
 *  3. Board meeting (quarterly, staggered by company): listing, follow-on issue, dividend policy.
 *  4. Raid: a stake towards control of a vulnerable rival, and its merger once controlled and affordable.
 *  5. Investments: holdings are sold when they are dear or their outlook turned (after a holding
 *     period), the rival with the best outlook is bought when it promises clearly more than the fees.
 *
 * Every action is within what the exchange accepts now (the ranges in the snapshot), so the shell's
 * commands do not refuse it.
 */

#include "../stdafx.h"
#include "finance_director_calc.h"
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

/* Small helpers. */

/**
 * Check whether the economy is in a slump, when shares are cheap and listings sell badly.
 * @param phase The phase of the business cycle.
 * @return True in a recession or a depression.
 */
static bool IsSlump(ClimatePhase phase)
{
	return phase == ClimatePhase::Recession || phase == ClimatePhase::Depression;
}

/**
 * Round a dividend down to whole pennies.
 * @param dividend The dividend per share; not negative.
 * @return The rounded dividend.
 */
static SharePrice RoundDividend(SharePrice dividend)
{
	return SharePrice{dividend.base() - dividend.base() % DIRECTOR_DIVIDEND_STEP.base()};
}

/**
 * Find the largest count whose cost fits a budget.
 * @param most The largest count considered.
 * @param budget The budget.
 * @param cost The cost of a count; must not fall as the count grows.
 * @return The count in [0, most]; 0 when not even one fits.
 */
template <typename TCost>
static int64_t GetAffordableShares(int64_t most, Money budget, TCost &&cost)
{
	if (most <= 0 || budget <= 0) return 0;
	if (cost(most) <= budget) return most;
	/* Invariant: lo fits (cost(0) is zero), hi does not. */
	int64_t lo = 0;
	int64_t hi = most;
	while (hi - lo > 1) {
		const int64_t mid = lo + (hi - lo) / 2;
		if (cost(mid) <= budget) {
			lo = mid;
		} else {
			hi = mid;
		}
	}
	return lo;
}

/**
 * Find the smallest count whose sale raises an amount.
 * @param most The largest count considered.
 * @param target The amount.
 * @param proceeds The proceeds of a count; must not fall as the count grows.
 * @return The count in [0, most]; \a most when even that does not raise enough.
 */
template <typename TProceeds>
static int64_t GetSharesRaising(int64_t most, Money target, TProceeds &&proceeds)
{
	if (most <= 0 || target <= 0) return 0;
	if (proceeds(most) <= target) return most;
	/* Invariant: lo raises too little, hi raises enough. */
	int64_t lo = 0;
	int64_t hi = most;
	while (hi - lo > 1) {
		const int64_t mid = lo + (hi - lo) / 2;
		if (proceeds(mid) >= target) {
			hi = mid;
		} else {
			lo = mid;
		}
	}
	return hi;
}

/* Assessments. */

/**
 * Work out how much cash a company can spare. The business keeps a reserve at hand: half its
 * maximum loan, or half a year of operating costs (the variable interest included) if that is more.
 * Borrowed money is never spare: script AIs often sit on a large loan to build, so only cash beyond
 * the total debt (every bank's) and the reserve is. A company in arrears needs cash until the banks
 * have collected them: it sells investments, and its dividend is stopped by the exchange.
 * @param own The company.
 * @return Its cash position.
 */
DirectorFinances AssessDirectorFinances(const DirectorOwnCompany &own)
{
	DirectorFinances finances;
	const Money base_reserve = ApplyBasisPoints(own.max_loan, DIRECTOR_RESERVE_MAX_LOAN_SHARE, Rounding::Up);
	const Money cost_reserve = MulDivSaturating(static_cast<int64_t>(std::max<Money>(own.quarterly_costs, 0)), DIRECTOR_RESERVE_QUARTERS, 1, Rounding::Up);
	finances.reserve = std::max(base_reserve, cost_reserve);
	finances.spare = own.cash - own.loan - finances.reserve;
	finances.short_of_capital = finances.spare < 0 && own.loan >= ApplyBasisPoints(own.max_loan, DIRECTOR_SHORT_OF_CAPITAL_LOAN_SHARE, Rounding::Up);
	finances.needs_cash = finances.short_of_capital || own.cash < finances.reserve || own.arrears > 0;
	/* Cash below the reserve means negative spare cash: the shortfall is what brings it back to zero, and at least the arrears. */
	finances.shortfall = finances.needs_cash ? std::max<Money>(std::max<Money>(-finances.spare, 0), own.arrears) : Money{0};
	return finances;
}

/**
 * Work out how dangerous the largest holding of another company is. A holder that could buy
 * control from the float is a contest from 10 % and serious from 25 %; it is critical once the
 * monthly volume lets it complete control within #DIRECTOR_CRITICAL_THREAT_MONTHS, or once it has
 * control. A holder that cannot reach control, because the founder and others keep half, is only
 * watched.
 * @param own The director's company.
 * @return The threat.
 */
DirectorThreatAssessment AssessDirectorThreat(const DirectorOwnCompany &own)
{
	DirectorThreatAssessment threat;
	if (!own.listed || own.total_shares <= 0) return threat;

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

/* The review. */

/** One monthly review of a director: applies the rules in order and collects the actions. */
class DirectorReview {
public:
	/**
	 * Prepare a review.
	 * @param snapshot What the director sees.
	 * @param exchange The exchange, for every price.
	 */
	DirectorReview(const DirectorSnapshot &snapshot, const DirectorExchange &exchange) :
		snapshot(snapshot), exchange(exchange), own(snapshot.own), profile(GetDirectorProfile(snapshot.personality)), aggression(GetDirectorAggressionProfile(snapshot.aggression)),
		finances(AssessDirectorFinances(snapshot.own)), budget(std::max<Money>(this->finances.spare, 0)),
		min_trade(ApplyBasisPoints(this->finances.reserve, DIRECTOR_MIN_TRADE_RESERVE_SHARE, Rounding::Up)),
		dividend(snapshot.own.dividend_per_share), founder_shares(snapshot.own.founder_shares), total_shares(snapshot.own.total_shares)
	{
		this->decision.memory = snapshot.memory;
	}

	/**
	 * Run the review.
	 * @return The actions and the memory for the next review.
	 */
	DirectorDecision Run()
	{
		this->AgeMemory();
		this->ProtectLiquidity();
		this->Defend();
		if (this->snapshot.board_meeting) this->HoldBoardMeeting();
		if (this->Raid()) return this->decision;
		this->Invest();
		return this->decision;
	}

private:
	const DirectorSnapshot &snapshot; ///< What the director sees.
	const DirectorExchange &exchange; ///< The exchange, for every price.
	const DirectorOwnCompany &own; ///< The director's company.
	const DirectorProfile &profile; ///< How its personality behaves.
	const DirectorAggressionProfile &aggression; ///< What the aggression setting allows.
	const DirectorFinances finances; ///< The company's cash position at the start of the review.
	Money budget; ///< Spare cash not yet committed in this review; the next dividend is committed first. Negative when a dividend kept takes some of the reserve: nothing may be spent then.
	const Money min_trade; ///< Smallest trade worth making.
	SharePrice dividend; ///< The dividend per share after this review's actions.
	ShareCount founder_shares; ///< Founder shares after this review's actions.
	ShareCount total_shares; ///< Shares outstanding after this review's actions.
	DirectorDecision decision{}; ///< The actions so far, and the memory.
	CompanyMask traded{}; ///< Companies whose shares were traded in this review: at most one trade each, so the monthly volume of the snapshot and the exchange's quotes hold.
	bool dividend_reserved = false; ///< Whether the budget has the next dividend committed; from then on a change of the dividend changes the budget.
	bool dividend_decided = false; ///< Whether this review set the dividend already.
	bool buyback_decided = false; ///< Whether this review bought back shares already (one buyback within one monthly volume).
	bool injection_decided = false; ///< Whether this review injected fortune already: the exchange's quotes of the company's capital are for the shares before it.

	/**
	 * Add an action.
	 * @param action The action.
	 */
	void Push(const DirectorAction &action)
	{
		this->decision.actions.push_back(action);
	}

	/**
	 * Find another company in the snapshot.
	 * @param id The company.
	 * @return The company, or nullptr when it is not there.
	 */
	const DirectorRival *FindRival(CompanyID id) const
	{
		for (const DirectorRival &rival : this->snapshot.rivals) {
			if (rival.id == id) return &rival;
		}
		return nullptr;
	}

	/** Count the months the memory measures. */
	void AgeMemory()
	{
		DirectorMemory &memory = this->decision.memory;
		auto age = [](uint8_t &months) {
			if (months < UINT8_MAX) months++;
		};
		age(memory.months_since_dividend_cut);
		age(memory.months_since_defence);
		if (!this->own.listed && !this->own.ipo_range.IsEmpty()) {
			age(memory.months_eligible);
		} else {
			memory.months_eligible = 0;
		}
		for (CompanyID id = CompanyID::Begin(); id < MAX_COMPANIES; ++id) {
			const DirectorRival *rival = this->FindRival(id);
			if (rival != nullptr && rival->held > 0) {
				age(memory.months_held[id]);
			} else {
				memory.months_held[id] = 0;
			}
		}
	}

	/* Prices, all quoted by the exchange. */

	/**
	 * Get what buying shares of another company costs.
	 * @param rival The company.
	 * @param shares The shares.
	 * @return The cost with fees; the most money there is when the exchange would refuse the purchase for another reason than the cash.
	 */
	Money GetPurchaseCost(const DirectorRival &rival, int64_t shares) const
	{
		if (shares <= 0) return 0;
		const StockQuote quote = this->exchange.QuoteTrade(StockTradeAction::Buy, rival.id, ShareCount{shares});
		if (!quote.IsAllowed() && quote.refusal != StockRefusal::NotEnoughCash) return std::numeric_limits<int64_t>::max();
		return -quote.cash;
	}

	/**
	 * Get what selling shares of another company raises.
	 * @param rival The company.
	 * @param shares The shares.
	 * @return The proceeds after fees; zero when the exchange would refuse the sale.
	 */
	Money GetSaleProceeds(const DirectorRival &rival, int64_t shares) const
	{
		if (shares <= 0) return 0;
		const StockQuote quote = this->exchange.QuoteTrade(StockTradeAction::Sell, rival.id, ShareCount{shares});
		return quote.IsAllowed() ? quote.cash : Money{0};
	}

	/**
	 * Get what buying back own shares costs.
	 * @param shares The shares.
	 * @return The cost with fees; the most money there is when the exchange would refuse the buyback for another reason than the cash.
	 */
	Money GetBuybackCost(int64_t shares) const
	{
		if (shares <= 0) return 0;
		const StockQuote quote = this->exchange.PreviewCapital(StockCapitalAction::Buyback, shares).quote;
		if (!quote.IsAllowed() && quote.refusal != StockRefusal::NotEnoughCash) return std::numeric_limits<int64_t>::max();
		return -quote.cash;
	}

	/* Dividends. */

	/**
	 * Get the quarterly payout of a dividend on the shares outstanding at the start of the review.
	 * New shares of this review (issue, injection) bring more cash than their dividend; shares
	 * bought back take none; so the budget counts the dividend on these shares.
	 * @param dividend The dividend per share.
	 * @return The payout.
	 */
	Money GetPayout(SharePrice dividend) const
	{
		return GetDividendPayout(this->own.total_shares, dividend);
	}

	/**
	 * Get the largest dividend the retained earnings pay for #DIRECTOR_DIVIDEND_COVER_QUARTERS: a
	 * director starts or raises a dividend only as far as the profits already earned keep it going
	 * for a year.
	 * @return The dividend per share; zero without retained earnings.
	 */
	SharePrice GetDividendCoveredForAYear() const
	{
		if (this->own.total_shares <= 0) return SharePrice{0};
		const Money per_quarter = MulDivSaturating(static_cast<int64_t>(std::max<Money>(this->own.retained_earnings, 0)), 1, DIRECTOR_DIVIDEND_COVER_QUARTERS, Rounding::Down);
		return std::min(GetLargestDividendCovered(per_quarter, this->own.total_shares), this->GetDividendLimit());
	}

	/**
	 * Get the largest dividend the exchange accepts now: what the retained earnings pay for one quarter.
	 * @return The dividend per share.
	 */
	SharePrice GetDividendLimit() const
	{
		return this->own.dividend_range.IsEmpty() ? SharePrice{0} : SharePrice{this->own.dividend_range.max};
	}

	/**
	 * Get the dividend the policy aims at: the profile's share of the trailing earnings, but one
	 * quarter's payout at most #DIRECTOR_DIVIDEND_SPARE_SHARE of the spare cash, and no more than the
	 * retained earnings keep going for a year.
	 * @return The dividend per share, in whole pennies; zero without earnings, spare cash or retained earnings.
	 */
	SharePrice GetTargetDividend() const
	{
		if (this->own.total_shares <= 0) return SharePrice{0};
		const Money annual = ApplyBasisPoints(std::max<Money>(this->own.annual_earnings, 0), this->profile.payout_ratio, Rounding::Down);
		const Money from_earnings = MulDivSaturating(static_cast<int64_t>(annual), 1, STOCK_QUARTERS_PER_YEAR, Rounding::Down);
		const Money from_cash = ApplyBasisPoints(std::max<Money>(this->finances.spare, 0), DIRECTOR_DIVIDEND_SPARE_SHARE, Rounding::Down);
		const SharePrice from_money = GetPricePerShare(std::min(from_earnings, from_cash), this->own.total_shares, Rounding::Down);
		return RoundDividend(std::min(from_money, this->GetDividendCoveredForAYear()));
	}

	/**
	 * Check whether the company can pay a higher dividend: the business must be comfortably in
	 * cash (#DIRECTOR_DIVIDEND_COMFORT_RESERVES), the payout must stay within the policy's share of
	 * the spare cash, the retained earnings must keep it going for a year, and the increase must
	 * fit the budget.
	 * @param raised The higher dividend.
	 * @return True when affordable.
	 */
	bool IsDividendAffordable(SharePrice raised) const
	{
		const Money comfort{MulDivSaturating(static_cast<int64_t>(this->finances.reserve), DIRECTOR_DIVIDEND_COMFORT_RESERVES, 1, Rounding::Up)};
		if (this->finances.spare < comfort || raised > this->GetDividendCoveredForAYear()) return false;
		const Money payout = this->GetPayout(raised);
		if (payout > ApplyBasisPoints(std::max<Money>(this->finances.spare, 0), DIRECTOR_DIVIDEND_SPARE_SHARE, Rounding::Down)) return false;
		return payout - this->GetPayout(this->dividend) <= this->budget;
	}

	/**
	 * Get the annual yield of a dividend at the settled price.
	 * @param dividend The quarterly dividend per share.
	 * @return The yield; zero without a price.
	 */
	BasisPoints GetAnnualYield(SharePrice dividend) const
	{
		return GetDividendYield(dividend, this->own.price);
	}

	/**
	 * Get the payout from which a dividend already paid is cut at once: the spare cash plus part of
	 * the reserve, so that the cash after the payout still covers the loan and the rest of the reserve.
	 * @return The largest quarterly payout kept; negative when the cash is short of that already.
	 */
	Money GetLargestKeptPayout() const
	{
		return this->finances.spare + ApplyBasisPoints(this->finances.reserve, DIRECTOR_DIVIDEND_CUT_RESERVE_SHARE, Rounding::Down);
	}

	/**
	 * Set the dividend; once the next dividend is committed, the budget follows the change.
	 * @param dividend The new dividend per share.
	 * @param reason Why.
	 * @param other The holder a defence answers, or invalid.
	 * @param detail The figure behind the reason.
	 */
	void SetDividend(SharePrice dividend, DirectorReason reason, CompanyID other, BasisPoints detail)
	{
		this->Push({DirectorActionKind::SetDividend, reason, other, dividend.base(), this->dividend, -this->GetPayout(dividend), detail});
		if (this->dividend_reserved) this->budget += this->GetPayout(this->dividend) - this->GetPayout(dividend);
		if (dividend < this->dividend) this->decision.memory.months_since_dividend_cut = 0;
		this->dividend = dividend;
		this->dividend_decided = true;
	}

	/* Trades. */

	/**
	 * Buy shares of another company, within the budget.
	 * @param rival The company.
	 * @param shares The shares.
	 * @param reason Why.
	 * @param detail The figure behind the reason.
	 */
	void Buy(const DirectorRival &rival, int64_t shares, DirectorReason reason, BasisPoints detail)
	{
		const Money cost = this->GetPurchaseCost(rival, shares);
		this->Push({DirectorActionKind::Buy, reason, rival.id, shares, rival.price, -cost, detail});
		this->budget -= cost;
		this->traded.Set(rival.id);
		this->decision.memory.months_held[rival.id] = 0;
	}

	/**
	 * Sell shares of another company.
	 * @param rival The company.
	 * @param shares The shares.
	 * @param reason Why.
	 * @param detail The figure behind the reason.
	 * @return The proceeds.
	 */
	Money Sell(const DirectorRival &rival, int64_t shares, DirectorReason reason, BasisPoints detail)
	{
		const Money proceeds = this->GetSaleProceeds(rival, shares);
		this->Push({DirectorActionKind::Sell, reason, rival.id, shares, rival.price, proceeds, detail});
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
	void BuyBack(DirectorReason reason, CompanyID holder, BasisPoints detail, BasisPoints target_stake, Money spend)
	{
		const StockRange &range = this->own.buyback_range;
		if (this->buyback_decided || range.IsEmpty() || spend <= 0 || target_stake <= 0) return;
		if (GetStakeShare(this->founder_shares, this->total_shares) >= target_stake) return;

		/* After buying back b shares the founder holds F / (T - b), which reaches the target when b >= T - F / target. */
		const int64_t wanted = this->total_shares.base() - MulDivSaturating(this->founder_shares.base(), BASIS_POINTS_PER_UNIT, target_stake.base(), Rounding::Down);
		auto cost = [&](int64_t shares) { return this->GetBuybackCost(shares); };
		const int64_t shares = GetAffordableShares(std::min(wanted, range.max), spend, cost);
		if (shares < range.min || cost(shares) < this->min_trade) return;

		const StockQuote quote = this->exchange.PreviewCapital(StockCapitalAction::Buyback, shares).quote;
		this->Push({DirectorActionKind::Buyback, reason, holder, shares, quote.price, quote.cash, detail});
		this->budget += quote.cash;
		this->total_shares -= ShareCount{shares};
		this->buyback_decided = true;
	}

	/* Rule 1. */

	/**
	 * Rule 1, liquidity. A dividend whose quarterly payout would eat deep into the reserve
	 * (#DIRECTOR_DIVIDEND_CUT_RESERVE_SHARE) would be paid out of the money the business needs, or
	 * missed, which hurts more than a cut; a dividend the retained earnings no longer cover (after
	 * losses) or the exchange refuses (the company is in arrears with a bank, see the dividend range)
 * would be missed for certain: either is cut to what the cash and the profits afford. A
	 * business that needs cash gets it from the investments (never from a raid stake), whatever
	 * their holding period. Then the next dividend is committed out of the budget.
	 */
	void ProtectLiquidity()
	{
		if (this->dividend > 0 && this->dividend > this->GetDividendLimit()) {
			this->SetDividend(RoundDividend(std::min(this->GetTargetDividend(), this->GetDividendLimit())), DirectorReason::DividendCutProfits, CompanyID::Invalid(), BASIS_POINTS_NONE);
		} else if (this->dividend > 0 && this->GetPayout(this->dividend) > this->GetLargestKeptPayout()) {
			const SharePrice affordable = this->GetTargetDividend();
			if (affordable < this->dividend) this->SetDividend(affordable, DirectorReason::DividendCutCashTight, CompanyID::Invalid(), BASIS_POINTS_NONE);
		}
		/* A dividend kept may take a little of the reserve: the budget is negative then, and nothing is spent. */
		this->budget -= this->GetPayout(this->dividend);
		this->dividend_reserved = true;

		if (!this->finances.needs_cash) return;
		Money missing = this->finances.shortfall;
		for (const DirectorRival &rival : this->snapshot.rivals) {
			if (missing <= 0) break;
			if (rival.held <= 0 || rival.sell_max <= 0 || rival.id == this->decision.memory.raid_target) continue;
			const int64_t shares = GetSharesRaising(std::min(rival.held.base(), rival.sell_max), missing, [&](int64_t count) { return this->GetSaleProceeds(rival, count); });
			if (shares > 0) missing -= this->Sell(rival, shares, DirectorReason::SellForCash, BASIS_POINTS_NONE);
		}
	}

	/* Rule 2. */

	/**
	 * Rule 2, defence. The more dangerous the largest stake another company holds, the more a
	 * director does; its personality decides from which threat it does what. The founder pays
	 * fortune in for new founder shares and the company buys shares back from the float, both
	 * lifting the founder's stake to the profile's target, or the dividend goes up, which makes the
	 * rest of the stake dearer. A buyback is no defence once the holder has control: it would only
	 * raise the holder's stake further.
	 */
	void Defend()
	{
		const DirectorThreatAssessment threat = AssessDirectorThreat(this->own);
		if (threat.level == DirectorThreat::None) return;

		if (threat.level >= this->profile.injection_defence_from) this->InjectFortune(threat);
		if (threat.level >= this->profile.buyback_defence_from && !HasMergerControl(this->own.held_by[threat.holder.base()], this->total_shares)) {
			this->BuyBack(DirectorReason::BuybackDefence, threat.holder, threat.stake, this->profile.defence_target, this->budget);
		}
		/* Only a dividend that is paid already can be raised; one started in a hurry would be token and buy no record. */
		if (threat.level >= this->profile.dividend_defence_from && this->dividend > 0 && this->decision.memory.months_since_defence >= DIRECTOR_DEFENCE_DIVIDEND_INTERVAL_MONTHS) {
			const SharePrice scaled = RoundDividend(ScaleSharePrice(this->dividend, BASIS_POINTS_FULL + DIRECTOR_DEFENCE_DIVIDEND_RAISE, Rounding::Up));
			const SharePrice raised = std::max(scaled, this->dividend + DIRECTOR_DIVIDEND_STEP);
			if (this->IsDividendAffordable(raised)) {
				this->SetDividend(raised, DirectorReason::DividendDefence, threat.holder, threat.stake);
				this->decision.memory.months_since_defence = 0;
			}
		}
	}

	/**
	 * The founder pays fortune into the company for new founder shares, until the founder's stake
	 * reaches the profile's defence target or the fortune runs out. A fortune too small for
	 * #DIRECTOR_MIN_INJECTION_STAKE is saved up for later. The exchange prices the new shares.
	 * @param threat The threat answered.
	 */
	void InjectFortune(const DirectorThreatAssessment &threat)
	{
		const StockRange &range = this->own.injection_range;
		const BasisPoints target = this->profile.defence_target;
		if (range.IsEmpty() || GetStakeShare(this->founder_shares, this->total_shares) >= target) return;

		/* n new founder shares lift the stake to (F + n) / (T + n), which reaches the target when n >= (target * T - F) / (1 - target). */
		const int64_t excess = this->total_shares.base() * target.base() - this->founder_shares.base() * BASIS_POINTS_PER_UNIT;
		const int64_t wanted = MulDivSaturating(excess, 1, BASIS_POINTS_PER_UNIT - target.base(), Rounding::Up);
		/* What one share costs, from the exchange's quote of the whole fortune: the price per new share does not depend on the amount. */
		const StockQuote whole = this->exchange.PreviewCapital(StockCapitalAction::InjectFortune, range.max).quote;
		if (!whole.IsAllowed() || whole.price <= 0) return;
		const int64_t amount = std::clamp<int64_t>(static_cast<int64_t>(GetSharesValue(ShareCount{wanted}, whole.price, Rounding::Up)), range.min, range.max);
		const StockQuote quote = this->exchange.PreviewCapital(StockCapitalAction::InjectFortune, amount).quote;
		if (!quote.IsAllowed() || quote.shares <= 0) return;
		if (quote.shares.base() < wanted && quote.shares < GetSharesForStake(this->total_shares, DIRECTOR_MIN_INJECTION_STAKE)) return;

		this->Push({DirectorActionKind::InjectFortune, DirectorReason::InjectDefence, threat.holder, amount, quote.price, quote.cash, threat.stake});
		this->founder_shares += quote.shares;
		this->total_shares += quote.shares;
		this->injection_decided = true;
	}

	/* Rule 3. */

	/** Rule 3, the board meeting: listing for an unlisted company; issue and dividend policy for a listed one. */
	void HoldBoardMeeting()
	{
		if (!this->own.listed) {
			this->ConsiderListing();
			return;
		}
		this->ConsiderIssue();
		if (!this->dividend_decided) this->SetDividendPolicy();
	}

	/**
	 * Rule 3a, listing. A listing raises capital and makes the founder's stake count at the market
	 * instead of at the private value, which discounts the earnings value; in return the IPO sells
	 * new shares below fair value and opens the company to raiders. Raiders list at once for the
	 * capital, and so does a company short of capital. Otherwise a director lists only when the
	 * listing pays the founder (GetListingGain()), and personalities differ in when: conservatives
	 * once the economy is calm, opportunists while shares are dear, either after their patience.
	 */
	void ConsiderListing()
	{
		const StockRange &range = this->own.ipo_range;
		if (range.IsEmpty() || this->injection_decided) return;
		const uint8_t waited = this->decision.memory.months_eligible;

		/* n new shares are the IPO size of the post-issue total when n = T * size / (1 - size). */
		const BasisPoints size = this->profile.ipo_size;
		const int64_t wanted = MulDivSaturating(this->total_shares.base(), size.base(), BASIS_POINTS_PER_UNIT - size.base(), Rounding::Down);
		const int64_t shares = std::clamp(wanted, range.min, range.max);
		const StockOrderPreview preview = this->exchange.PreviewCapital(StockCapitalAction::Ipo, shares);
		if (!preview.quote.IsAllowed()) return;
		const BasisPoints gain = this->GetListingGain(preview);

		DirectorReason reason;
		if (this->profile.listing == DirectorListingStyle::AtOnce) {
			reason = DirectorReason::ListAtOnce;
		} else if (this->finances.short_of_capital) {
			reason = DirectorReason::ListForCapital;
		} else if (gain < DIRECTOR_MIN_LISTING_GAIN) {
			return;
		} else if (this->profile.listing == DirectorListingStyle::WhenSharesAreDear && this->snapshot.market_multiple >= DIRECTOR_DEAR_LISTING_MULTIPLE) {
			reason = DirectorReason::ListWhileSharesAreDear;
		} else if (this->profile.listing == DirectorListingStyle::WhenCalm && waited >= DIRECTOR_CALM_LISTING_WAIT_MONTHS && !IsSlump(this->snapshot.phase)) {
			reason = DirectorReason::ListWhenCalm;
		} else if (waited >= this->profile.listing_patience_months) {
			reason = DirectorReason::ListAfterWaiting;
		} else {
			return;
		}

		this->Push({DirectorActionKind::Ipo, reason, CompanyID::Invalid(), shares, preview.quote.price, preview.quote.cash, gain});
		this->decision.memory.months_eligible = 0;
	}

	/**
	 * Get what a listing does to the value of the founder's stake: now it counts at the private
	 * value per share, after the IPO at the settled price of the listed company with the IPO's
	 * proceeds, both as the exchange previews them from the same accounts (the snapshot's price
	 * comes from the last valuation, which on the first day of a quarter lacks the quarter just
	 * closed). The listing removes the private discount and costs the IPO discount and fee on the
	 * new shares.
	 * @param preview The exchange's preview of the IPO.
	 * @return The change as a share of the stake's private value; zero without a private value.
	 */
	BasisPoints GetListingGain(const StockOrderPreview &preview) const
	{
		const Money before = GetSharesValue(this->founder_shares, preview.settled_price_before, Rounding::Down);
		if (before <= 0) return BASIS_POINTS_NONE;
		const Money after = GetSharesValue(this->founder_shares, preview.settled_price_after, Rounding::Down);
		return ToBasisPoints(static_cast<int64_t>(after - before), static_cast<int64_t>(before), Rounding::Down);
	}

	/**
	 * Get how many new shares leave the founder at least a stake.
	 * @param floor The stake.
	 * @return The most new shares; zero or less when the founder is below it already.
	 */
	int64_t GetIssueRoom(BasisPoints floor) const
	{
		/* The founder keeps F / (T + n) >= floor while n <= F / floor - T. */
		return MulDivSaturating(this->founder_shares.base(), BASIS_POINTS_PER_UNIT, floor.base(), Rounding::Down) - this->total_shares.base();
	}

	/**
	 * Rule 3b, follow-on issue. A company short of capital sells new shares, as long as the market
	 * is not cool on it: an issue into a cool market is priced from the settled price, below fair
	 * value, and hands value to the public. An opportunist also sells equity it does not need while
	 * shares are dear and the market is not cool on it, even below half: it trusts its defences. No
	 * issue dilutes the founder below the profile's control floor. The exchange prices every issue.
	 */
	void ConsiderIssue()
	{
		const StockRange &range = this->own.issue_range;
		if (range.IsEmpty() || this->injection_decided) return;
		if (this->own.sentiment.base() < -DIRECTOR_ISSUE_SENTIMENT_TOLERANCE.base()) return;

		const int64_t room = this->GetIssueRoom(this->profile.control_floor);
		const int64_t most = std::min(range.max, room);
		if (most < range.min) return;

		DirectorReason reason;
		int64_t shares;
		auto proceeds = [&](int64_t count) {
			const StockQuote quote = this->exchange.PreviewCapital(StockCapitalAction::Issue, count).quote;
			return quote.IsAllowed() ? quote.cash : Money{0};
		};
		if (this->finances.short_of_capital) {
			/* Enough to bring the cash back to the loan plus the reserve, and at least a reserve's worth. */
			shares = GetSharesRaising(most, std::max(this->finances.shortfall, this->finances.reserve), proceeds);
			reason = DirectorReason::IssueForCapital;
		} else if (this->profile.issues_while_shares_are_dear && this->snapshot.market_multiple >= DIRECTOR_DEAR_ISSUE_MULTIPLE && this->own.sentiment >= 0) {
			shares = most;
			reason = DirectorReason::IssueWhileSharesAreDear;
		} else {
			return;
		}
		if (shares < range.min) return;

		const StockQuote quote = this->exchange.PreviewCapital(StockCapitalAction::Issue, shares).quote;
		if (!quote.IsAllowed()) return;
		this->Push({DirectorActionKind::Issue, reason, CompanyID::Invalid(), shares, quote.price, quote.cash, this->own.sentiment});
		this->total_shares += ShareCount{shares};
	}

	/**
	 * Rule 3c, dividend policy. The target pays the profile's share of the trailing earnings, a
	 * quarter's payout at most #DIRECTOR_DIVIDEND_SPARE_SHARE of the spare cash and no more than the
	 * retained earnings keep going for a year. The exchange rewards a long record of a real share of
	 * the earnings and the market punishes cuts, so the dividend moves only when the target is
	 * clearly different (#DIRECTOR_DIVIDEND_BAND), and it stays down for a year after a cut. A
	 * director that smooths its dividend never trims it to falling earnings; only rule 1 cuts it,
	 * when the cash or the profits run short. A new dividend starts only at a yield that is no token.
	 */
	void SetDividendPolicy()
	{
		const SharePrice target = this->GetTargetDividend();
		const SharePrice current = this->dividend;
		const bool may_raise = this->decision.memory.months_since_dividend_cut >= DIRECTOR_DIVIDEND_RESTORE_MONTHS;
		if (current == 0) {
			if (target > 0 && may_raise && this->GetAnnualYield(target) >= DIRECTOR_DIVIDEND_START_YIELD && this->IsDividendAffordable(target)) {
				this->SetDividend(target, DirectorReason::DividendStart, CompanyID::Invalid(), this->profile.payout_ratio);
			}
			return;
		}
		if (may_raise && target >= ScaleSharePrice(current, BASIS_POINTS_FULL + DIRECTOR_DIVIDEND_BAND, Rounding::Up) && this->IsDividendAffordable(target)) {
			this->SetDividend(target, DirectorReason::DividendRaise, CompanyID::Invalid(), this->profile.payout_ratio);
		} else if (!this->profile.smooths_dividend && target <= ScaleSharePrice(current, BASIS_POINTS_FULL - DIRECTOR_DIVIDEND_BAND, Rounding::Down)) {
			this->SetDividend(target, DirectorReason::DividendTrim, CompanyID::Invalid(), this->profile.payout_ratio);
		}
	}

	/* Rule 4. */

	/**
	 * Check whether control of a company is within reach now: the director controls it already, or
	 * its holding and the float together could give control.
	 * @param rival The company.
	 * @return True when control can be bought.
	 */
	static bool IsControlWithinReach(const DirectorRival &rival)
	{
		return HasMergerControl(rival.held, rival.total_shares) || CouldWinControl(rival.held, rival.public_float, rival.total_shares);
	}

	/**
	 * Check whether a company is worth a raid at all: listed, of a kind the setting lets directors
	 * raid, and either within reach of control or close to it: the shares the director cannot buy
	 * from the float, its founder's and other companies', are less than
	 * #DIRECTOR_TOEHOLD_LOCKED_STAKE, so a toehold can wait for the next dilution.
	 * @param rival The company.
	 * @return True when it can be raided.
	 */
	bool IsRaidable(const DirectorRival &rival) const
	{
		if (!rival.listed) return false;
		if (rival.human && !this->aggression.raids_human_companies) return false;
		const ShareCount locked = rival.total_shares - rival.held - rival.public_float;
		return IsControlWithinReach(rival) || GetStakeShare(locked, rival.total_shares) < DIRECTOR_TOEHOLD_LOCKED_STAKE;
	}

	/**
	 * Get how much of the spare cash a raid may commit, by the aggression setting.
	 * @return The raid budget; zero without spare cash.
	 */
	Money GetRaidBudget() const
	{
		return ApplyBasisPoints(std::max<Money>(this->finances.spare, 0), this->aggression.raid_budget_share, Rounding::Down);
	}

	/**
	 * Choose a new raid target among the companies worth a raid that earn money, trade no higher
	 * above fair value than the setting allows (a bargain hunter needs them well below, and within
	 * reach of control: only raiders buy toeholds), and in which the raid budget buys a toehold at
	 * the exchange's estimate. A whole takeover costs about the target's market value, much more
	 * than the spare cash of a company of similar size: a raid is built as the cash comes in, and
	 * the merger waits for it. Companies within reach of control come first, then the cheapest
	 * relative to fair value.
	 * @return The target, or nullptr.
	 */
	const DirectorRival *ChooseRaidTarget() const
	{
		const DirectorRival *best = nullptr;
		bool best_in_reach = false;
		BasisPoints best_gap{0};
		Money best_cost = 0;
		for (const DirectorRival &rival : this->snapshot.rivals) {
			if (!this->IsRaidable(rival) || rival.annual_earnings <= 0) continue;
			if (rival.toehold_cost > this->GetRaidBudget()) continue;
			const bool in_reach = IsControlWithinReach(rival);
			const BasisPoints gap = GetPriceGap(rival.price, rival.fair_value);
			if (gap > this->aggression.raid_max_premium) continue;
			if (this->profile.raid == DirectorRaidStyle::Bargains && (!in_reach || gap > BasisPoints{-DIRECTOR_RAID_BARGAIN_DISCOUNT.base()})) continue;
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
	 * Merge a controlled company once the buy-out and its loan, net of its cash, fit the budget.
	 * @param target The company.
	 * @return True when the merger is decided.
	 */
	bool Merge(const DirectorRival &target)
	{
		const Money net_cost = target.merger_cost + target.loan - target.cash;
		if (!target.merger_allowed || net_cost > this->budget) return false;
		this->Push({DirectorActionKind::Merge, DirectorReason::MergeControlled, target.id, 0, target.price, -net_cost, GetStakeShare(target.held, target.total_shares)});
		this->budget = std::max<Money>(this->budget - net_cost, 0);
		this->decision.memory.raid_target = CompanyID::Invalid();
		return true;
	}

	/**
	 * Rule 4, raid. A raider (and, when directors are aggressive, a bargain-hunting opportunist)
	 * picks a rival in which its raid budget buys a toehold. When the rival's founder and other
	 * companies hold less than half, the float can give control: the raider buys as much as the
	 * monthly volume and the raid budget allow until it holds #DIRECTOR_RAID_STAKE, and merges the
	 * target as soon as the buy-out and the target's net debts fit its spare cash. When they hold
	 * half but less than #DIRECTOR_TOEHOLD_LOCKED_STAKE, the raider buys a toehold of
	 * #DIRECTOR_TOEHOLD_STAKE and waits for the founder to dilute. A raid is dropped once the target
	 * is out of reach (its founder bought back control, or another holder blocks it); the stake then
	 * counts as an investment.
	 * @return True when the review ends with a merger.
	 */
	bool Raid()
	{
		DirectorMemory &memory = this->decision.memory;
		const bool may_raid = this->aggression.raids && (this->profile.raid == DirectorRaidStyle::Vulnerable ||
				(this->profile.raid == DirectorRaidStyle::Bargains && this->aggression.bargain_hunters_raid));
		if (!may_raid) {
			memory.raid_target = CompanyID::Invalid();
			return false;
		}

		const DirectorRival *target = this->FindRival(memory.raid_target);
		if (target != nullptr && !this->IsRaidable(*target)) target = nullptr;
		if (target == nullptr) target = this->ChooseRaidTarget();
		memory.raid_target = target != nullptr ? target->id : CompanyID::Invalid();
		if (target == nullptr) return false;

		if (HasMergerControl(target->held, target->total_shares)) return this->Merge(*target);
		if (this->traded.Test(target->id)) return false;

		/* Towards control when the float can give it, otherwise a toehold that waits. */
		const bool in_reach = IsControlWithinReach(*target);
		const ShareCount goal = GetSharesForStake(target->total_shares, in_reach ? DIRECTOR_RAID_STAKE : DIRECTOR_TOEHOLD_STAKE);
		const int64_t most = std::min((goal - target->held).base(), target->buy_max);
		const Money spend = ApplyBasisPoints(this->budget, this->aggression.raid_budget_share, Rounding::Down);
		const int64_t shares = GetAffordableShares(most, spend, [&](int64_t count) { return this->GetPurchaseCost(*target, count); });
		if (shares > 0) this->Buy(*target, shares, in_reach ? DirectorReason::BuyTowardsControl : DirectorReason::BuyToehold, GetStakeShare(target->held + ShareCount{shares}, target->total_shares));
		return false;
	}

	/* Rule 5. */

	/**
	 * Check whether a director would buy a rival as an investment: listed and earning, open to more
	 * of the director's money (below the stake cap, not the raid target, not traded this review),
	 * a dividend payer for those who only buy those, not falling (the market is still turning
	 * against it: buying now would fight the market), and promising clearly more than the fees
	 * over a year (GetDirectorExpectedReturn(), against the profile's #DirectorProfile::buy_return).
	 * @param rival The rival.
	 * @return True when it is worth buying.
	 */
	bool IsWorthBuying(const DirectorRival &rival) const
	{
		if (!rival.listed || rival.buy_max <= 0 || rival.annual_earnings <= 0 || rival.id == this->decision.memory.raid_target || this->traded.Test(rival.id)) return false;
		if (this->profile.dividend_payers_only && rival.dividend_yield < DIRECTOR_INVEST_MIN_YIELD) return false;
		if (rival.held >= GetSharesForStake(rival.total_shares, this->profile.stake_cap)) return false;
		if (rival.sentiment_change.base() <= -DIRECTOR_FALLING_SENTIMENT.base()) return false;
		return GetDirectorExpectedReturn(rival) >= this->profile.buy_return;
	}

	/**
	 * Get why a director sells a holding it may sell (not the raid target, held for the minimum
	 * period): it trades well above fair value, its outlook turned (#DIRECTOR_SELL_RETURN, far below
	 * any buying threshold, so a holding is not sold at the first wobble), or, for a conservative,
	 * it stopped paying or makes losses.
	 * @param rival The holding.
	 * @return The reason, or DirectorReason::End to keep it.
	 */
	DirectorReason GetSellReason(const DirectorRival &rival) const
	{
		if (GetPriceGap(rival.price, rival.fair_value) >= this->profile.sell_premium) return DirectorReason::SellOvervalued;
		if (GetDirectorExpectedReturn(rival) <= DIRECTOR_SELL_RETURN) return DirectorReason::SellOutlook;
		if (this->profile.dividend_payers_only && (rival.annual_earnings <= 0 || rival.dividend_yield <= 0)) return DirectorReason::SellWeakIssuer;
		return DirectorReason::End;
	}

	/**
	 * Rule 5, investments. Spare cash earns nothing in the bank, so a director puts part of it into
	 * rivals' shares; but a share below fair value is no bargain for that alone (the market's mood
	 * is as likely to sink further), so a director buys only what promises clearly more than the
	 * round trip's fees over a year (IsWorthBuying()), the best of them, up to the profile's stake
	 * cap, one company a month. It holds what it bought for #DIRECTOR_MIN_HOLDING_MONTHS and sells
	 * only for a reason (GetSellReason()), so it does not trade in and out and pay the broker for
	 * noise; the buying and selling thresholds are far apart.
	 */
	void Invest()
	{
		for (const DirectorRival &rival : this->snapshot.rivals) {
			if (rival.held <= 0 || rival.sell_max <= 0 || rival.id == this->decision.memory.raid_target || this->traded.Test(rival.id)) continue;
			if (this->decision.memory.months_held[rival.id] < DIRECTOR_MIN_HOLDING_MONTHS) continue;
			const DirectorReason reason = this->GetSellReason(rival);
			if (reason == DirectorReason::End) continue;
			const BasisPoints detail = reason == DirectorReason::SellOutlook ? GetDirectorExpectedReturn(rival) : GetPriceGap(rival.price, rival.fair_value);
			this->Sell(rival, std::min(rival.held.base(), rival.sell_max), reason, detail);
		}

		if (this->budget <= 0) return;
		const BasisPoints conviction{DIRECTOR_MIN_CONVICTION.base() + static_cast<int32_t>(ScaleRandomNumber(this->snapshot.random, static_cast<uint32_t>(BASIS_POINTS_PER_UNIT - DIRECTOR_MIN_CONVICTION.base() + 1)))};
		const Money invest = ApplyBasisPoints(ApplyBasisPoints(this->budget, this->profile.invest_share, Rounding::Down), conviction, Rounding::Down);

		const DirectorRival *best = nullptr;
		for (const DirectorRival &rival : this->snapshot.rivals) {
			if (!this->IsWorthBuying(rival)) continue;
			if (best == nullptr || GetDirectorExpectedReturn(rival) > GetDirectorExpectedReturn(*best)) best = &rival;
		}
		if (best == nullptr) return;

		/* Up to the stake cap: the cap's share count rounded down, so the stake stays below it. */
		const ShareCount cap{MulDivSaturating(best->total_shares.base(), this->profile.stake_cap.base(), BASIS_POINTS_PER_UNIT, Rounding::Down)};
		auto cost = [&](int64_t count) { return this->GetPurchaseCost(*best, count); };
		const int64_t shares = GetAffordableShares(std::min((cap - best->held).base(), best->buy_max), invest, cost);
		if (shares <= 0 || cost(shares) < this->min_trade) return;
		this->Buy(*best, shares, DirectorReason::BuyOutlook, GetDirectorExpectedReturn(*best));
	}
};

/**
 * Decide what a finance director does in one monthly review.
 * @param snapshot What the director sees.
 * @param exchange The exchange, which prices every action the director considers.
 * @return The actions, in execution order, and the director's memory for the next review.
 */
DirectorDecision DecideDirectorActions(const DirectorSnapshot &snapshot, const DirectorExchange &exchange)
{
	return DirectorReview(snapshot, exchange).Run();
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
