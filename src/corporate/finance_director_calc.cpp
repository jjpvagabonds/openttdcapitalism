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
 *
 *  1. Liquidity: a dividend the spare cash does not cover is cut; investments are sold when the business needs cash.
 *  2. Defence: a threatening stake is answered by a founder injection, a buyback or a dividend rise, by personality.
 *  3. Board meeting (quarterly, staggered by company): listing, follow-on issue, dividend policy.
 *  4. Board meeting: buyback of shares that trade below fair value (opportunists).
 *  5. Raid: a stake towards control of a vulnerable rival, and its merger once controlled and affordable.
 *  6. Investments: holdings that became dear are sold, the cheapest rival is bought.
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
 * Get how far a price is from fair value.
 * @param price The price.
 * @param fair_value The fair value.
 * @return (price - fair value) / fair value; negative when the price is below fair value.
 */
static BasisPoints GetPriceGap(SharePrice price, SharePrice fair_value)
{
	if (fair_value <= 0) return BASIS_POINTS_NONE;
	return ToBasisPoints((price - fair_value).base(), fair_value.base(), Rounding::Nearest);
}

/**
 * Get a holding as a share of all shares.
 * @param held The shares held.
 * @param total The shares outstanding.
 * @return The stake, rounded down.
 */
static BasisPoints GetStake(ShareCount held, ShareCount total)
{
	if (total <= 0) return BASIS_POINTS_NONE;
	return ToBasisPoints(held.base(), total.base(), Rounding::Down);
}

/**
 * Get the fewest shares that make up a stake.
 * @param total The shares outstanding.
 * @param stake The stake.
 * @return The shares, rounded up.
 */
static ShareCount GetSharesForStake(ShareCount total, BasisPoints stake)
{
	return ShareCount{MulDivSaturating(total.base(), stake.base(), BASIS_POINTS_PER_UNIT, Rounding::Up)};
}

/**
 * Check whether a holder could buy control from the public float.
 * @param held The holder's shares.
 * @param public_float The shares the public holds.
 * @param total The shares outstanding.
 * @return True when the holding and the float together are more than half.
 */
static bool CouldBuyControl(ShareCount held, ShareCount public_float, ShareCount total)
{
	return (held + public_float).base() * 2 > total.base();
}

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
 * Find the largest share count whose cost fits a budget.
 * @param most The largest count considered.
 * @param budget The budget.
 * @param cost The cost of a count; must not fall as the count grows.
 * @return The count in [0, most]; 0 when not even one share fits.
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
 * Find the smallest share count whose sale raises an amount.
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

/* Estimates and assessments. */

/**
 * Estimate what buying shares from the float costs. The exchange moves the price by
 * #STOCK_SLIPPAGE * shares / float and executes at the midpoint, then charges #STOCK_BROKER_FEE;
 * #DIRECTOR_COST_MARGIN comes on top.
 * @param price The market price before the purchase.
 * @param shares The shares bought.
 * @param public_float The public float before the purchase.
 * @return The estimated cost, never below the real cost.
 */
Money EstimatePurchaseCost(SharePrice price, ShareCount shares, ShareCount public_float)
{
	if (shares <= 0) return 0;
	const ShareCount float_shares = std::max(public_float, shares);
	/* Shares are capped at 10^12, so both products fit. */
	const SharePrice half_move{MulDivSaturating(price.base(), static_cast<int64_t>(STOCK_SLIPPAGE.base()) * shares.base(), int64_t{2} * BASIS_POINTS_PER_UNIT * float_shares.base(), Rounding::Up)};
	const Money value = GetSharesValue(shares, price + half_move, Rounding::Up);
	return value + ApplyBasisPoints(value, STOCK_BROKER_FEE + DIRECTOR_COST_MARGIN, Rounding::Up);
}

/**
 * Estimate what selling shares to the public raises: the price falls by #STOCK_SLIPPAGE * shares /
 * (float including the shares) and the sale executes at the midpoint, less the broker fee and the
 * cost margin.
 * @param price The market price before the sale.
 * @param shares The shares sold.
 * @param public_float The public float before the sale.
 * @return The estimated proceeds, never above the real proceeds.
 */
Money EstimateSaleProceeds(SharePrice price, ShareCount shares, ShareCount public_float)
{
	if (shares <= 0) return 0;
	const ShareCount float_shares = public_float + shares;
	const SharePrice half_move{MulDivSaturating(price.base(), static_cast<int64_t>(STOCK_SLIPPAGE.base()) * shares.base(), int64_t{2} * BASIS_POINTS_PER_UNIT * float_shares.base(), Rounding::Up)};
	const Money value = GetSharesValue(shares, std::max(price - half_move, SharePrice{0}), Rounding::Down);
	return value - ApplyBasisPoints(value, STOCK_BROKER_FEE + DIRECTOR_COST_MARGIN, Rounding::Up);
}

/**
 * Estimate what the shares missing to a stake in a company cost, bought one monthly volume at a
 * time (the price impact fades between the months).
 * @param target The company.
 * @param stake The stake to reach.
 * @return The estimated cost; zero when the stake is held already.
 */
Money EstimateStakeCost(const DirectorRival &target, BasisPoints stake)
{
	const ShareCount missing = std::max(GetSharesForStake(target.total_shares, stake) - target.held, ShareCount{0});
	const ShareCount per_month = std::max(std::min(missing, GetMonthlyVolumeCap(target.total_shares)), ShareCount{1});
	const Money month_cost = EstimatePurchaseCost(target.price, per_month, target.public_float);
	return MulDivSaturating(static_cast<int64_t>(month_cost), missing.base(), per_month.base(), Rounding::Up);
}

/**
 * Work out how much cash a company can spare. The business keeps a reserve at hand: half its
 * maximum loan, or half a year of operating costs if that is more. Borrowed money is never spare:
 * script AIs often sit on a large loan to build, so only cash beyond the loan and the reserve is.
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
	finances.needs_cash = finances.short_of_capital || own.cash < finances.reserve;
	/* Cash below the reserve means negative spare cash: the shortfall is what brings it back to zero. */
	finances.shortfall = finances.needs_cash ? std::max<Money>(-finances.spare, 0) : Money{0};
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
	threat.stake = GetStake(largest, own.total_shares);
	const StakeLevel level = GetStakeLevel(largest, own.total_shares);
	if (level < StakeLevel::Disclosure) {
		threat.holder = CompanyID::Invalid();
		return threat;
	}

	if (HasMergerControl(largest, own.total_shares)) {
		threat.level = DirectorThreat::Critical;
		return threat;
	}
	if (!CouldBuyControl(largest, own.public_float, own.total_shares) || level < StakeLevel::Insider) {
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

/* The review. */

/** One monthly review of a director: applies the rules in order and collects the actions. */
class DirectorReview {
public:
	/**
	 * Prepare a review.
	 * @param snapshot What the director sees.
	 */
	explicit DirectorReview(const DirectorSnapshot &snapshot) :
		snapshot(snapshot), own(snapshot.own), profile(GetDirectorProfile(snapshot.personality)), aggression(GetDirectorAggressionProfile(snapshot.aggression)),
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
	CompanyMask traded{}; ///< Companies whose shares were traded in this review: at most one trade each, so the monthly volume of the snapshot holds.
	bool dividend_reserved = false; ///< Whether the budget has the next dividend committed; from then on a change of the dividend changes the budget.
	bool dividend_decided = false; ///< Whether this review set the dividend already.
	bool buyback_decided = false; ///< Whether this review bought back shares already (one buyback within one monthly volume).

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
	 * Get the dividend the policy aims at: the profile's share of the trailing earnings, but one
	 * quarter's payout at most #DIRECTOR_DIVIDEND_SPARE_SHARE of the spare cash.
	 * @return The dividend per share, in whole pennies; zero without earnings or spare cash.
	 */
	SharePrice GetTargetDividend() const
	{
		if (this->own.total_shares <= 0) return SharePrice{0};
		const Money annual = ApplyBasisPoints(std::max<Money>(this->own.annual_earnings, 0), this->profile.payout_ratio, Rounding::Down);
		const Money from_earnings = MulDivSaturating(static_cast<int64_t>(annual), 1, STOCK_QUARTERS_PER_YEAR, Rounding::Down);
		const Money from_cash = ApplyBasisPoints(std::max<Money>(this->finances.spare, 0), DIRECTOR_DIVIDEND_SPARE_SHARE, Rounding::Down);
		return RoundDividend(GetPricePerShare(std::min(from_earnings, from_cash), this->own.total_shares, Rounding::Down));
	}

	/**
	 * Get the annual yield of a dividend at the market price.
	 * @param dividend The quarterly dividend per share.
	 * @return The yield; zero without a price.
	 */
	BasisPoints GetAnnualYield(SharePrice dividend) const
	{
		if (this->own.price <= 0) return BASIS_POINTS_NONE;
		return ToBasisPoints(dividend.base() * STOCK_QUARTERS_PER_YEAR, this->own.price.base(), Rounding::Down);
	}

	/**
	 * Check whether the company can pay a higher dividend: the business must be comfortably in
	 * cash (#DIRECTOR_DIVIDEND_COMFORT_RESERVES), the payout must stay within the policy's share of
	 * the spare cash, and the increase must fit the budget.
	 * @param raised The higher dividend.
	 * @return True when affordable.
	 */
	bool IsDividendAffordable(SharePrice raised) const
	{
		const Money comfort{MulDivSaturating(static_cast<int64_t>(this->finances.reserve), DIRECTOR_DIVIDEND_COMFORT_RESERVES, 1, Rounding::Up)};
		if (this->finances.spare < comfort) return false;
		const Money payout = this->GetPayout(raised);
		if (payout > ApplyBasisPoints(std::max<Money>(this->finances.spare, 0), DIRECTOR_DIVIDEND_SPARE_SHARE, Rounding::Down)) return false;
		return payout - this->GetPayout(this->dividend) <= this->budget;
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
		const Money cost = EstimatePurchaseCost(rival.price, ShareCount{shares}, rival.public_float);
		this->Push({DirectorActionKind::Buy, reason, rival.id, shares, rival.price, -cost, detail});
		this->budget -= cost;
		this->traded.Set(rival.id);
	}

	/**
	 * Sell shares of another company.
	 * @param rival The company.
	 * @param shares The shares.
	 * @param reason Why.
	 * @param detail The figure behind the reason.
	 * @return The estimated proceeds.
	 */
	Money Sell(const DirectorRival &rival, int64_t shares, DirectorReason reason, BasisPoints detail)
	{
		const Money proceeds = EstimateSaleProceeds(rival.price, ShareCount{shares}, rival.public_float);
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
	 * @param target_stake The founder stake to reach; 100 % for as many shares as the limits allow.
	 * @param spend Most the buyback may cost.
	 */
	void BuyBack(DirectorReason reason, CompanyID holder, BasisPoints detail, BasisPoints target_stake, Money spend)
	{
		const StockRange &range = this->own.buyback_range;
		if (this->buyback_decided || range.IsEmpty() || spend <= 0 || target_stake <= 0) return;
		if (GetStake(this->founder_shares, this->total_shares) >= target_stake) return;

		/* After buying back b shares the founder holds F / (T - b), which reaches the target when b >= T - F / target. */
		const int64_t wanted = this->total_shares.base() - MulDivSaturating(this->founder_shares.base(), BASIS_POINTS_PER_UNIT, target_stake.base(), Rounding::Down);
		const SharePrice price = std::max(this->own.price, this->own.fair_value);
		auto cost = [&](int64_t shares) { return EstimatePurchaseCost(price, ShareCount{shares}, this->own.public_float); };
		const int64_t shares = GetAffordableShares(std::min(wanted, range.max), spend, cost);
		if (shares < range.min || cost(shares) < this->min_trade) return;

		this->Push({DirectorActionKind::Buyback, reason, holder, shares, price, -cost(shares), detail});
		this->budget -= cost(shares);
		this->total_shares -= ShareCount{shares};
		this->buyback_decided = true;
	}

	/* Rule 1. */

	/**
	 * Rule 1, liquidity. A dividend whose quarterly payout would eat deep into the reserve
	 * (#DIRECTOR_DIVIDEND_CUT_RESERVE_SHARE) would be paid out of the money the business needs, or
	 * missed, which hurts the record more than a cut: it is cut to what the cash affords. A
	 * business that needs cash gets it from the investments (never from a raid stake). Then the
	 * next dividend is committed out of the budget.
	 */
	void ProtectLiquidity()
	{
		if (this->dividend > 0 && this->GetPayout(this->dividend) > this->GetLargestKeptPayout()) {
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
			const int64_t shares = GetSharesRaising(std::min(rival.held.base(), rival.sell_max), missing, [&](int64_t count) {
				return EstimateSaleProceeds(rival.price, ShareCount{count}, rival.public_float);
			});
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
		/* Only a dividend that is paid already can be raised; one started in a hurry would be token and builds no record. */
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
	 * #DIRECTOR_MIN_INJECTION_STAKE is saved up for later.
	 * @param threat The threat answered.
	 */
	void InjectFortune(const DirectorThreatAssessment &threat)
	{
		const StockRange &range = this->own.injection_range;
		const SharePrice price = this->own.injection_price;
		const BasisPoints target = this->profile.defence_target;
		if (range.IsEmpty() || price <= 0 || GetStake(this->founder_shares, this->total_shares) >= target) return;

		/* n new founder shares lift the stake to (F + n) / (T + n), which reaches the target when n >= (target * T - F) / (1 - target). */
		const int64_t excess = this->total_shares.base() * target.base() - this->founder_shares.base() * BASIS_POINTS_PER_UNIT;
		const int64_t wanted = MulDivSaturating(excess, 1, BASIS_POINTS_PER_UNIT - target.base(), Rounding::Up);
		const int64_t amount = std::clamp<int64_t>(static_cast<int64_t>(GetSharesValue(ShareCount{wanted}, price, Rounding::Up)), range.min, range.max);
		const ShareCount shares{MulDivSaturating(amount, SHARE_PRICE_SCALE, price.base(), Rounding::Down)};
		if (shares <= 0) return;
		if (shares.base() < wanted && shares < GetSharesForStake(this->total_shares, DIRECTOR_MIN_INJECTION_STAKE)) return;

		this->Push({DirectorActionKind::InjectFortune, DirectorReason::InjectDefence, threat.holder, amount, price, GetSharesValue(shares, price, Rounding::Up), threat.stake});
		this->founder_shares += shares;
		this->total_shares += shares;
	}

	/* Rule 3. */

	/** Rule 3, the board meeting: listing for an unlisted company; issue and dividend policy for a listed one; then rule 4. */
	void HoldBoardMeeting()
	{
		if (!this->own.listed) {
			this->ConsiderListing();
			return;
		}
		this->ConsiderIssue();
		if (!this->dividend_decided) this->SetDividendPolicy();
		this->ConsiderBuyback();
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
		if (range.IsEmpty()) return;
		const uint8_t waited = this->decision.memory.months_eligible;

		/* n new shares are the IPO size of the post-issue total when n = T * size / (1 - size). */
		const BasisPoints size = this->profile.ipo_size;
		const int64_t wanted = MulDivSaturating(this->total_shares.base(), size.base(), BASIS_POINTS_PER_UNIT - size.base(), Rounding::Down);
		const int64_t shares = std::clamp(wanted, range.min, range.max);
		const SharePrice price = ScaleSharePrice(this->own.fair_value, BASIS_POINTS_FULL - STOCK_IPO_DISCOUNT, Rounding::Down);
		const Money gross = GetSharesValue(ShareCount{shares}, price, Rounding::Down);
		const Money proceeds = gross - ApplyBasisPoints(gross, STOCK_UNDERWRITING_FEE, Rounding::Up);
		const BasisPoints gain = this->GetListingGain(shares, proceeds);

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

		this->Push({DirectorActionKind::Ipo, reason, CompanyID::Invalid(), shares, price, proceeds, gain});
		this->decision.memory.months_eligible = 0;
	}

	/**
	 * Get what a listing does to the value of the founder's stake once the price has settled at the
	 * fair value. Now the stake counts at the private value per share; after the IPO it counts at the
	 * fair value of the company with the IPO's proceeds, spread over the larger number of shares. The
	 * listing removes the private discount and costs the IPO discount and fee on the new shares.
	 * @param shares New shares the IPO sells.
	 * @param proceeds What the IPO brings the company, after the fee.
	 * @return The change as a share of the stake's private value; zero without a private value.
	 */
	BasisPoints GetListingGain(int64_t shares, Money proceeds) const
	{
		const Money before = GetSharesValue(this->founder_shares, this->own.price, Rounding::Down);
		if (before <= 0 || shares <= 0) return BASIS_POINTS_NONE;
		const Money fair_equity = GetSharesValue(this->total_shares, this->own.fair_value, Rounding::Down);
		const Money after = MulDivSaturating(static_cast<int64_t>(fair_equity + proceeds), this->founder_shares.base(), this->total_shares.base() + shares, Rounding::Down);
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
	 * prices its shares fairly: selling shares the market thinks cheap would hand value to the
	 * public. An opportunist also sells equity it does not need while shares are dear, even below
	 * half: it trusts its defences. No issue dilutes the founder below the profile's control floor.
	 */
	void ConsiderIssue()
	{
		const StockRange &range = this->own.issue_range;
		if (range.IsEmpty()) return;
		const BasisPoints gap = GetPriceGap(this->own.price, this->own.fair_value);
		if (gap < BasisPoints{-DIRECTOR_ISSUE_PRICE_TOLERANCE.base()}) return;

		const SharePrice proceeds_per_share = ScaleSharePrice(this->own.fair_value, DIRECTOR_ISSUE_PROCEEDS_SHARE, Rounding::Down);
		if (proceeds_per_share <= 0) return;

		DirectorReason reason;
		int64_t wanted;
		const int64_t room = this->GetIssueRoom(this->profile.control_floor);
		if (this->finances.short_of_capital) {
			/* Enough to bring the cash back to the loan plus the reserve, and at least a reserve's worth. */
			const Money wanted_cash = std::max(this->finances.shortfall, this->finances.reserve);
			wanted = MulDivSaturating(static_cast<int64_t>(wanted_cash), SHARE_PRICE_SCALE, proceeds_per_share.base(), Rounding::Up);
			reason = DirectorReason::IssueForCapital;
		} else if (this->profile.issues_while_shares_are_dear && this->snapshot.market_multiple >= DIRECTOR_DEAR_ISSUE_MULTIPLE && gap >= 0) {
			wanted = range.max;
			reason = DirectorReason::IssueWhileSharesAreDear;
		} else {
			return;
		}

		const int64_t shares = std::min({wanted, range.max, room});
		if (shares < range.min) return;
		const SharePrice price = ScaleSharePrice(this->own.fair_value, BASIS_POINTS_FULL - GetIssueDiscount(ShareCount{shares}, this->total_shares), Rounding::Down);
		const Money gross = GetSharesValue(ShareCount{shares}, price, Rounding::Down);
		this->Push({DirectorActionKind::Issue, reason, CompanyID::Invalid(), shares, price, gross - ApplyBasisPoints(gross, STOCK_UNDERWRITING_FEE, Rounding::Up), gap});
		this->total_shares += ShareCount{shares};
	}

	/**
	 * Rule 3c, dividend policy. The target pays the profile's share of the trailing earnings, a
	 * quarter's payout at most #DIRECTOR_DIVIDEND_SPARE_SHARE of the spare cash. The exchange
	 * rewards a steady record and punishes cuts, so the dividend moves only when the target is
	 * clearly different (#DIRECTOR_DIVIDEND_BAND), and it stays down for a year after a cut. A
	 * director that smooths its dividend never trims it to falling earnings; only rule 1 cuts it,
	 * when the cash runs short. A new dividend starts only at a yield that builds the record.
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
	 * Rule 4, buyback of cheap shares. An opportunist with spare cash buys back its shares while
	 * they trade clearly below fair value. The exchange makes it pay at least fair value, so the
	 * buyback hands no value to anyone, but it lifts the price back up and concentrates the
	 * founder's stake.
	 */
	void ConsiderBuyback()
	{
		if (this->profile.buyback_discount <= 0) return;
		const BasisPoints gap = GetPriceGap(this->own.price, this->own.fair_value);
		if (gap > BasisPoints{-this->profile.buyback_discount.base()}) return;
		this->BuyBack(DirectorReason::BuybackShareCheap, CompanyID::Invalid(), BasisPoints{-gap.base()}, BASIS_POINTS_FULL, ApplyBasisPoints(this->budget, DIRECTOR_BUYBACK_SPARE_SHARE, Rounding::Down));
	}

	/* Rule 5. */

	/**
	 * Check whether control of a company is within reach now: the director controls it already, or
	 * its holding and the float together could give control.
	 * @param rival The company.
	 * @return True when control can be bought.
	 */
	static bool IsControlWithinReach(const DirectorRival &rival)
	{
		return HasMergerControl(rival.held, rival.total_shares) || CouldBuyControl(rival.held, rival.public_float, rival.total_shares);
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
		return IsControlWithinReach(rival) || GetStake(locked, rival.total_shares) < DIRECTOR_TOEHOLD_LOCKED_STAKE;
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
	 * reach of control: only raiders buy toeholds), and in which the raid budget buys a toehold. A
	 * whole takeover costs about the target's market value, much more than the spare cash of a
	 * company of similar size: a raid is built as the cash comes in, and the merger waits for it.
	 * Companies within reach of control come first, then the cheapest relative to fair value.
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
			const Money cost = EstimateStakeCost(rival, DIRECTOR_TOEHOLD_STAKE);
			if (cost > this->GetRaidBudget()) continue;
			const bool in_reach = IsControlWithinReach(rival);
			const BasisPoints gap = GetPriceGap(rival.price, rival.fair_value);
			if (gap > this->aggression.raid_max_premium) continue;
			if (this->profile.raid == DirectorRaidStyle::Bargains && (!in_reach || gap > BasisPoints{-DIRECTOR_RAID_BARGAIN_DISCOUNT.base()})) continue;
			const bool better = best == nullptr || (in_reach && !best_in_reach) ||
					(in_reach == best_in_reach && (gap < best_gap || (gap == best_gap && cost < best_cost)));
			if (!better) continue;
			best = &rival;
			best_in_reach = in_reach;
			best_gap = gap;
			best_cost = cost;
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
		this->Push({DirectorActionKind::Merge, DirectorReason::MergeControlled, target.id, 0, target.price, -net_cost, GetStake(target.held, target.total_shares)});
		this->budget = std::max<Money>(this->budget - net_cost, 0);
		this->decision.memory.raid_target = CompanyID::Invalid();
		return true;
	}

	/**
	 * Rule 5, raid. A raider (and, when directors are aggressive, a bargain-hunting opportunist)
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
		const int64_t shares = GetAffordableShares(most, spend, [&](int64_t count) {
			return EstimatePurchaseCost(target->price, ShareCount{count}, target->public_float);
		});
		if (shares > 0) this->Buy(*target, shares, in_reach ? DirectorReason::BuyTowardsControl : DirectorReason::BuyToehold, GetStake(target->held + ShareCount{shares}, target->total_shares));
		return false;
	}

	/* Rule 6. */

	/**
	 * Rule 6, investments. Spare cash earns nothing in the bank, so a director puts part of it
	 * into rivals' shares, and only below fair value (by the profile's discount); it sells a
	 * holding once it trades above fair value by the profile's premium. A conservative buys only
	 * profitable dividend payers, and leaves those that stop paying or make losses. Each month it
	 * buys at most one company, the cheapest relative to fair value, up to the profile's stake cap.
	 */
	void Invest()
	{
		for (const DirectorRival &rival : this->snapshot.rivals) {
			if (rival.held <= 0 || rival.sell_max <= 0 || rival.id == this->decision.memory.raid_target || this->traded.Test(rival.id)) continue;
			const BasisPoints gap = GetPriceGap(rival.price, rival.fair_value);
			DirectorReason reason;
			if (gap >= this->profile.sell_premium) {
				reason = DirectorReason::SellOvervalued;
			} else if (this->profile.dividend_payers_only && (rival.annual_earnings <= 0 || rival.dividend_yield <= 0)) {
				reason = DirectorReason::SellWeakIssuer;
			} else {
				continue;
			}
			this->Sell(rival, std::min(rival.held.base(), rival.sell_max), reason, gap);
		}

		if (this->budget <= 0) return;
		const BasisPoints conviction{DIRECTOR_MIN_CONVICTION.base() + static_cast<int32_t>(ScaleRandomNumber(this->snapshot.random, static_cast<uint32_t>(BASIS_POINTS_PER_UNIT - DIRECTOR_MIN_CONVICTION.base() + 1)))};
		const Money invest = ApplyBasisPoints(ApplyBasisPoints(this->budget, this->profile.invest_share, Rounding::Down), conviction, Rounding::Down);

		const DirectorRival *best = nullptr;
		BasisPoints best_gap{0};
		for (const DirectorRival &rival : this->snapshot.rivals) {
			if (!rival.listed || rival.buy_max <= 0 || rival.annual_earnings <= 0 || rival.id == this->decision.memory.raid_target || this->traded.Test(rival.id)) continue;
			if (this->profile.dividend_payers_only && rival.dividend_yield < DIRECTOR_INVEST_MIN_YIELD) continue;
			if (rival.held >= GetSharesForStake(rival.total_shares, this->profile.stake_cap)) continue;
			const BasisPoints gap = GetPriceGap(rival.price, rival.fair_value);
			if (gap > BasisPoints{-this->profile.buy_discount.base()}) continue;
			if (best == nullptr || gap < best_gap) {
				best = &rival;
				best_gap = gap;
			}
		}
		if (best == nullptr) return;

		/* Up to the stake cap: the cap's share count rounded down, so the stake stays below it. */
		const ShareCount cap{MulDivSaturating(best->total_shares.base(), this->profile.stake_cap.base(), BASIS_POINTS_PER_UNIT, Rounding::Down)};
		auto cost = [&](int64_t count) { return EstimatePurchaseCost(best->price, ShareCount{count}, best->public_float); };
		const int64_t shares = GetAffordableShares(std::min((cap - best->held).base(), best->buy_max), invest, cost);
		if (shares <= 0 || cost(shares) < this->min_trade) return;
		this->Buy(*best, shares, DirectorReason::BuyUndervalued, BasisPoints{-best_gap.base()});
	}
};

/**
 * Decide what a finance director does in one monthly review.
 * @param snapshot What the director sees.
 * @return The actions, in execution order, and the director's memory for the next review.
 */
DirectorDecision DecideDirectorActions(const DirectorSnapshot &snapshot)
{
	return DirectorReview(snapshot).Run();
}

/* The log. */

/** One million, for formatting amounts of money. */
static constexpr int64_t ONE_MILLION = 1'000'000;
/** One thousand, for formatting amounts of money. */
static constexpr int64_t ONE_THOUSAND = 1'000;
/** Amounts below this are written out in full. */
static constexpr int64_t COMPACT_MONEY_FROM = 10'000;

/**
 * Format an amount of money compactly for the log, e.g. "8500", "120k", "1.2M".
 * @param amount The amount.
 * @return The text.
 */
std::string FormatDirectorMoney(Money amount)
{
	const int64_t value = static_cast<int64_t>(amount);
	const std::string_view sign = value < 0 ? "-" : "";
	const uint64_t magnitude = value < 0 ? uint64_t{0} - static_cast<uint64_t>(value) : static_cast<uint64_t>(value);
	if (magnitude < COMPACT_MONEY_FROM) return fmt::format("{}{}", sign, magnitude);
	if (magnitude < ONE_MILLION) return fmt::format("{}{}k", sign, (magnitude + ONE_THOUSAND / 2) / ONE_THOUSAND);
	const uint64_t tenths = (magnitude + ONE_MILLION / 20) / (ONE_MILLION / 10);
	return fmt::format("{}{}.{}M", sign, tenths / 10, tenths % 10);
}

/**
 * Format a ratio as a percentage for the log, e.g. "31%" or "4.5%".
 * @param ratio The ratio.
 * @return The text.
 */
static std::string FormatDirectorPercent(BasisPoints ratio)
{
	const int32_t value = ratio.base();
	const int32_t magnitude = std::abs(value);
	const std::string_view sign = value < 0 ? "-" : "";
	if (magnitude >= 10 * BASIS_POINTS_PER_PERCENT) return fmt::format("{}{}%", sign, (magnitude + BASIS_POINTS_PER_PERCENT / 2) / BASIS_POINTS_PER_PERCENT);
	const int32_t tenths = (magnitude + BASIS_POINTS_PER_PERCENT / 20) / (BASIS_POINTS_PER_PERCENT / 10);
	return fmt::format("{}{}.{}%", sign, tenths / 10, tenths % 10);
}

/**
 * Format a share price for the log, e.g. "212.50".
 * @param price The price.
 * @return The text, in pounds with two decimals.
 */
static std::string FormatDirectorPrice(SharePrice price)
{
	constexpr int64_t CENT = SHARE_PRICE_SCALE / 100;
	const int64_t cents = price.base() / CENT;
	return fmt::format("{}.{:02}", cents / 100, cents % 100);
}

/**
 * Format a multiple for the log, e.g. "13.4x".
 * @param multiple The multiple.
 * @return The text.
 */
static std::string FormatDirectorMultiple(BasisPoints multiple)
{
	constexpr int32_t TENTH = BASIS_POINTS_PER_UNIT / 10;
	const int32_t tenths = multiple.base() / TENTH;
	return fmt::format("{}.{}x", tenths / 10, tenths % 10);
}

/**
 * Describe what an action does, for the log.
 * @param action The action.
 * @return The text, e.g. "buys 480 of company 1 at 212.50".
 */
static std::string DescribeWhat(const DirectorAction &action)
{
	switch (action.kind) {
		case DirectorActionKind::Ipo: return fmt::format("lists {} new shares at {}", action.amount, FormatDirectorPrice(action.price));
		case DirectorActionKind::Issue: return fmt::format("issues {} new shares at {}", action.amount, FormatDirectorPrice(action.price));
		case DirectorActionKind::Buyback: return fmt::format("buys back {} shares at {}", action.amount, FormatDirectorPrice(action.price));
		case DirectorActionKind::InjectFortune: return fmt::format("injects {} of the founder's fortune at {} per share", FormatDirectorMoney(action.amount), FormatDirectorPrice(action.price));
		case DirectorActionKind::SetDividend: return fmt::format("sets the dividend to {} (was {})", FormatDirectorPrice(SharePrice{action.amount}), FormatDirectorPrice(action.price));
		case DirectorActionKind::Buy: return fmt::format("buys {} of company {} at {}", action.amount, action.other, FormatDirectorPrice(action.price));
		case DirectorActionKind::Sell: return fmt::format("sells {} of company {} at {}", action.amount, action.other, FormatDirectorPrice(action.price));
		case DirectorActionKind::Merge: return fmt::format("merges company {}, net cost {}", action.other, FormatDirectorMoney(-action.cash));
		default: return "does nothing";
	}
}

/**
 * Describe why an action is taken, for the log.
 * @param action The action.
 * @param snapshot What the director saw.
 * @return The text, e.g. "undervalued 31%, spare cash 1.2M".
 */
static std::string DescribeWhy(const DirectorAction &action, const DirectorSnapshot &snapshot)
{
	const DirectorOwnCompany &own = snapshot.own;
	const DirectorFinances finances = AssessDirectorFinances(own);
	const std::string spare = FormatDirectorMoney(finances.spare);
	const std::string founder = FormatDirectorPercent(GetStake(own.founder_shares, own.total_shares));
	const std::string detail = FormatDirectorPercent(action.detail);
	const std::string_view signed_plus = action.detail > 0 ? "+" : "";
	switch (action.reason) {
		case DirectorReason::ListForCapital: return fmt::format("short of capital: loan {} of {}, spare cash {}; founder's stake {}{} once settled", FormatDirectorMoney(own.loan), FormatDirectorMoney(own.max_loan), spare, signed_plus, detail);
		case DirectorReason::ListWhileSharesAreDear: return fmt::format("shares are dear: the market pays {}; founder's stake {}{} once settled", FormatDirectorMultiple(snapshot.market_multiple), signed_plus, detail);
		case DirectorReason::ListAtOnce: return fmt::format("a raider lists as soon as it may; founder's stake {}{} once settled", signed_plus, detail);
		case DirectorReason::ListWhenCalm: return fmt::format("eligible for {} months, the economy is calm; founder's stake {}{} once settled", snapshot.memory.months_eligible + 1, signed_plus, detail);
		case DirectorReason::ListAfterWaiting: return fmt::format("eligible for {} months, waited long enough; founder's stake {}{} once settled", snapshot.memory.months_eligible + 1, signed_plus, detail);
		case DirectorReason::IssueForCapital: return fmt::format("short of capital: spare cash {}, price {} to fair value", spare, detail);
		case DirectorReason::IssueWhileSharesAreDear: return fmt::format("shares are dear: the market pays {}, founder {}", FormatDirectorMultiple(snapshot.market_multiple), founder);
		case DirectorReason::DividendStart: return fmt::format("pays out {} of earnings {}, spare cash {}", detail, FormatDirectorMoney(own.annual_earnings), spare);
		case DirectorReason::DividendRaise: return fmt::format("earnings {} allow {} payout, spare cash {}", FormatDirectorMoney(own.annual_earnings), detail, spare);
		case DirectorReason::DividendTrim: return fmt::format("earnings {} no longer cover the dividend", FormatDirectorMoney(own.annual_earnings));
		case DirectorReason::DividendCutCashTight: return fmt::format("cash tight: spare cash {}", spare);
		case DirectorReason::DividendDefence: return fmt::format("defence: company {} holds {}", action.other, detail);
		case DirectorReason::BuybackShareCheap: return fmt::format("undervalued {}, spare cash {}", detail, spare);
		case DirectorReason::BuybackDefence: return fmt::format("defence: company {} holds {}, founder {}", action.other, detail, founder);
		case DirectorReason::InjectDefence: return fmt::format("defence: company {} holds {}, founder {}", action.other, detail, founder);
		case DirectorReason::BuyUndervalued: return fmt::format("undervalued {}, spare cash {}", detail, spare);
		case DirectorReason::BuyTowardsControl: return fmt::format("raid: stake {} after the purchase, spare cash {}", detail, spare);
		case DirectorReason::BuyToehold: return fmt::format("toehold: stake {} after the purchase, waiting for the founder to dilute, spare cash {}", detail, spare);
		case DirectorReason::SellOvervalued: return fmt::format("overvalued {}", detail);
		case DirectorReason::SellForCash: return fmt::format("needs cash: spare cash {}", spare);
		case DirectorReason::SellWeakIssuer: return "the company stopped paying dividends or makes losses";
		case DirectorReason::MergeControlled: return fmt::format("controls {}, spare cash {}", detail, spare);
		default: return "no reason";
	}
}

/**
 * Describe an action for the log: what it does and why.
 * @param action The action.
 * @param snapshot What the director saw when it decided.
 * @return The text, e.g. "buys 480 of company 1 at 212.50 - undervalued 31%, spare cash 1.2M".
 */
std::string DescribeDirectorAction(const DirectorAction &action, const DirectorSnapshot &snapshot)
{
	return fmt::format("{} - {}", DescribeWhat(action), DescribeWhy(action, snapshot));
}
