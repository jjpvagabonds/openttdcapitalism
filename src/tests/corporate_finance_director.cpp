/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_finance_director.cpp Tests of the finance director: each decision rule with each
 * personality (given this snapshot, these actions), the properties every decision keeps (within the
 * spare cash, within what the exchange accepts, deterministic, no raids when passive), and the
 * shell with real companies. A test exchange prices every action with the exchange's own formulas
 * for the snapshot's companies: the director prices nothing itself.
 */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../company_base.h"
#include "../corporate/corporate_hooks.h"
#include "../corporate/corporate_text.h"
#include "../corporate/finance_director_base.h"
#include "../corporate/finance_director_calc.h"
#include "../corporate/finance_director_func.h"
#include "../corporate/finance_director_log.h"
#include "../corporate/ledger_func.h"
#include "../corporate/stock_calc.h"
#include "../corporate/stock_func.h"
#include "../settings_type.h"
#include "../timer/timer_game_economy.h"

#include "../table/strings.h"

#include "../safeguards.h"

static const CompanyID SELF{0}; ///< The director's company.
static const CompanyID RIVAL{1}; ///< Another company.
static const CompanyID OTHER{2}; ///< A third company.

/** One pound as a share price. */
static constexpr int64_t POUND = SHARE_PRICE_SCALE;

/**
 * A healthy listed company: £5M cash, no loan, £1M earnings a year, founder 60 %, price at fair
 * value. Reserve: two quarters of £200k costs, £400k; spare cash £4.6M.
 * @return The company.
 */
static DirectorOwnCompany MakeOwn()
{
	DirectorOwnCompany own;
	own.id = SELF;
	own.cash = 5'000'000;
	own.loan = 0;
	own.max_loan = 300'000;
	own.quarterly_costs = 200'000;
	own.quarters = 12;
	own.annual_earnings = 1'000'000;
	own.listed = true;
	own.price = SharePrice{500 * POUND};
	own.fair_value = SharePrice{500 * POUND};
	own.total_shares = ShareCount{16'666};
	own.founder_shares = ShareCount{10'000};
	own.public_float = ShareCount{6'666};
	own.issue_range = {1, 3'333};
	own.buyback_range = {1, 833};
	own.retained_earnings = 10'000'000;
	own.dividend_range = {0, 600 * POUND};
	return own;
}

/**
 * Make an unlisted company eligible for an IPO. Its shares count at the private value, 10 % below
 * the fair value: most of its value is earnings value, which a listing would no longer discount.
 * @param own The company to change.
 */
static void MakeUnlisted(DirectorOwnCompany &own)
{
	own.listed = false;
	own.price = SharePrice{450 * POUND};
	own.total_shares = ShareCount{10'000};
	own.public_float = ShareCount{0};
	own.issue_range = {};
	own.buyback_range = {};
	own.ipo_range = {527, 6'666};
}

/**
 * Estimate what a toehold in a rival costs, as the exchange does: one monthly volume at a time, the
 * price impact starting afresh every month.
 * @param rival The rival.
 * @return The cost with fees.
 */
static Money EstimateToeholdCost(const DirectorRival &rival)
{
	ShareCount missing = GetSharesForStake(rival.total_shares, DIRECTOR_TOEHOLD_STAKE) - rival.held;
	ShareCount float_shares = rival.public_float;
	const ShareCount cap = GetMonthlyVolumeCap(rival.total_shares);
	Money cost = 0;
	while (missing > 0 && float_shares > 0) {
		const ShareCount batch = std::min({missing, cap, float_shares});
		const TradeExecution execution = ExecuteAgainstFloat(rival.price, SharePrice{0}, batch, float_shares, StockTradeAction::Buy);
		cost += execution.value + execution.fee;
		float_shares -= batch;
		missing -= batch;
	}
	return cost;
}

/**
 * A listed rival whose founder holds 40 %, priced at fair value, paying a 3 % dividend.
 * @param id The rival.
 * @return The rival.
 */
static DirectorRival MakeRival(CompanyID id)
{
	DirectorRival rival;
	rival.id = id;
	rival.listed = true;
	rival.price = SharePrice{100 * POUND};
	rival.fair_value = SharePrice{100 * POUND};
	rival.total_shares = ShareCount{20'000};
	rival.founder_shares = ShareCount{8'000};
	rival.public_float = ShareCount{12'000};
	rival.annual_earnings = 500'000;
	rival.dividend_yield = BasisPoints{300};
	rival.cash = 1'000'000;
	rival.loan = 0;
	rival.buy_max = 1'000;
	rival.toehold_cost = EstimateToeholdCost(rival);
	return rival;
}

/**
 * A snapshot of a healthy listed company without rivals, outside a board meeting.
 * @param personality The director's personality.
 * @return The snapshot.
 */
static DirectorSnapshot MakeSnapshot(DirectorPersonality personality)
{
	DirectorSnapshot snapshot;
	snapshot.personality = personality;
	snapshot.aggression = DirectorAggression::Normal;
	snapshot.phase = ClimatePhase::Expansion;
	snapshot.market_multiple = BasisPoints{120'000};
	snapshot.own = MakeOwn();
	snapshot.random = 0x8000'0000;
	return snapshot;
}

/**
 * The exchange as the tests price it: the exchange's own formulas (stock_calc.h) applied to the
 * snapshot's companies, with no price impact left from earlier trades this month. The fair equity of
 * a company is its fair value times its shares.
 */
class TestExchange : public DirectorExchange {
public:
	/**
	 * Price for a snapshot.
	 * @param snapshot The snapshot; must outlive the exchange.
	 * @param price_factor A factor on every trade's price, to check that the director's figures come from here.
	 */
	explicit TestExchange(const DirectorSnapshot &snapshot, BasisPoints price_factor = BASIS_POINTS_FULL) : snapshot(snapshot), price_factor(price_factor) {}

	StockQuote QuoteTrade(StockTradeAction action, CompanyID issuer, ShareCount shares) const override
	{
		const DirectorRival *rival = nullptr;
		for (const DirectorRival &r : this->snapshot.rivals) {
			if (r.id == issuer) rival = &r;
		}
		if (rival == nullptr || !rival->listed) return StockQuote::Refused(StockRefusal::NotListed);
		const bool buy = action == StockTradeAction::Buy;
		if (shares <= 0) return StockQuote::Refused(StockRefusal::InvalidAmount);
		if (buy && shares > rival->public_float) return StockQuote::Refused(StockRefusal::NotEnoughFloat);
		if (buy && shares.base() > rival->buy_max) return StockQuote::Refused(StockRefusal::MonthlyVolumeExceeded);
		if (!buy && (shares > rival->held || shares.base() > rival->sell_max)) return StockQuote::Refused(StockRefusal::NotEnoughShares);
		const TradeExecution execution = ExecuteAgainstFloat(ScaleSharePrice(rival->price, this->price_factor, Rounding::Up), SharePrice{0}, shares, rival->public_float, action);
		StockQuote quote;
		quote.shares = shares;
		quote.price = execution.average_price;
		quote.value = execution.value;
		quote.fee = execution.fee;
		quote.cash = buy ? -(execution.value + execution.fee) : execution.value - execution.fee;
		quote.price_after = execution.after;
		if (buy && this->snapshot.own.cash < -quote.cash) quote.refusal = StockRefusal::NotEnoughCash;
		return quote;
	}

	StockOrderPreview PreviewCapital(StockCapitalAction action, int64_t amount) const override
	{
		const DirectorOwnCompany &own = this->snapshot.own;
		StockOrderPreview preview;
		StockQuote &quote = preview.quote;
		auto in_range = [&](const StockRange &range) { return !range.IsEmpty() && amount >= range.min && amount <= range.max; };
		switch (action) {
			case StockCapitalAction::Ipo:
			case StockCapitalAction::Issue: {
				const bool ipo = action == StockCapitalAction::Ipo;
				if (!in_range(ipo ? own.ipo_range : own.issue_range)) return {StockQuote::Refused(ipo ? StockRefusal::IpoSizeOutOfRange : StockRefusal::IssueAllowanceExceeded)};
				const ShareCount shares{amount};
				const IssueTerms terms = PriceIssue(GetIssueReferencePrice(own.fair_value, ipo ? BASIS_POINTS_NONE : own.sentiment), ipo ? STOCK_IPO_DISCOUNT : GetIssueDiscount(shares, own.total_shares), shares);
				quote.shares = shares;
				quote.price = terms.price;
				quote.value = terms.gross;
				quote.fee = terms.fee;
				quote.cash = terms.gross - terms.fee;
				const SharePrice fair_after = GetPricePerShare(GetSharesValue(own.total_shares, own.fair_value, Rounding::Down) + quote.cash, own.total_shares + shares, Rounding::Down);
				preview.settled_price_before = own.price;
				preview.settled_price_after = GetSettledPrice(fair_after, ipo ? BASIS_POINTS_NONE : own.sentiment);
				break;
			}
			case StockCapitalAction::Buyback: {
				if (!in_range(own.buyback_range)) return {StockQuote::Refused(StockRefusal::MonthlyVolumeExceeded)};
				if (amount > own.public_float.base()) return {StockQuote::Refused(StockRefusal::NotEnoughFloat)};
				const TradeExecution execution = ExecuteAgainstFloat(own.price, SharePrice{0}, ShareCount{amount}, own.public_float, StockTradeAction::Buy);
				quote.shares = ShareCount{amount};
				quote.price = GetBuybackPrice(execution, own.fair_value);
				quote.value = GetSharesValue(quote.shares, quote.price, Rounding::Up);
				quote.fee = ApplyBasisPoints(quote.value, STOCK_BROKER_FEE, Rounding::Up);
				quote.cash = -(quote.value + quote.fee);
				if (own.cash < -quote.cash) quote.refusal = StockRefusal::NotEnoughCash;
				break;
			}
			case StockCapitalAction::InjectFortune: {
				if (!in_range(own.injection_range)) return {StockQuote::Refused(StockRefusal::NotEnoughFortune)};
				quote.price = std::max(own.price, own.fair_value);
				quote.shares = ShareCount{MulDivSaturating(amount, SHARE_PRICE_SCALE, quote.price.base(), Rounding::Down)};
				quote.value = GetSharesValue(quote.shares, quote.price, Rounding::Up);
				quote.cash = quote.value;
				break;
			}
			case StockCapitalAction::SetDividend:
				if (!in_range(own.dividend_range)) return {StockQuote::Refused(StockRefusal::DividendNotCovered)};
				quote.price = SharePrice{amount};
				quote.value = GetDividendPayout(own.total_shares, quote.price);
				break;
			default:
				return {StockQuote::Refused(StockRefusal::InvalidAction)};
		}
		return preview;
	}

private:
	const DirectorSnapshot &snapshot; ///< The snapshot whose companies are priced.
	BasisPoints price_factor; ///< Factor on every trade's price.
};

/**
 * Find the actions of a kind.
 * @param decision The decision.
 * @param kind The kind.
 * @return The actions of that kind, in order.
 */
static std::vector<DirectorAction> Find(const DirectorDecision &decision, DirectorActionKind kind)
{
	std::vector<DirectorAction> found;
	for (const DirectorAction &action : decision.actions) {
		if (action.kind == kind) found.push_back(action);
	}
	return found;
}

/**
 * Check that a decision keeps every promise of the director: it spends no more than the spare cash
 * (purchases, buybacks and mergers, plus the next dividend), and every action is within what the
 * exchange accepts according to the snapshot.
 * @param snapshot What the director saw.
 * @param decision What it decided.
 */
static void CheckDecisionIsSound(const DirectorSnapshot &snapshot, const DirectorDecision &decision)
{
	const DirectorFinances finances = AssessDirectorFinances(snapshot.own);
	SharePrice dividend = snapshot.own.dividend_per_share;
	Money spent = 0;
	CompanyMask traded{};
	int buybacks = 0;
	for (size_t i = 0; i < decision.actions.size(); i++) {
		const DirectorAction &action = decision.actions[i];
		INFO("action " << i << ": " << DescribeDirectorAction(action, snapshot));
		const DirectorRival *rival = nullptr;
		for (const DirectorRival &r : snapshot.rivals) {
			if (r.id == action.other) rival = &r;
		}
		switch (action.kind) {
			case DirectorActionKind::Ipo:
				CHECK_FALSE(snapshot.own.listed);
				CHECK(action.amount >= snapshot.own.ipo_range.min);
				CHECK(action.amount <= snapshot.own.ipo_range.max);
				break;
			case DirectorActionKind::Issue:
				CHECK(action.amount >= snapshot.own.issue_range.min);
				CHECK(action.amount <= snapshot.own.issue_range.max);
				break;
			case DirectorActionKind::Buyback:
				CHECK(action.amount >= snapshot.own.buyback_range.min);
				CHECK(action.amount <= snapshot.own.buyback_range.max);
				spent -= action.cash;
				buybacks++;
				break;
			case DirectorActionKind::InjectFortune:
				CHECK(action.amount >= snapshot.own.injection_range.min);
				CHECK(action.amount <= snapshot.own.injection_range.max);
				break;
			case DirectorActionKind::SetDividend:
				CHECK(action.amount >= 0);
				CHECK(action.amount <= STOCK_MAX_PRICE.base());
				/* Dividends are paid out of the retained earnings only: the director never declares more than the exchange accepts. */
				if (!snapshot.own.dividend_range.IsEmpty()) CHECK(action.amount <= snapshot.own.dividend_range.max);
				dividend = SharePrice{action.amount};
				break;
			case DirectorActionKind::Buy:
				REQUIRE(rival != nullptr);
				CHECK(action.amount > 0);
				CHECK(action.amount <= rival->buy_max);
				CHECK_FALSE(traded.Test(action.other));
				traded.Set(action.other);
				spent -= action.cash;
				break;
			case DirectorActionKind::Sell:
				REQUIRE(rival != nullptr);
				CHECK(action.amount > 0);
				CHECK(action.amount <= std::min(rival->held.base(), rival->sell_max));
				CHECK_FALSE(traded.Test(action.other));
				traded.Set(action.other);
				break;
			case DirectorActionKind::Merge:
				REQUIRE(rival != nullptr);
				CHECK(rival->merger_allowed);
				CHECK(i + 1 == decision.actions.size());
				spent += std::max<Money>(-action.cash, 0);
				break;
			default:
				FAIL("unknown action");
		}
	}
	CHECK(buybacks <= 1);
	/* A dividend the retained earnings no longer cover is cut before it is missed. */
	if (!snapshot.own.dividend_range.IsEmpty()) CHECK(dividend.base() <= snapshot.own.dividend_range.max);
	/* The next dividend is paid on the shares outstanding now; new shares of this review bring their own cash. A
	 * dividend the review set takes no more than the spare cash, one it kept may take half the reserve as well. */
	const Money spare = std::max<Money>(finances.spare, 0);
	const Money payout = GetDividendPayout(snapshot.own.total_shares, dividend);
	const bool kept = dividend == snapshot.own.dividend_per_share;
	INFO("spent " << static_cast<int64_t>(spent) << ", payout " << static_cast<int64_t>(payout) << ", spare " << static_cast<int64_t>(finances.spare));
	if (kept) {
		CHECK(payout <= std::max<Money>(finances.spare + ApplyBasisPoints(finances.reserve, DIRECTOR_DIVIDEND_CUT_RESERVE_SHARE, Rounding::Down), 0));
	} else {
		CHECK(payout <= spare);
	}
	CHECK(spent <= std::max<Money>(spare - payout, 0));
}

/**
 * Decide and check that the decision is sound.
 * @param snapshot What the director sees.
 * @return The decision.
 */
static DirectorDecision Decide(const DirectorSnapshot &snapshot)
{
	const DirectorDecision decision = DecideDirectorActions(snapshot, TestExchange(snapshot));
	CheckDecisionIsSound(snapshot, decision);
	return decision;
}

TEST_CASE("Finance director - spare cash keeps a reserve and never counts borrowed money", "[corporate]")
{
	DirectorOwnCompany own = MakeOwn();
	DirectorFinances finances = AssessDirectorFinances(own);
	/* Two quarters of costs exceed half the maximum loan. */
	CHECK(finances.reserve == 400'000);
	CHECK(finances.spare == 4'600'000);
	CHECK_FALSE(finances.short_of_capital);
	CHECK_FALSE(finances.needs_cash);

	/* A small company keeps half its maximum loan. */
	own.quarterly_costs = 10'000;
	CHECK(AssessDirectorFinances(own).reserve == 150'000);

	/* A script AI on a large loan: lots of cash, none of it spare. */
	own = MakeOwn();
	own.cash = 600'000;
	own.loan = 290'000;
	finances = AssessDirectorFinances(own);
	CHECK(finances.spare == 600'000 - 290'000 - 400'000);
	CHECK(finances.short_of_capital);
	CHECK(finances.needs_cash);
	CHECK(finances.shortfall == 90'000);

	/* Little cash and no loan: not short of capital (it can borrow), but it needs cash. */
	own.loan = 0;
	own.cash = 300'000;
	finances = AssessDirectorFinances(own);
	CHECK_FALSE(finances.short_of_capital);
	CHECK(finances.needs_cash);
	CHECK(finances.shortfall == 100'000);
}

TEST_CASE("Finance director - personalities are drawn evenly and derived deterministically", "[corporate]")
{
	CHECK(DrawDirectorPersonality(0) == DirectorPersonality::Conservative);
	CHECK(DrawDirectorPersonality(UINT32_MAX) == DirectorPersonality::Raider);
	std::array<int, DIRECTOR_PERSONALITY_COUNT> drawn{};
	std::array<int, DIRECTOR_PERSONALITY_COUNT> derived{};
	constexpr int SAMPLES = 3'000;
	for (int i = 0; i < SAMPLES; i++) {
		drawn[to_underlying(DrawDirectorPersonality(static_cast<uint32_t>(i) * (UINT32_MAX / SAMPLES)))]++;
		/* Neighbouring seeds, as companies' saved names and indices are. */
		derived[to_underlying(DeriveDirectorPersonality(static_cast<uint32_t>(i)))]++;
		CHECK(DeriveDirectorPersonality(static_cast<uint32_t>(i)) == DeriveDirectorPersonality(static_cast<uint32_t>(i)));
	}
	for (size_t p = 0; p < DIRECTOR_PERSONALITY_COUNT; p++) {
		CHECK(drawn[p] >= SAMPLES / 4);
		CHECK(derived[p] >= SAMPLES / 4);
	}

	/* A new AI gets one of the personalities the fewest other AIs have: three AIs are one of each. */
	CHECK(DrawDirectorPersonality(0, {1, 1, 0}) == DirectorPersonality::Raider);
	CHECK(DrawDirectorPersonality(UINT32_MAX, {1, 1, 0}) == DirectorPersonality::Raider);
	CHECK(DrawDirectorPersonality(0, {1, 0, 0}) == DirectorPersonality::Opportunist);
	CHECK(DrawDirectorPersonality(UINT32_MAX, {1, 0, 0}) == DirectorPersonality::Raider);
	CHECK(DrawDirectorPersonality(0, {2, 2, 2}) == DirectorPersonality::Conservative);
	CHECK(DrawDirectorPersonality(UINT32_MAX, {0, 0, 0}) == DirectorPersonality::Raider);
}

TEST_CASE("Finance director - listing by personality", "[corporate]")
{
	DirectorSnapshot snapshot = MakeSnapshot(DirectorPersonality::Raider);
	MakeUnlisted(snapshot.own);

	/* Boards decide listings: nothing happens outside a board meeting. */
	CHECK(Find(Decide(snapshot), DirectorActionKind::Ipo).empty());
	snapshot.board_meeting = true;

	/* A raider lists at once, and big: 40 % of the post-issue total. */
	std::vector<DirectorAction> ipo = Find(Decide(snapshot), DirectorActionKind::Ipo);
	REQUIRE(ipo.size() == 1);
	CHECK(ipo[0].reason == DirectorReason::ListAtOnce);
	CHECK(ipo[0].amount == 6'666);

	/* A conservative waits half a year, then lists small when the economy is calm, but not in a slump. */
	snapshot.personality = DirectorPersonality::Conservative;
	CHECK(Find(Decide(snapshot), DirectorActionKind::Ipo).empty());
	snapshot.memory.months_eligible = DIRECTOR_CALM_LISTING_WAIT_MONTHS;
	ipo = Find(Decide(snapshot), DirectorActionKind::Ipo);
	REQUIRE(ipo.size() == 1);
	CHECK(ipo[0].reason == DirectorReason::ListWhenCalm);
	CHECK(ipo[0].amount == 1'764);
	snapshot.phase = ClimatePhase::Depression;
	CHECK(Find(Decide(snapshot), DirectorActionKind::Ipo).empty());
	/* Its patience runs out after two years, slump or not. */
	snapshot.memory.months_eligible = GetDirectorProfile(DirectorPersonality::Conservative).listing_patience_months;
	ipo = Find(Decide(snapshot), DirectorActionKind::Ipo);
	REQUIRE(ipo.size() == 1);
	CHECK(ipo[0].reason == DirectorReason::ListAfterWaiting);

	/* An opportunist lists when shares are dear. */
	snapshot.personality = DirectorPersonality::Opportunist;
	snapshot.memory.months_eligible = 1;
	CHECK(Find(Decide(snapshot), DirectorActionKind::Ipo).empty());
	snapshot.market_multiple = DIRECTOR_DEAR_LISTING_MULTIPLE;
	ipo = Find(Decide(snapshot), DirectorActionKind::Ipo);
	REQUIRE(ipo.size() == 1);
	CHECK(ipo[0].reason == DirectorReason::ListWhileSharesAreDear);

	/* Anybody short of capital lists. */
	snapshot.market_multiple = BasisPoints{80'000};
	snapshot.own.cash = 350'000;
	snapshot.own.loan = 300'000;
	ipo = Find(Decide(snapshot), DirectorActionKind::Ipo);
	REQUIRE(ipo.size() == 1);
	CHECK(ipo[0].reason == DirectorReason::ListForCapital);

	/* Not when the exchange would refuse it (accounts too short, book value not positive). */
	snapshot.own.ipo_range = {};
	CHECK(Find(Decide(snapshot), DirectorActionKind::Ipo).empty());
	CHECK(Decide(snapshot).memory.months_eligible == 0);
}

TEST_CASE("Finance director - lists without need of capital only when the listing pays the founder", "[corporate]")
{
	DirectorSnapshot snapshot = MakeSnapshot(DirectorPersonality::Conservative);
	MakeUnlisted(snapshot.own);
	snapshot.board_meeting = true;
	snapshot.memory.months_eligible = GetDirectorProfile(DirectorPersonality::Conservative).listing_patience_months;

	/* At a private value 10 % below fair value, a listing of 15 % at 90 % of fair value less the fee adds about 9 %. */
	std::vector<DirectorAction> ipo = Find(Decide(snapshot), DirectorActionKind::Ipo);
	REQUIRE(ipo.size() == 1);
	CHECK(ipo[0].detail > DIRECTOR_MIN_LISTING_GAIN);
	CHECK(ipo[0].detail < BasisPoints{1'000});

	/* A company whose value is all book value loses no discount by listing, only the IPO's: it stays private, whatever its patience. */
	snapshot.own.price = snapshot.own.fair_value;
	CHECK(Find(Decide(snapshot), DirectorActionKind::Ipo).empty());
	snapshot.personality = DirectorPersonality::Opportunist;
	snapshot.market_multiple = DIRECTOR_DEAR_LISTING_MULTIPLE;
	CHECK(Find(Decide(snapshot), DirectorActionKind::Ipo).empty());

	/* Capital is a reason of its own: a raider lists at once, a company short of capital lists, at a cost to the founder. */
	snapshot.personality = DirectorPersonality::Raider;
	ipo = Find(Decide(snapshot), DirectorActionKind::Ipo);
	REQUIRE(ipo.size() == 1);
	CHECK(ipo[0].reason == DirectorReason::ListAtOnce);
	CHECK(ipo[0].detail < 0);
	snapshot.personality = DirectorPersonality::Conservative;
	snapshot.own.cash = 350'000;
	snapshot.own.loan = 300'000;
	ipo = Find(Decide(snapshot), DirectorActionKind::Ipo);
	REQUIRE(ipo.size() == 1);
	CHECK(ipo[0].reason == DirectorReason::ListForCapital);
}

TEST_CASE("Finance director - dividends: policy by personality, cuts when cash is tight, restored later", "[corporate]")
{
	DirectorSnapshot snapshot = MakeSnapshot(DirectorPersonality::Conservative);
	snapshot.board_meeting = true;

	/* A conservative pays half its earnings: £125k a quarter on 16'666 shares is £7.50 a share. */
	std::vector<DirectorAction> dividends = Find(Decide(snapshot), DirectorActionKind::SetDividend);
	REQUIRE(dividends.size() == 1);
	CHECK(dividends[0].reason == DirectorReason::DividendStart);
	CHECK(dividends[0].amount == 7'500'000);

	/* A raider pays a tenth: £1.50. */
	snapshot.personality = DirectorPersonality::Raider;
	dividends = Find(Decide(snapshot), DirectorActionKind::SetDividend);
	REQUIRE(dividends.size() == 1);
	CHECK(dividends[0].amount == 1'500'000);

	/* No dividend while the cash is borrowed, nor while the spare cash is less than a reserve: the business is not comfortably in cash. */
	snapshot.own.cash = 600'000;
	snapshot.own.loan = 290'000;
	CHECK(Find(Decide(snapshot), DirectorActionKind::SetDividend).empty());
	snapshot.own.cash = 700'000;
	snapshot.own.loan = 0;
	CHECK(Find(Decide(snapshot), DirectorActionKind::SetDividend).empty());

	/* A dividend paid already is kept while its payout takes no more than the spare cash and half the reserve ... */
	snapshot = MakeSnapshot(DirectorPersonality::Conservative);
	snapshot.own.cash = 450'000;
	snapshot.own.dividend_per_share = SharePrice{15 * POUND};
	CHECK(Find(Decide(snapshot), DirectorActionKind::SetDividend).empty());
	/* ... beyond that, cash is tight: it is cut at once, board meeting or not, to a quarter of the £50k spare cash. */
	snapshot.own.dividend_per_share = SharePrice{20 * POUND};
	DirectorDecision decision = Decide(snapshot);
	dividends = Find(decision, DirectorActionKind::SetDividend);
	REQUIRE(dividends.size() == 1);
	CHECK(dividends[0].reason == DirectorReason::DividendCutCashTight);
	CHECK(dividends[0].amount == 750'000);
	CHECK(decision.memory.months_since_dividend_cut == 0);
	/* With the cash short of the loan and half the reserve already, even a small dividend goes, to zero. */
	snapshot.own.cash = 150'000;
	snapshot.own.dividend_per_share = SharePrice{POUND};
	dividends = Find(Decide(snapshot), DirectorActionKind::SetDividend);
	REQUIRE(dividends.size() == 1);
	CHECK(dividends[0].reason == DirectorReason::DividendCutCashTight);
	CHECK(dividends[0].amount == 0);

	/* After a cut the dividend stays down for a year, then it is restored. */
	snapshot = MakeSnapshot(DirectorPersonality::Conservative);
	snapshot.board_meeting = true;
	snapshot.own.dividend_per_share = SharePrice{3 * POUND};
	snapshot.memory.months_since_dividend_cut = 0;
	CHECK(Find(Decide(snapshot), DirectorActionKind::SetDividend).empty());
	snapshot.memory.months_since_dividend_cut = DIRECTOR_DIVIDEND_RESTORE_MONTHS;
	dividends = Find(Decide(snapshot), DirectorActionKind::SetDividend);
	REQUIRE(dividends.size() == 1);
	CHECK(dividends[0].reason == DirectorReason::DividendRaise);
	CHECK(dividends[0].amount == 7'500'000);

	/* Earnings fall to a fifth: the conservative keeps its dividend while the cash covers it, the opportunist trims it. */
	snapshot.own.dividend_per_share = SharePrice{7'500'000};
	snapshot.own.annual_earnings = 200'000;
	CHECK(Find(Decide(snapshot), DirectorActionKind::SetDividend).empty());
	snapshot.personality = DirectorPersonality::Opportunist;
	dividends = Find(Decide(snapshot), DirectorActionKind::SetDividend);
	REQUIRE(dividends.size() == 1);
	CHECK(dividends[0].reason == DirectorReason::DividendTrim);
	CHECK(dividends[0].amount == 750'000);

	/* A token dividend is not started. */
	snapshot = MakeSnapshot(DirectorPersonality::Raider);
	snapshot.board_meeting = true;
	snapshot.own.annual_earnings = 100'000;
	CHECK(Find(Decide(snapshot), DirectorActionKind::SetDividend).empty());
}

TEST_CASE("Finance director - dividends are paid out of profits: a director respects the retained earnings", "[corporate]")
{
	DirectorSnapshot snapshot = MakeSnapshot(DirectorPersonality::Conservative);
	snapshot.board_meeting = true;

	/* Retained earnings of 300k keep only 75k a quarter going for a year: 4.50 a share, not the 7.50 half the earnings would pay. */
	snapshot.own.retained_earnings = 300'000;
	snapshot.own.dividend_range = {0, GetLargestDividendCovered(300'000, snapshot.own.total_shares).base()};
	std::vector<DirectorAction> dividends = Find(Decide(snapshot), DirectorActionKind::SetDividend);
	REQUIRE(dividends.size() == 1);
	CHECK(dividends[0].reason == DirectorReason::DividendStart);
	CHECK(dividends[0].amount == 4'500'000);

	/* A company that has borrowed its cash but earned nothing pays nothing, however much cash it holds. */
	snapshot.own.retained_earnings = 0;
	snapshot.own.dividend_range = {0, 0};
	snapshot.own.cash = 20'000'000;
	CHECK(Find(Decide(snapshot), DirectorActionKind::SetDividend).empty());

	/* Losses used the profits up: a dividend paid so far is cut to what they still cover, board meeting or not, rather than missed. */
	snapshot = MakeSnapshot(DirectorPersonality::Conservative);
	snapshot.own.dividend_per_share = SharePrice{7 * POUND};
	snapshot.own.retained_earnings = 50'000;
	snapshot.own.dividend_range = {0, GetLargestDividendCovered(50'000, snapshot.own.total_shares).base()};
	DirectorDecision decision = Decide(snapshot);
	dividends = Find(decision, DirectorActionKind::SetDividend);
	REQUIRE(dividends.size() == 1);
	CHECK(dividends[0].reason == DirectorReason::DividendCutProfits);
	CHECK(dividends[0].amount <= snapshot.own.dividend_range.max);
	CHECK(decision.memory.months_since_dividend_cut == 0);
}

TEST_CASE("Finance director - issues for capital at a fair price, never below the control floor", "[corporate]")
{
	DirectorSnapshot snapshot = MakeSnapshot(DirectorPersonality::Opportunist);
	snapshot.board_meeting = true;
	snapshot.own.cash = 350'000;
	snapshot.own.loan = 290'000;

	/* Short of capital and the market not cool on it: at least a reserve's worth, as few shares as the exchange's terms need for that. */
	std::vector<DirectorAction> issues = Find(Decide(snapshot), DirectorActionKind::Issue);
	REQUIRE(issues.size() == 1);
	CHECK(issues[0].reason == DirectorReason::IssueForCapital);
	const TestExchange exchange(snapshot);
	CHECK(issues[0].cash == exchange.PreviewCapital(StockCapitalAction::Issue, issues[0].amount).quote.cash);
	CHECK(issues[0].cash >= Money{400'000});
	CHECK(exchange.PreviewCapital(StockCapitalAction::Issue, issues[0].amount - 1).quote.cash < Money{400'000});

	/* Not while the market is cool on the company: the issue would be priced from the settled price, below fair value. */
	snapshot.own.sentiment = BasisPoints{-600};
	snapshot.own.price = GetSettledPrice(snapshot.own.fair_value, snapshot.own.sentiment);
	CHECK(Find(Decide(snapshot), DirectorActionKind::Issue).empty());
	snapshot.own.sentiment = BasisPoints{0};
	snapshot.own.price = SharePrice{500 * POUND};

	/* The conservative's founder holds exactly its floor of 60 %: no room for an issue. */
	snapshot.personality = DirectorPersonality::Conservative;
	CHECK(Find(Decide(snapshot), DirectorActionKind::Issue).empty());

	/* The opportunist's floor (45 %) limits a large need. */
	snapshot.personality = DirectorPersonality::Opportunist;
	snapshot.own.issue_range = {1, 10'000};
	snapshot.own.loan = 3'000'000;
	snapshot.own.cash = 0;
	snapshot.own.max_loan = 3'000'000;
	issues = Find(Decide(snapshot), DirectorActionKind::Issue);
	REQUIRE(issues.size() == 1);
	CHECK(issues[0].amount == 22'222 - 16'666);

	/* An opportunist sells equity it does not need while shares are dear; nobody else does. */
	snapshot = MakeSnapshot(DirectorPersonality::Opportunist);
	snapshot.board_meeting = true;
	snapshot.market_multiple = DIRECTOR_DEAR_ISSUE_MULTIPLE;
	issues = Find(Decide(snapshot), DirectorActionKind::Issue);
	REQUIRE(issues.size() == 1);
	CHECK(issues[0].reason == DirectorReason::IssueWhileSharesAreDear);
	CHECK(issues[0].amount == 3'333);
	snapshot.personality = DirectorPersonality::Raider;
	CHECK(Find(Decide(snapshot), DirectorActionKind::Issue).empty());
}

TEST_CASE("Finance director - no buyback for cheap shares: at fair value it buys nothing", "[corporate]")
{
	/* The shares trade 20 % below fair value with cash to spare. A buyback pays at least fair value, so it
	 * would only pay the broker: no personality buys back without a threat. */
	for (const DirectorPersonality personality : {DirectorPersonality::Conservative, DirectorPersonality::Opportunist, DirectorPersonality::Raider}) {
		DirectorSnapshot snapshot = MakeSnapshot(personality);
		snapshot.board_meeting = true;
		snapshot.own.sentiment = BasisPoints{-2'000};
		snapshot.own.price = SharePrice{400 * POUND};
		CHECK(Find(Decide(snapshot), DirectorActionKind::Buyback).empty());
	}
}

TEST_CASE("Finance director - investing: only what promises more than the fees, held for a year, sold for a reason", "[corporate]")
{
	DirectorSnapshot snapshot = MakeSnapshot(DirectorPersonality::Opportunist);
	snapshot.rivals = {MakeRival(RIVAL), MakeRival(OTHER)};

	/* Below fair value is no reason to buy: 20 % below on the market's mood, the outlook a mere 1.8 %. */
	snapshot.rivals[0].price = SharePrice{80 * POUND};
	snapshot.rivals[0].sentiment = BasisPoints{-2'000};
	snapshot.rivals[0].outlook = BasisPoints{176};
	snapshot.rivals[0].dividend_yield = BASIS_POINTS_NONE;
	snapshot.rivals[1].dividend_yield = BASIS_POINTS_NONE;
	CHECK(Find(Decide(snapshot), DirectorActionKind::Buy).empty());

	/* A dividend and fading bad news that together promise 4 % a year are: the best of the rivals. */
	snapshot.rivals[0].dividend_yield = BasisPoints{300};
	snapshot.rivals[0].outlook = BasisPoints{100};
	snapshot.rivals[1].dividend_yield = BasisPoints{280};
	std::vector<DirectorAction> buys = Find(Decide(snapshot), DirectorActionKind::Buy);
	REQUIRE(buys.size() == 1);
	CHECK(buys[0].reason == DirectorReason::BuyOutlook);
	CHECK(buys[0].other == RIVAL);
	CHECK(buys[0].amount == 1'000);
	CHECK(buys[0].detail == BasisPoints{400});
	CHECK(Decide(snapshot).memory.months_held[RIVAL] == 0);

	/* Not into a falling market: the sentiment fell this month, the director waits for it to settle. */
	snapshot.rivals[0].sentiment_change = BasisPoints{-150};
	buys = Find(Decide(snapshot), DirectorActionKind::Buy);
	REQUIRE(buys.size() == 1);
	CHECK(buys[0].other == OTHER);
	snapshot.rivals[0].sentiment_change = BasisPoints{0};

	/* No more than the stake cap (15 % of 20'000), and no more than its budget: a share of the spare cash. */
	snapshot.rivals[0].held = ShareCount{2'500};
	snapshot.memory.months_held[RIVAL] = 1;
	buys = Find(Decide(snapshot), DirectorActionKind::Buy);
	REQUIRE(buys.size() == 1);
	CHECK(buys[0].amount == 500);
	snapshot.rivals[0].held = ShareCount{0};
	snapshot.own.cash = 600'000;
	buys = Find(Decide(snapshot), DirectorActionKind::Buy);
	REQUIRE(buys.size() == 1);
	CHECK(-buys[0].cash <= ApplyBasisPoints(Money{200'000}, GetDirectorProfile(DirectorPersonality::Opportunist).invest_share, Rounding::Down));

	/* A conservative buys only dividend payers, and stays below the disclosure threshold. */
	snapshot = MakeSnapshot(DirectorPersonality::Conservative);
	snapshot.rivals = {MakeRival(RIVAL)};
	snapshot.rivals[0].dividend_yield = BasisPoints{100};
	snapshot.rivals[0].outlook = BasisPoints{300};
	CHECK(Find(Decide(snapshot), DirectorActionKind::Buy).empty());
	snapshot.rivals[0].dividend_yield = BasisPoints{300};
	snapshot.rivals[0].outlook = BasisPoints{0};
	buys = Find(Decide(snapshot), DirectorActionKind::Buy);
	REQUIRE(buys.size() == 1);
	CHECK(buys[0].amount == 998);
	CHECK(GetStakeLevel(ShareCount{buys[0].amount}, snapshot.rivals[0].total_shares) == StakeLevel::None);
}

TEST_CASE("Finance director - holdings are held for a year and sold only well past the buying threshold", "[corporate]")
{
	DirectorSnapshot snapshot = MakeSnapshot(DirectorPersonality::Opportunist);
	snapshot.rivals = {MakeRival(RIVAL)};
	DirectorRival &rival = snapshot.rivals[0];
	rival.held = ShareCount{1'200};
	rival.sell_max = 1'000;
	rival.buy_max = 0;

	/* Bought three months ago and now 10 % above fair value: held, the minimum holding period is not over. */
	rival.price = SharePrice{110 * POUND};
	snapshot.memory.months_held[RIVAL] = 3;
	DirectorDecision decision = Decide(snapshot);
	CHECK(Find(decision, DirectorActionKind::Sell).empty());
	CHECK(decision.memory.months_held[RIVAL] == 4);
	/* A year after the purchase it sells what has become dear (the opportunist at 8 % above, the conservative only at 15 %). */
	snapshot.memory.months_held[RIVAL] = DIRECTOR_MIN_HOLDING_MONTHS;
	std::vector<DirectorAction> sells = Find(Decide(snapshot), DirectorActionKind::Sell);
	REQUIRE(sells.size() == 1);
	CHECK(sells[0].reason == DirectorReason::SellOvervalued);
	CHECK(sells[0].amount == 1'000);
	snapshot.personality = DirectorPersonality::Conservative;
	CHECK(Find(Decide(snapshot), DirectorActionKind::Sell).empty());
	/* A conservative leaves a company that stopped paying. */
	rival.dividend_yield = BASIS_POINTS_NONE;
	sells = Find(Decide(snapshot), DirectorActionKind::Sell);
	REQUIRE(sells.size() == 1);
	CHECK(sells[0].reason == DirectorReason::SellWeakIssuer);

	/* Hysteresis: bought at an expected 3 % a year, it is kept at 0 % and at -1.5 %, and sold only below -2 %. */
	snapshot = MakeSnapshot(DirectorPersonality::Opportunist);
	snapshot.rivals = {MakeRival(RIVAL)};
	snapshot.rivals[0].held = ShareCount{1'200};
	snapshot.rivals[0].sell_max = 1'000;
	snapshot.rivals[0].buy_max = 0;
	snapshot.memory.months_held[RIVAL] = UINT8_MAX;
	for (const int32_t expected : {300, 0, -150}) {
		snapshot.rivals[0].dividend_yield = BASIS_POINTS_NONE;
		snapshot.rivals[0].outlook = BasisPoints{expected};
		CHECK(Find(Decide(snapshot), DirectorActionKind::Sell).empty());
	}
	snapshot.rivals[0].outlook = BasisPoints{-250};
	sells = Find(Decide(snapshot), DirectorActionKind::Sell);
	REQUIRE(sells.size() == 1);
	CHECK(sells[0].reason == DirectorReason::SellOutlook);

	/* A business that needs cash sells investments to cover the shortfall, holding period or not, and buys nothing. */
	snapshot = MakeSnapshot(DirectorPersonality::Raider);
	snapshot.own.cash = 300'000;
	snapshot.rivals = {MakeRival(RIVAL), MakeRival(OTHER)};
	snapshot.rivals[0].held = ShareCount{5'000};
	snapshot.rivals[0].sell_max = 2'000;
	snapshot.memory.months_held[RIVAL] = 0;
	snapshot.rivals[1].dividend_yield = BasisPoints{800};
	decision = Decide(snapshot);
	sells = Find(decision, DirectorActionKind::Sell);
	REQUIRE(sells.size() == 1);
	CHECK(sells[0].reason == DirectorReason::SellForCash);
	/* Just enough for the £100k shortfall, at the exchange's terms. */
	const TestExchange exchange(snapshot);
	CHECK(sells[0].cash >= AssessDirectorFinances(snapshot.own).shortfall);
	CHECK(exchange.QuoteTrade(StockTradeAction::Sell, RIVAL, ShareCount{sells[0].amount - 1}).cash < AssessDirectorFinances(snapshot.own).shortfall);
	CHECK(Find(decision, DirectorActionKind::Buy).empty());
}

TEST_CASE("Finance director - every price comes from the exchange", "[corporate]")
{
	/* An exchange that charges twice the price: the director buys half as many shares with the same budget, and its
	 * estimate of the cost is the exchange's quote. */
	DirectorSnapshot snapshot = MakeSnapshot(DirectorPersonality::Opportunist);
	snapshot.own.cash = 600'000;
	snapshot.rivals = {MakeRival(RIVAL)};
	snapshot.rivals[0].buy_max = 20'000;
	snapshot.rivals[0].public_float = ShareCount{12'000};
	const TestExchange normal(snapshot);
	const TestExchange dear(snapshot, BasisPoints{2 * BASIS_POINTS_PER_UNIT});
	const std::vector<DirectorAction> cheap_buys = Find(DecideDirectorActions(snapshot, normal), DirectorActionKind::Buy);
	const std::vector<DirectorAction> dear_buys = Find(DecideDirectorActions(snapshot, dear), DirectorActionKind::Buy);
	REQUIRE(cheap_buys.size() == 1);
	REQUIRE(dear_buys.size() == 1);
	CHECK(dear_buys[0].amount < cheap_buys[0].amount);
	CHECK(dear_buys[0].cash == dear.QuoteTrade(StockTradeAction::Buy, RIVAL, ShareCount{dear_buys[0].amount}).cash);
	CHECK(cheap_buys[0].cash == normal.QuoteTrade(StockTradeAction::Buy, RIVAL, ShareCount{cheap_buys[0].amount}).cash);
}

TEST_CASE("Finance director - raids build control of vulnerable rivals and merge them", "[corporate]")
{
	DirectorSnapshot snapshot = MakeSnapshot(DirectorPersonality::Raider);
	snapshot.rivals = {MakeRival(RIVAL)};

	/* The rival's founder holds 40 %: the float can give control. The raider buys the monthly volume. */
	DirectorDecision decision = Decide(snapshot);
	std::vector<DirectorAction> buys = Find(decision, DirectorActionKind::Buy);
	REQUIRE(buys.size() == 1);
	CHECK(buys[0].reason == DirectorReason::BuyTowardsControl);
	CHECK(buys[0].amount == 1'000);
	CHECK(decision.memory.raid_target == RIVAL);

	/* It keeps buying while it remembers the target, up to the raid stake of 51 %. */
	snapshot.memory = decision.memory;
	snapshot.rivals[0].held = ShareCount{9'800};
	snapshot.rivals[0].public_float = ShareCount{2'200};
	buys = Find(Decide(snapshot), DirectorActionKind::Buy);
	REQUIRE(buys.size() == 1);
	CHECK(buys[0].amount == 10'200 - 9'800);

	/* With control and the cash for the buy-out and the debts, it merges; the review ends there. */
	snapshot.rivals[0].held = ShareCount{10'200};
	snapshot.rivals[0].public_float = ShareCount{1'800};
	snapshot.rivals[0].merger_allowed = true;
	snapshot.rivals[0].merger_cost = 1'200'000;
	snapshot.rivals[0].loan = 300'000;
	decision = Decide(snapshot);
	REQUIRE_FALSE(decision.actions.empty());
	CHECK(decision.actions.back().kind == DirectorActionKind::Merge);
	CHECK(decision.actions.back().other == RIVAL);
	CHECK(decision.actions.back().cash == -500'000);
	CHECK(decision.memory.raid_target == CompanyID::Invalid());

	/* Not when the buy-out and the debts would eat into the reserve: 6M + 0.3M - 1M is more than the spare 4.6M. */
	snapshot.rivals[0].merger_cost = 6'000'000;
	CHECK(Find(Decide(snapshot), DirectorActionKind::Merge).empty());

	/* A founder holding half cannot be taken over yet, but close to the line he is worth a toehold of 25 %, which then waits. */
	snapshot = MakeSnapshot(DirectorPersonality::Raider);
	snapshot.rivals = {MakeRival(RIVAL)};
	snapshot.rivals[0].founder_shares = ShareCount{10'000};
	snapshot.rivals[0].public_float = ShareCount{10'000};
	decision = Decide(snapshot);
	buys = Find(decision, DirectorActionKind::Buy);
	REQUIRE(buys.size() == 1);
	CHECK(buys[0].reason == DirectorReason::BuyToehold);
	CHECK(buys[0].amount == 1'000);
	snapshot.memory = decision.memory;
	snapshot.rivals[0].held = ShareCount{5'000};
	snapshot.rivals[0].public_float = ShareCount{5'000};
	CHECK(Find(Decide(snapshot), DirectorActionKind::Buy).empty());
	CHECK(Decide(snapshot).memory.raid_target == RIVAL);
	/* The founder dilutes below half: the raid goes on towards control. */
	snapshot.rivals[0].total_shares = ShareCount{24'000};
	snapshot.rivals[0].public_float = ShareCount{9'000};
	buys = Find(Decide(snapshot), DirectorActionKind::Buy);
	REQUIRE(buys.size() == 1);
	CHECK(buys[0].reason == DirectorReason::BuyTowardsControl);
	/* A founder with 60 % is not worth a raid, nor a founder of 45 % next to another company's 20 %: no float could ever give control. */
	snapshot = MakeSnapshot(DirectorPersonality::Raider);
	snapshot.rivals = {MakeRival(RIVAL)};
	snapshot.rivals[0].founder_shares = ShareCount{12'000};
	snapshot.rivals[0].public_float = ShareCount{8'000};
	CHECK(Find(Decide(snapshot), DirectorActionKind::Buy).empty());
	snapshot.rivals[0].founder_shares = ShareCount{9'000};
	snapshot.rivals[0].public_float = ShareCount{7'000};
	CHECK(Decide(snapshot).memory.raid_target == CompanyID::Invalid());
	snapshot.memory.raid_target = RIVAL;
	CHECK(Decide(snapshot).memory.raid_target == CompanyID::Invalid());

	/* Nor of a company too big to take over: the raid budget does not even buy a toehold. */
	snapshot.memory = {};
	snapshot.rivals[0] = MakeRival(RIVAL);
	snapshot.rivals[0].price = SharePrice{1'000 * POUND};
	snapshot.rivals[0].fair_value = SharePrice{1'000 * POUND};
	snapshot.rivals[0].toehold_cost = EstimateToeholdCost(snapshot.rivals[0]);
	for (const DirectorAction &action : Decide(snapshot).actions) CHECK(action.reason != DirectorReason::BuyTowardsControl);

	/* Human companies are targets at the normal setting. */
	snapshot.rivals[0] = MakeRival(RIVAL);
	snapshot.rivals[0].human = true;
	CHECK(Decide(snapshot).memory.raid_target == RIVAL);

	/* Passive directors never raid, not even with control. */
	snapshot.aggression = DirectorAggression::Passive;
	snapshot.rivals[0].held = ShareCount{10'200};
	snapshot.rivals[0].merger_allowed = true;
	snapshot.rivals[0].merger_cost = 1'000'000;
	decision = Decide(snapshot);
	CHECK(Find(decision, DirectorActionKind::Merge).empty());
	for (const DirectorAction &action : decision.actions) CHECK(action.reason != DirectorReason::BuyTowardsControl);
	CHECK(decision.memory.raid_target == CompanyID::Invalid());

	/* Conservatives never raid; opportunists raid only bargains, and only when directors are aggressive. */
	snapshot = MakeSnapshot(DirectorPersonality::Conservative);
	snapshot.aggression = DirectorAggression::Aggressive;
	snapshot.rivals = {MakeRival(RIVAL)};
	CHECK(Decide(snapshot).memory.raid_target == CompanyID::Invalid());
	snapshot.personality = DirectorPersonality::Opportunist;
	CHECK(Decide(snapshot).memory.raid_target == CompanyID::Invalid());
	snapshot.rivals[0].price = SharePrice{85 * POUND};
	CHECK(Decide(snapshot).memory.raid_target == RIVAL);
	snapshot.aggression = DirectorAggression::Normal;
	CHECK(Decide(snapshot).memory.raid_target == CompanyID::Invalid());
}

TEST_CASE("Finance director - defence in proportion to the threat and the personality", "[corporate]")
{
	/* The founder holds 45 % (10'000 of 22'222); the public holds the rest but a rival's stake. */
	DirectorSnapshot snapshot = MakeSnapshot(DirectorPersonality::Conservative);
	snapshot.own.total_shares = ShareCount{22'222};
	snapshot.own.public_float = ShareCount{9'222};
	snapshot.own.held_by[RIVAL.base()] = ShareCount{3'000};
	snapshot.own.fortune = 1'000'000;
	snapshot.own.injection_range = {500, 1'000'000};
	snapshot.own.buyback_range = {1, 1'111};

	/* 13.5 % that could become control: a contest. The conservative injects its fortune, buys back and raises its dividend. */
	snapshot.own.dividend_per_share = SharePrice{4 * POUND};
	CHECK(AssessDirectorThreat(snapshot.own).level == DirectorThreat::Contested);
	DirectorDecision decision = Decide(snapshot);
	REQUIRE(decision.actions.size() == 3);
	CHECK(decision.actions[0].kind == DirectorActionKind::InjectFortune);
	CHECK(decision.actions[0].reason == DirectorReason::InjectDefence);
	CHECK(decision.actions[0].amount == 1'000'000);
	CHECK(decision.actions[1].kind == DirectorActionKind::Buyback);
	CHECK(decision.actions[1].reason == DirectorReason::BuybackDefence);
	CHECK(decision.actions[2].kind == DirectorActionKind::SetDividend);
	CHECK(decision.actions[2].reason == DirectorReason::DividendDefence);
	CHECK(decision.actions[2].amount == 5 * POUND);
	CHECK(decision.memory.months_since_defence == 0);
	/* The dividend goes up once a year at most. */
	snapshot.memory = decision.memory;
	CHECK(Find(Decide(snapshot), DirectorActionKind::SetDividend).empty());
	snapshot.memory = {};
	snapshot.own.dividend_per_share = SharePrice{0};

	/* The opportunist lets a contest run, and answers a serious threat. */
	snapshot.personality = DirectorPersonality::Opportunist;
	CHECK(Find(Decide(snapshot), DirectorActionKind::Buyback).empty());
	snapshot.own.held_by[RIVAL.base()] = ShareCount{6'000};
	snapshot.own.public_float = ShareCount{6'222};
	CHECK(AssessDirectorThreat(snapshot.own).level == DirectorThreat::Serious);
	CHECK(Find(Decide(snapshot), DirectorActionKind::Buyback).size() == 1);

	/* A holder that has control already: a buyback would only raise its stake, the fortune is the defence. */
	snapshot.own.held_by[RIVAL.base()] = ShareCount{12'000};
	snapshot.own.public_float = ShareCount{222};
	snapshot.own.fortune = 150'000;
	snapshot.own.injection_range = {500, 150'000};
	CHECK(AssessDirectorThreat(snapshot.own).level == DirectorThreat::Critical);
	decision = Decide(snapshot);
	CHECK(Find(decision, DirectorActionKind::Buyback).empty());
	CHECK(Find(decision, DirectorActionKind::InjectFortune).size() == 1);
	/* A fortune that buys less than 1 % of the shares is saved up instead of trickling in. */
	snapshot.own.fortune = 50'000;
	snapshot.own.injection_range = {500, 50'000};
	CHECK(Find(Decide(snapshot), DirectorActionKind::InjectFortune).empty());
	/* A fortune large enough to break the control first makes the buyback worth it again: the conservative's
	 * £2M buy 4000 founder shares, the holder is down to 46 %, the founder at 53 % short of the 60 % aimed at. */
	snapshot.personality = DirectorPersonality::Conservative;
	snapshot.own.fortune = 2'000'000;
	snapshot.own.injection_range = {500, 2'000'000};
	decision = Decide(snapshot);
	REQUIRE(decision.actions.size() >= 2);
	CHECK(decision.actions[0].kind == DirectorActionKind::InjectFortune);
	CHECK(decision.actions[1].kind == DirectorActionKind::Buyback);

	/* A disclosed stake in a company whose founder keeps 60 % can never win: the conservative only watches it. */
	snapshot = MakeSnapshot(DirectorPersonality::Conservative);
	snapshot.own.dividend_per_share = SharePrice{4 * POUND};
	snapshot.own.held_by[RIVAL.base()] = ShareCount{1'000};
	snapshot.own.public_float = ShareCount{5'666};
	CHECK(AssessDirectorThreat(snapshot.own).level == DirectorThreat::Watch);
	CHECK(Decide(snapshot).actions.empty());
	/* The raider answers it with a buyback, once its founder is below its target. */
	snapshot = MakeSnapshot(DirectorPersonality::Raider);
	snapshot.own.founder_shares = ShareCount{9'000};
	snapshot.own.public_float = ShareCount{6'666};
	snapshot.own.held_by[RIVAL.base()] = ShareCount{1'000};
	CHECK(Find(Decide(snapshot), DirectorActionKind::Buyback).size() == 1);
}

TEST_CASE("Finance director - every decision stays within the spare cash and the exchange's limits, and is deterministic", "[corporate]")
{
	/* A deterministic generator: a 64 bit LCG returning its upper half. */
	uint64_t state = 20261129;
	auto next = [&state]() {
		state = state * 6364136223846793005ULL + 1442695040888963407ULL;
		return static_cast<uint32_t>(state >> 32);
	};
	auto pick = [&next](int64_t lo, int64_t hi) { return lo + static_cast<int64_t>(ScaleRandomNumber(next(), static_cast<uint32_t>(hi - lo + 1))); };

	for (int round = 0; round < 3'000; round++) {
		DirectorSnapshot snapshot;
		snapshot.personality = static_cast<DirectorPersonality>(round % DIRECTOR_PERSONALITY_COUNT);
		snapshot.aggression = static_cast<DirectorAggression>((round / DIRECTOR_PERSONALITY_COUNT) % DIRECTOR_AGGRESSION_COUNT);
		snapshot.board_meeting = next() % 2 == 0;
		snapshot.phase = static_cast<ClimatePhase>(pick(0, CLIMATE_PHASE_COUNT - 1));
		snapshot.market_multiple = BasisPoints{static_cast<int32_t>(pick(50'000, 180'000))};
		snapshot.random = next();
		snapshot.memory.months_eligible = static_cast<uint8_t>(pick(0, 40));
		snapshot.memory.months_since_dividend_cut = static_cast<uint8_t>(pick(0, 30));
		snapshot.memory.months_since_defence = static_cast<uint8_t>(pick(0, 30));

		DirectorOwnCompany &own = snapshot.own;
		own.id = SELF;
		own.max_loan = pick(100'000, 1'000'000);
		own.loan = pick(0, static_cast<int64_t>(own.max_loan));
		own.cash = pick(-200'000, 20'000'000);
		own.quarterly_costs = pick(0, 2'000'000);
		own.quarters = static_cast<uint8_t>(pick(0, 20));
		own.annual_earnings = pick(-1'000'000, 5'000'000);
		own.listed = next() % 3 != 0;
		own.fair_value = SharePrice{pick(1, 2'000) * POUND};
		own.price = SharePrice{own.fair_value.base() / 100 * pick(60, 140)};
		own.founder_shares = ShareCount{10'000};
		own.total_shares = own.listed ? ShareCount{pick(10'500, 40'000)} : ShareCount{10'000};
		ShareCount others{0};
		if (own.listed) {
			for (CompanyID holder : {RIVAL, OTHER}) {
				own.held_by[holder.base()] = ShareCount{pick(0, (own.total_shares - own.founder_shares - others).base() / 2)};
				others += own.held_by[holder.base()];
			}
		}
		own.public_float = own.total_shares - own.founder_shares - others;
		own.dividend_per_share = SharePrice{next() % 2 == 0 ? 0 : pick(1, 2'000) * POUND / 100};
		own.fortune = next() % 2 == 0 ? Money{0} : Money{pick(1, 5'000'000)};
		own.retained_earnings = pick(-1'000'000, 10'000'000);
		own.dividend_range = {0, GetLargestDividendCovered(own.retained_earnings, own.total_shares).base()};
		if (own.listed) {
			own.sentiment = BasisPoints{static_cast<int32_t>(pick(-2'500, 2'500))};
			own.price = GetSettledPrice(own.fair_value, own.sentiment);
			own.issue_range = next() % 3 == 0 ? StockRange{} : StockRange{1, pick(1, own.total_shares.base() / 5)};
			own.buyback_range = next() % 3 == 0 ? StockRange{} : StockRange{1, pick(1, std::max<int64_t>(own.public_float.base(), 1))};
			const int64_t one_share = static_cast<int64_t>(GetSharesValue(ShareCount{1}, std::max(own.price, own.fair_value), Rounding::Up));
			if (own.fortune >= Money{one_share}) own.injection_range = {one_share, static_cast<int64_t>(own.fortune)};
		} else if (next() % 2 == 0) {
			own.ipo_range = {GetMinIpoShares(own.total_shares).base(), GetMaxIpoShares(own.total_shares).base()};
		}

		for (CompanyID id : {RIVAL, OTHER}) {
			DirectorRival rival;
			rival.id = id;
			rival.human = next() % 4 == 0;
			rival.listed = next() % 4 != 0;
			rival.fair_value = SharePrice{pick(1, 2'000) * POUND};
			rival.price = SharePrice{rival.fair_value.base() / 100 * pick(60, 140)};
			rival.total_shares = ShareCount{rival.listed ? pick(10'500, 40'000) : 10'000};
			rival.founder_shares = ShareCount{rival.listed ? pick(3'000, 10'000) : 10'000};
			rival.held = rival.listed ? ShareCount{pick(0, (rival.total_shares - rival.founder_shares).base())} : ShareCount{0};
			rival.public_float = rival.total_shares - rival.founder_shares - rival.held;
			rival.annual_earnings = pick(-500'000, 3'000'000);
			rival.dividend_yield = BasisPoints{static_cast<int32_t>(pick(0, 800))};
			rival.sentiment = BasisPoints{static_cast<int32_t>(pick(-2'500, 2'500))};
			rival.sentiment_change = BasisPoints{static_cast<int32_t>(pick(-300, 300))};
			rival.outlook = BasisPoints{static_cast<int32_t>(pick(-400, 400))};
			snapshot.memory.months_held[id] = static_cast<uint8_t>(pick(0, 30));
			rival.cash = pick(-100'000, 5'000'000);
			rival.loan = pick(0, 1'000'000);
			if (rival.listed) {
				rival.buy_max = pick(0, rival.public_float.base());
				rival.sell_max = pick(0, rival.held.base());
				const ShareCount toehold = GetSharesForStake(rival.total_shares, DIRECTOR_TOEHOLD_STAKE) - rival.held;
				if (toehold > 0) rival.toehold_cost = GetSharesValue(toehold, rival.price, Rounding::Up);
				if (HasMergerControl(rival.held, rival.total_shares)) {
					rival.merger_allowed = next() % 2 == 0;
					rival.merger_cost = pick(0, 20'000'000);
				}
			}
			snapshot.rivals.push_back(rival);
		}

		INFO("round " << round);
		const DirectorDecision decision = Decide(snapshot);

		/* The same snapshot always gives the same decision. */
		const DirectorDecision again = DecideDirectorActions(snapshot, TestExchange(snapshot));
		CHECK(again.memory == decision.memory);
		REQUIRE(again.actions.size() == decision.actions.size());
		for (size_t i = 0; i < decision.actions.size(); i++) {
			CHECK(again.actions[i].kind == decision.actions[i].kind);
			CHECK(again.actions[i].reason == decision.actions[i].reason);
			CHECK(again.actions[i].other == decision.actions[i].other);
			CHECK(again.actions[i].amount == decision.actions[i].amount);
		}

		/* Who raids: never a passive director, never a conservative, an opportunist only when aggressive. */
		const bool may_raid = snapshot.aggression != DirectorAggression::Passive && (snapshot.personality == DirectorPersonality::Raider ||
				(snapshot.personality == DirectorPersonality::Opportunist && snapshot.aggression == DirectorAggression::Aggressive));
		if (!may_raid) {
			CHECK(decision.memory.raid_target == CompanyID::Invalid());
			for (const DirectorAction &action : decision.actions) {
				CHECK(action.kind != DirectorActionKind::Merge);
				CHECK(action.reason != DirectorReason::BuyTowardsControl);
				CHECK(action.reason != DirectorReason::BuyToehold);
			}
		}
		/* Only raiders buy toeholds. */
		if (snapshot.personality != DirectorPersonality::Raider) {
			for (const DirectorAction &action : decision.actions) CHECK(action.reason != DirectorReason::BuyToehold);
		}
		/* No investment is sold within its holding period unless the business needs cash; none is bought on a promise below the profile's threshold. */
		for (const DirectorAction &action : decision.actions) {
			if (action.kind == DirectorActionKind::Sell && action.reason != DirectorReason::SellForCash) CHECK(snapshot.memory.months_held[action.other] + 1 >= DIRECTOR_MIN_HOLDING_MONTHS);
			if (action.reason == DirectorReason::BuyOutlook) CHECK(action.detail >= GetDirectorProfile(snapshot.personality).buy_return);
		}
	}
}

TEST_CASE("Finance director - the log line says what and why", "[corporate]")
{
	DirectorSnapshot snapshot = MakeSnapshot(DirectorPersonality::Opportunist);
	snapshot.rivals = {MakeRival(RIVAL)};
	snapshot.rivals[0].price = SharePrice{80 * POUND};
	snapshot.rivals[0].outlook = BasisPoints{10};
	const std::vector<DirectorAction> buys = Find(Decide(snapshot), DirectorActionKind::Buy);
	REQUIRE(buys.size() == 1);
	CHECK(DescribeDirectorAction(buys[0], snapshot) == "buys 1000 of company 1 at 80.00 - outlook and dividend 3.1% a year, spare cash 4.6M");

	CHECK(FormatLogMoney(8'500) == "8500");
	CHECK(FormatLogMoney(120'400) == "120k");
	CHECK(FormatLogMoney(-1'250'000) == "-1.3M");
	CHECK(FormatLogPrice(SharePrice{212'500'000}) == "212.50");
	CHECK(FormatLogPrice(SharePrice{2'500}) == "0.0025");
	CHECK(FormatLogPercent(BasisPoints{3'100}) == "31%");
	CHECK(FormatLogPercent(BasisPoints{-450}) == "-4.5%");
	CHECK(FormatLogMultiple(BasisPoints{134'000}) == "13.4x");
	CHECK(ParseDecimal("12.5", 2) == 1'250);
	CHECK(ParseDecimal("12,05", 2) == 1'205);
	CHECK(ParseDecimal(".25", 6) == 250'000);
	CHECK(ParseDecimal("7", 2) == 700);
	CHECK_FALSE(ParseDecimal("1.234", 2).has_value());
	CHECK_FALSE(ParseDecimal("-1", 2).has_value());
	CHECK_FALSE(ParseDecimal(".", 2).has_value());
}

/**
 * Found an AI company with three years of accounts.
 * @param cash Its cash.
 * @param quarterly_profit Its profit per quarter.
 * @return The company.
 */
static Company *FoundAiCompany(Money cash, Money quarterly_profit)
{
	Company *c = new Company(STR_SV_UNNAMED, true);
	c->money = cash;
	c->num_valid_stat_ent = 12;
	for (CompanyEconomyEntry &quarter : c->old_economy) {
		quarter.income = quarterly_profit * 2;
		quarter.expenses = -quarterly_profit;
	}
	CorporateOnCompanyCreated(c->index);
	return c;
}

TEST_CASE("Finance director - the shell lists an AI company through the command, and derives personalities after a load", "[corporate]")
{
	CorporateOnInitializeGame();
	const CorporateSettings settings_backup = _settings_game.corporate;
	const TimerGameEconomy::Month month_backup = TimerGameEconomy::month;
	_settings_game.corporate = {};
	_settings_game.corporate.enabled = true;
	_settings_game.corporate.stock_exchange = true;
	_settings_game.corporate.ai_finance_aggression = to_underlying(DirectorAggression::Normal);

	/* With assertions on, a pool must be asked before every allocation. */
	REQUIRE(Company::CanAllocateItem());
	Company *ai = FoundAiCompany(2'000'000, 100'000);
	const CompanyID ai_id = ai->index;
	REQUIRE(GetFinanceDirectorPersonality(ai->index).has_value());
	_director_states.Get(ai->index).personality = DirectorPersonality::Raider;
	/* The board meets this month. */
	TimerGameEconomy::month = static_cast<TimerGameEconomy::Month>((DIRECTOR_BOARD_INTERVAL_MONTHS - ai->index.base() % DIRECTOR_BOARD_INTERVAL_MONTHS) % DIRECTOR_BOARD_INTERVAL_MONTHS);

	/* Switched off, the director does nothing. */
	_finance_director_subsystem.economy_month();
	CHECK_FALSE(GetStockQuote(ai->index).listed);

	/* On, the raider lists at once, through the exchange's command and the ledger. */
	_settings_game.corporate.finance_director = true;
	const Money cash = ai->money;
	_finance_director_subsystem.economy_month();
	CHECK(GetStockQuote(ai->index).listed);
	CHECK(GetStockShareholders(ai->index).public_float == ShareCount{6'666});
	CHECK(ai->money > cash);
	CHECK(GetCompanyLedger(ai->index).years[0].amounts[to_underlying(LedgerCategory::ShareIssue)] > 0);

	/* A savegame without director data: the personality is derived from the saved founder's name. */
	_director_states.ResetAll();
	_finance_director_subsystem.after_load();
	REQUIRE(GetFinanceDirectorPersonality(ai->index).has_value());
	CHECK(*GetFinanceDirectorPersonality(ai->index) == DeriveDirectorPersonality(ai->president_name_2 ^ ai->index.base()));

	delete ai;
	CHECK_FALSE(GetFinanceDirectorPersonality(ai_id).has_value());
	TimerGameEconomy::month = month_backup;
	_settings_game.corporate = settings_backup;
	CorporateOnInitializeGame();
}
