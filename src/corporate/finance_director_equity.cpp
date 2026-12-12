/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file finance_director_equity.cpp The director's rules on the company's own shares: liquidity (the
 * dividend the cash and the profits cover, investments sold for cash), defence against a threatening
 * stake or tender offer, and the board meeting (listing, follow-on issue, dividend policy).
 */

#include "../stdafx.h"
#include "finance_director_review.h"
#include "stock_calc.h"

#include "../safeguards.h"

/* Dividends. */

/**
 * Get the largest dividend the exchange accepts now: what the retained earnings pay for one quarter.
 * @param r The review.
 * @return The dividend per share.
 */
static SharePrice GetDividendLimit(const DirectorReview &r)
{
	return r.own.dividend_range.IsEmpty() ? SharePrice{0} : SharePrice{r.own.dividend_range.max};
}

/**
 * Get the largest dividend the retained earnings pay for #DIRECTOR_DIVIDEND_COVER_QUARTERS: a director
 * starts or raises a dividend only as far as the profits already earned keep it going for a year.
 * @param r The review.
 * @return The dividend per share; zero without retained earnings.
 */
static SharePrice GetDividendCoveredForAYear(const DirectorReview &r)
{
	if (r.own.total_shares <= 0) return SharePrice{0};
	const Money per_quarter = MulDivSaturating(static_cast<int64_t>(std::max<Money>(r.own.retained_earnings, 0)), 1, DIRECTOR_DIVIDEND_COVER_QUARTERS, Rounding::Down);
	return std::min(GetLargestDividendCovered(per_quarter, r.own.total_shares), GetDividendLimit(r));
}

/**
 * Get the dividend the policy aims at: the profile's share of the trailing earnings, but one quarter's
 * payout at most #DIRECTOR_DIVIDEND_SPARE_SHARE of the spare cash, and no more than the retained earnings
 * keep going for a year.
 * @param r The review.
 * @return The dividend per share, in whole pennies; zero without earnings, spare cash or retained earnings.
 */
static SharePrice GetTargetDividend(const DirectorReview &r)
{
	if (r.own.total_shares <= 0) return SharePrice{0};
	const Money annual = ApplyBasisPoints(std::max<Money>(r.own.annual_earnings, 0), r.profile.payout_ratio, Rounding::Down);
	const Money from_earnings = MulDivSaturating(static_cast<int64_t>(annual), 1, STOCK_QUARTERS_PER_YEAR, Rounding::Down);
	const Money from_cash = ApplyBasisPoints(std::max<Money>(r.finances.spare, 0), DIRECTOR_DIVIDEND_SPARE_SHARE, Rounding::Down);
	const SharePrice from_money = GetPricePerShare(std::min(from_earnings, from_cash), r.own.total_shares, Rounding::Down);
	return RoundDirectorDividend(std::min(from_money, GetDividendCoveredForAYear(r)));
}

/**
 * Check whether the company can pay a higher dividend: the business must be comfortably in cash
 * (#DIRECTOR_DIVIDEND_COMFORT_RESERVES), the payout must stay within the policy's share of the spare
 * cash, the retained earnings must keep it going for a year, and the increase must fit the budget.
 * @param r The review.
 * @param raised The higher dividend.
 * @return True when affordable.
 */
static bool IsDividendAffordable(const DirectorReview &r, SharePrice raised)
{
	const Money comfort{MulDivSaturating(static_cast<int64_t>(r.finances.reserve), DIRECTOR_DIVIDEND_COMFORT_RESERVES, 1, Rounding::Up)};
	if (r.finances.spare < comfort || raised > GetDividendCoveredForAYear(r)) return false;
	const Money payout = r.GetPayout(raised);
	if (payout > ApplyBasisPoints(std::max<Money>(r.finances.spare, 0), DIRECTOR_DIVIDEND_SPARE_SHARE, Rounding::Down)) return false;
	return payout - r.GetPayout(r.dividend) <= r.budget.own;
}

/**
 * Get the payout from which a dividend already paid is cut at once: the spare cash plus part of the
 * reserve, so that the cash after the payout still covers the debt and the rest of the reserve.
 * @param r The review.
 * @return The largest quarterly payout kept; negative when the cash is short of that already.
 */
static Money GetLargestKeptPayout(const DirectorReview &r)
{
	return r.finances.spare + ApplyBasisPoints(r.finances.reserve, DIRECTOR_DIVIDEND_CUT_RESERVE_SHARE, Rounding::Down);
}

/**
 * Liquidity. A dividend whose quarterly payout would eat deep into the reserve
 * (#DIRECTOR_DIVIDEND_CUT_RESERVE_SHARE) would be paid out of the money the business needs, or missed,
 * which hurts more than a cut; a dividend the retained earnings no longer cover (after losses) or the
 * exchange refuses (the company is in arrears, see the dividend range) would be missed for certain:
 * either is cut to what the cash and the profits afford. A business that needs cash gets it from the
 * investments (never from a raid stake), whatever their holding period, as far as the distress module
 * has not raised it already. Then the next dividend is committed out of the budget.
 * @param r The review.
 */
void ReviewLiquidity(DirectorReview &r)
{
	if (r.dividend > 0 && r.dividend > GetDividendLimit(r)) {
		r.SetDividend(RoundDirectorDividend(std::min(GetTargetDividend(r), GetDividendLimit(r))), DirectorReason::DividendCutProfits, CompanyID::Invalid(), BASIS_POINTS_NONE);
	} else if (r.dividend > 0 && r.GetPayout(r.dividend) > GetLargestKeptPayout(r)) {
		const SharePrice affordable = GetTargetDividend(r);
		if (affordable < r.dividend) r.SetDividend(affordable, DirectorReason::DividendCutCashTight, CompanyID::Invalid(), BASIS_POINTS_NONE);
	}
	/* A dividend kept may take a little of the reserve: the budget is negative then, and nothing is spent. */
	r.budget.own -= r.GetPayout(r.dividend);
	r.dividend_reserved = true;

	if (!r.finances.needs_cash) return;
	const Money raised = r.budget.liquid - r.finances.liquid;
	const Money missing = r.finances.shortfall - std::max<Money>(raised, 0);
	if (missing > 0) r.RaiseCashFromHoldings(missing, DirectorReason::SellForCash, false);
}

/* Defence. */

/**
 * The founder pays fortune into the company for new founder shares, until the founder's stake reaches
 * the profile's defence target or the fortune runs out. A fortune too small for
 * #DIRECTOR_MIN_INJECTION_STAKE is saved up for later. The exchange prices the new shares.
 * @param r The review.
 * @param threat The threat answered.
 */
static void InjectFortune(DirectorReview &r, const DirectorThreatAssessment &threat)
{
	const StockRange &range = r.own.injection_range;
	const BasisPoints target = r.profile.defence_target;
	if (range.IsEmpty() || GetStakeShare(r.founder_shares, r.total_shares) >= target) return;

	/* n new founder shares lift the stake to (F + n) / (T + n), which reaches the target when n >= (target * T - F) / (1 - target). */
	const int64_t excess = r.total_shares.base() * target.base() - r.founder_shares.base() * BASIS_POINTS_PER_UNIT;
	const int64_t wanted = MulDivSaturating(excess, 1, BASIS_POINTS_PER_UNIT - target.base(), Rounding::Up);
	/* What one share costs, from the exchange's quote of the whole fortune: the price per new share does not depend on the amount. */
	const StockQuote whole = r.markets.PreviewCapital(StockCapitalAction::InjectFortune, range.max).quote;
	if (!whole.IsAllowed() || whole.price <= 0) return;
	const int64_t amount = std::clamp<int64_t>(static_cast<int64_t>(GetSharesValue(ShareCount{wanted}, whole.price, Rounding::Up)), range.min, range.max);
	const StockQuote quote = r.markets.PreviewCapital(StockCapitalAction::InjectFortune, amount).quote;
	if (!quote.IsAllowed() || quote.shares <= 0) return;
	if (quote.shares.base() < wanted && quote.shares < GetSharesForStake(r.total_shares, DIRECTOR_MIN_INJECTION_STAKE)) return;

	r.Push({DirectorActionKind::InjectFortune, DirectorReason::InjectDefence, threat.holder, amount, quote.price, quote.cash, threat.stake});
	r.founder_shares += quote.shares;
	r.total_shares += quote.shares;
	r.budget.liquid += quote.cash;
	r.injection_decided = true;
}

/**
 * Check whether an offer for the director's company pays so well over its fair value that the board lets
 * the shareholders decide instead of fighting it (#DirectorCreditProfile::tender_welcome_premium).
 * @param r The review.
 * @param offer The offer.
 * @return True for a welcome offer.
 */
static bool IsWelcomeOffer(const DirectorReview &r, const DirectorTenderOffer &offer)
{
	return offer.price >= ScaleSharePrice(offer.fair_value, BASIS_POINTS_FULL + r.credit_profile.tender_welcome_premium, Rounding::Up);
}

/**
 * Find the bidder of a tender offer for the director's company that threatens its control: an offer
 * that would leave the bidder with more than half, that the market gives a real chance, and that does not
 * pay enough to be welcome.
 * @param r The review.
 * @return The bidder of the best such offer; invalid for none.
 */
static CompanyID GetThreateningBidder(const DirectorReview &r)
{
	const DirectorTenderOffer *best = nullptr;
	for (const DirectorTenderOffer &offer : r.credit.tenders_open) {
		if (offer.target != r.own.id || offer.stake_if_filled <= DIRECTOR_TENDER_CONDITION || IsWelcomeOffer(r, offer)) continue;
		if (offer.success_chance < DIRECTOR_TENDER_DEFENCE_CHANCE) continue;
		if (best == nullptr || offer.success_chance > best->success_chance) best = &offer;
	}
	return best != nullptr ? best->bidder : CompanyID::Invalid();
}

/**
 * Check whether a holder bids for the director's company at a welcome price: the board does not fight it.
 * @param r The review.
 * @param holder The holder.
 * @return True when its best offer is welcome.
 */
static bool BidsWelcomePrice(const DirectorReview &r, CompanyID holder)
{
	for (const DirectorTenderOffer &offer : r.credit.tenders_open) {
		if (offer.target == r.own.id && offer.bidder == holder && IsWelcomeOffer(r, offer)) return true;
	}
	return false;
}

/**
 * Defence. The more dangerous the largest stake another company holds, or a tender offer for the company
 * that may give its bidder control, the more a director does; its personality decides from which threat it
 * does what. The founder pays fortune in for new founder shares and the company buys shares back from the
 * float, both lifting the founder's stake to the profile's target, or the dividend goes up, which makes the
 * rest of the stake dearer. A buyback is no defence once the holder has control: it would only raise the
 * holder's stake further. During an offer the exchange prices injections and buybacks at the price the bid
 * lifted, so a defence costs the founder's score what the threat is worth to fight.
 * @param r The review.
 */
void ReviewDefence(DirectorReview &r)
{
	const DirectorThreatAssessment threat = AssessDirectorThreat(r.own, GetThreateningBidder(r));
	if (threat.level == DirectorThreat::None || BidsWelcomePrice(r, threat.holder)) return;

	if (threat.level >= r.profile.injection_defence_from) InjectFortune(r, threat);
	if (threat.level >= r.profile.buyback_defence_from && !HasMergerControl(r.own.held_by[threat.holder.base()], r.total_shares)) {
		r.BuyBack(DirectorReason::BuybackDefence, threat.holder, threat.stake, r.profile.defence_target, r.budget.own);
	}
	/* Only a dividend that is paid already can be raised; one started in a hurry would be token and buy no record. */
	if (threat.level >= r.profile.dividend_defence_from && r.dividend > 0 && r.decision.memory.months_since_defence >= DIRECTOR_DEFENCE_DIVIDEND_INTERVAL_MONTHS) {
		const SharePrice scaled = RoundDirectorDividend(ScaleSharePrice(r.dividend, BASIS_POINTS_FULL + DIRECTOR_DEFENCE_DIVIDEND_RAISE, Rounding::Up));
		const SharePrice raised = std::max(scaled, r.dividend + DIRECTOR_DIVIDEND_STEP);
		if (IsDividendAffordable(r, raised)) {
			r.SetDividend(raised, DirectorReason::DividendDefence, threat.holder, threat.stake);
			r.decision.memory.months_since_defence = 0;
		}
	}
}

/* The board meeting. */

/**
 * Get what a listing does to the value of the founder's stake: now it counts at the private value per
 * share, after the IPO at the settled price of the listed company with the IPO's proceeds, both as the
 * exchange previews them from the same accounts (the snapshot's price comes from the last valuation,
 * which on the first day of a quarter lacks the quarter just closed). The listing removes the private
 * discount and costs the IPO discount and fee on the new shares.
 * @param r The review.
 * @param preview The exchange's preview of the IPO.
 * @return The change as a share of the stake's private value; zero without a private value.
 */
static BasisPoints GetListingGain(const DirectorReview &r, const StockOrderPreview &preview)
{
	const Money before = GetSharesValue(r.founder_shares, preview.settled_price_before, Rounding::Down);
	if (before <= 0) return BASIS_POINTS_NONE;
	const Money after = GetSharesValue(r.founder_shares, preview.settled_price_after, Rounding::Down);
	return ToBasisPoints(static_cast<int64_t>(after - before), static_cast<int64_t>(before), Rounding::Down);
}

/**
 * Listing. A listing raises capital and makes the founder's stake count at the market instead of at the
 * private value, which discounts the earnings value; in return the IPO sells new shares below fair value
 * and opens the company to raiders. Raiders list at once for the capital, and so does a company short of
 * capital. Otherwise a director lists only when the listing pays the founder (GetListingGain()), and
 * personalities differ in when: conservatives once the economy is calm, opportunists while shares are
 * dear, either after their patience.
 * @param r The review.
 */
static void ConsiderListing(DirectorReview &r)
{
	const StockRange &range = r.own.ipo_range;
	if (range.IsEmpty() || r.injection_decided) return;
	const uint8_t waited = r.decision.memory.months_eligible;

	/* n new shares are the IPO size of the post-issue total when n = T * size / (1 - size). */
	const BasisPoints size = r.profile.ipo_size;
	const int64_t wanted = MulDivSaturating(r.total_shares.base(), size.base(), BASIS_POINTS_PER_UNIT - size.base(), Rounding::Down);
	const int64_t shares = std::clamp(wanted, range.min, range.max);
	const StockOrderPreview preview = r.markets.PreviewCapital(StockCapitalAction::Ipo, shares);
	if (!preview.quote.IsAllowed()) return;
	const BasisPoints gain = GetListingGain(r, preview);

	DirectorReason reason;
	if (r.profile.listing == DirectorListingStyle::AtOnce) {
		reason = DirectorReason::ListAtOnce;
	} else if (r.finances.short_of_capital) {
		reason = DirectorReason::ListForCapital;
	} else if (gain < DIRECTOR_MIN_LISTING_GAIN) {
		return;
	} else if (r.profile.listing == DirectorListingStyle::WhenSharesAreDear && r.snapshot.market_multiple >= DIRECTOR_DEAR_LISTING_MULTIPLE) {
		reason = DirectorReason::ListWhileSharesAreDear;
	} else if (r.profile.listing == DirectorListingStyle::WhenCalm && waited >= DIRECTOR_CALM_LISTING_WAIT_MONTHS && !IsDirectorSlump(r.snapshot.phase)) {
		reason = DirectorReason::ListWhenCalm;
	} else if (waited >= r.profile.listing_patience_months) {
		reason = DirectorReason::ListAfterWaiting;
	} else {
		return;
	}

	r.Push({DirectorActionKind::Ipo, reason, CompanyID::Invalid(), shares, preview.quote.price, preview.quote.cash, gain});
	r.budget.liquid += preview.quote.cash;
	r.decision.memory.months_eligible = 0;
}

/**
 * Get how many new shares leave the founder at least a stake.
 * @param r The review.
 * @param floor The stake.
 * @return The most new shares; zero or less when the founder is below it already.
 */
static int64_t GetIssueRoom(const DirectorReview &r, BasisPoints floor)
{
	/* The founder keeps F / (T + n) >= floor while n <= F / floor - T. */
	return MulDivSaturating(r.founder_shares.base(), BASIS_POINTS_PER_UNIT, floor.base(), Rounding::Down) - r.total_shares.base();
}

/**
 * Follow-on issue. A company short of capital sells new shares, as long as the market is not cool on it:
 * an issue into a cool market is priced from the settled price, below fair value, and hands value to the
 * public. An opportunist also sells equity it does not need while shares are dear and the market is not
 * cool on it, even below half: it trusts its defences. No issue dilutes the founder below the profile's
 * control floor. The exchange prices every issue.
 * @param r The review.
 */
static void ConsiderIssue(DirectorReview &r)
{
	const StockRange &range = r.own.issue_range;
	if (range.IsEmpty() || r.injection_decided) return;
	if (r.own.sentiment.base() < -DIRECTOR_ISSUE_SENTIMENT_TOLERANCE.base()) return;

	const int64_t room = GetIssueRoom(r, r.profile.control_floor);
	const int64_t most = std::min(range.max, room);
	if (most < range.min) return;

	DirectorReason reason;
	int64_t shares;
	auto proceeds = [&](int64_t count) {
		const StockQuote quote = r.markets.PreviewCapital(StockCapitalAction::Issue, count).quote;
		return quote.IsAllowed() ? quote.cash : Money{0};
	};
	if (r.finances.short_of_capital) {
		/* Enough to bring the cash back to the loan plus the reserve, and at least a reserve's worth. */
		shares = GetDirectorSharesRaising(most, std::max(r.finances.shortfall, r.finances.reserve), proceeds);
		reason = DirectorReason::IssueForCapital;
	} else if (r.profile.issues_while_shares_are_dear && r.snapshot.market_multiple >= DIRECTOR_DEAR_ISSUE_MULTIPLE && r.own.sentiment >= 0) {
		shares = most;
		reason = DirectorReason::IssueWhileSharesAreDear;
	} else {
		return;
	}
	if (shares < range.min) return;

	const StockQuote quote = r.markets.PreviewCapital(StockCapitalAction::Issue, shares).quote;
	if (!quote.IsAllowed()) return;
	r.Push({DirectorActionKind::Issue, reason, CompanyID::Invalid(), shares, quote.price, quote.cash, r.own.sentiment});
	r.budget.liquid += quote.cash;
	r.total_shares += ShareCount{shares};
}

/**
 * Dividend policy. The target pays the profile's share of the trailing earnings, a quarter's payout at
 * most #DIRECTOR_DIVIDEND_SPARE_SHARE of the spare cash and no more than the retained earnings keep going
 * for a year. The exchange rewards a long record of a real share of the earnings and the market punishes
 * cuts, so the dividend moves only when the target is clearly different (#DIRECTOR_DIVIDEND_BAND), and it
 * stays down for a year after a cut. A director that smooths its dividend never trims it to falling
 * earnings; only the liquidity rule cuts it, when the cash or the profits run short. A new dividend starts
 * only at a yield that is no token.
 * @param r The review.
 */
static void SetDividendPolicy(DirectorReview &r)
{
	const SharePrice target = GetTargetDividend(r);
	const SharePrice current = r.dividend;
	const bool may_raise = r.decision.memory.months_since_dividend_cut >= DIRECTOR_DIVIDEND_RESTORE_MONTHS;
	if (current == 0) {
		if (target > 0 && may_raise && GetDividendYield(target, r.own.price) >= DIRECTOR_DIVIDEND_START_YIELD && IsDividendAffordable(r, target)) {
			r.SetDividend(target, DirectorReason::DividendStart, CompanyID::Invalid(), r.profile.payout_ratio);
		}
		return;
	}
	if (may_raise && target >= ScaleSharePrice(current, BASIS_POINTS_FULL + DIRECTOR_DIVIDEND_BAND, Rounding::Up) && IsDividendAffordable(r, target)) {
		r.SetDividend(target, DirectorReason::DividendRaise, CompanyID::Invalid(), r.profile.payout_ratio);
	} else if (!r.profile.smooths_dividend && target <= ScaleSharePrice(current, BASIS_POINTS_FULL - DIRECTOR_DIVIDEND_BAND, Rounding::Down)) {
		r.SetDividend(target, DirectorReason::DividendTrim, CompanyID::Invalid(), r.profile.payout_ratio);
	}
}

/**
 * The board meeting (quarterly, staggered by company): listing for an unlisted company; issue and
 * dividend policy for a listed one.
 * @param r The review.
 */
void ReviewBoardMeeting(DirectorReview &r)
{
	if (!r.snapshot.board_meeting) return;
	if (!r.own.listed) {
		ConsiderListing(r);
		return;
	}
	ConsiderIssue(r);
	if (!r.dividend_decided) SetDividendPolicy(r);
}
