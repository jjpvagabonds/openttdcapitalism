/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file insolvency_calc.cpp Pure formulas of the insolvency ladder.
 *
 * The settlement of a restructuring follows absolute priority: shareholders bear losses before
 * creditors, senior creditors are served (in cash, in the term loan, in shares) before junior ones.
 * So a company that can pay gains nothing by defaulting: what the court takes off its debt is paid in
 * shares worth as much, and only a company whose debts exceed what it is worth costs its creditors
 * (the haircut is that shortfall). The old shareholders keep a floor of the company: the founder's
 * way back.
 */

#include "../stdafx.h"
#include "insolvency_calc.h"
#include "bank_calc.h"
#include "auction_calc.h"
#include "restructured_loan_calc.h"
#include "stock_balance.h"
#include "stock_calc.h"

#include "../safeguards.h"

/** Months in a year, for the annual service of a term loan. */
static constexpr int64_t INSOLVENCY_MONTHS_PER_YEAR = 12;

/** The ranks of claims, most senior first. */
static constexpr std::array<DebtSeniority, 3> RANKS_TOP_DOWN{DebtSeniority::Secured, DebtSeniority::Senior, DebtSeniority::Junior};

/**
 * Share an amount out among claims rank by rank: within a rank in proportion to each claim's amount,
 * each up to its amount; a rank is served in full before the next.
 * @param amount What is shared out; negative counts as nothing.
 * @param claims The claims (their ranks).
 * @param amounts Each claim's amount (what it is owed, or exposed).
 * @param top_down True to serve the senior ranks first (payments), false the junior ones first (losses).
 * @return What each claim gets, in the order of \a claims.
 */
static std::vector<Money> ShareOutByRank(Money amount, std::span<const InsolvencyClaimInput> claims, std::span<const Money> amounts, bool top_down)
{
	std::vector<Money> result(claims.size(), Money{0});
	Money left = std::max<Money>(amount, 0);
	for (size_t r = 0; r < RANKS_TOP_DOWN.size(); r++) {
		const DebtSeniority rank = top_down ? RANKS_TOP_DOWN[r] : RANKS_TOP_DOWN[RANKS_TOP_DOWN.size() - 1 - r];
		std::vector<Money> owed;
		std::vector<size_t> index;
		for (size_t i = 0; i < claims.size(); i++) {
			if (claims[i].seniority != rank) continue;
			owed.push_back(amounts[i]);
			index.push_back(i);
		}
		const std::vector<Money> shares = DistributeProRata(left, owed);
		for (size_t k = 0; k < index.size(); k++) {
			result[index[k]] = shares[k];
			left -= shares[k];
		}
	}
	return result;
}

/**
 * Split a number in proportion to weights, wholly: every part rounded down, the units left over one
 * each to the parts in order (those with a weight). Unlike DistributeProRata() no part is capped by its
 * weight: new shares are split by the value each creditor converts.
 * @param amount What is split; negative counts as nothing.
 * @param weights The weights.
 * @return The parts; they add up to the amount when any weight is positive.
 */
static std::vector<int64_t> SplitInProportion(int64_t amount, std::span<const Money> weights)
{
	std::vector<int64_t> parts(weights.size(), 0);
	int64_t total = 0;
	for (const Money &weight : weights) total += std::max<int64_t>(static_cast<int64_t>(weight), 0);
	if (amount <= 0 || total <= 0) return parts;
	int64_t left = amount;
	for (size_t i = 0; i < weights.size(); i++) {
		if (weights[i] <= 0) continue;
		parts[i] = MulDivSaturating(amount, static_cast<int64_t>(weights[i]), total, Rounding::Down);
		left -= parts[i];
	}
	for (size_t i = 0; i < weights.size() && left > 0; i++) {
		if (weights[i] <= 0) continue;
		parts[i]++;
		left--;
	}
	return parts;
}

/**
 * Pay claims from an amount in order of seniority: every senior claim in full before any junior one,
 * claims of one rank in proportion to what they are owed. A liquidation's waterfall, and a court's
 * cash sweep.
 * @param available What there is to pay.
 * @param claims The claims.
 * @return What each claim is paid.
 */
std::vector<Money> PayInPriority(Money available, std::span<const InsolvencyClaimInput> claims)
{
	std::vector<Money> owed;
	for (const InsolvencyClaimInput &claim : claims) owed.push_back(claim.owed);
	return ShareOutByRank(available, claims, owed, true);
}

/**
 * Get the largest term loan a company can serve: over the most installments, a year's principal and
 * the interest of its first year together take at most its capacity.
 * @param annual_capacity What the company can pay a year.
 * @param rate The loan's rate.
 * @return The largest principal; zero without capacity.
 */
Money GetTermLoanCapacity(Money annual_capacity, BasisPoints rate)
{
	if (annual_capacity <= 0) return 0;
	/* principal * (12 / n + rate) <= capacity, with n the most installments. */
	const int64_t per_unit = INSOLVENCY_MONTHS_PER_YEAR * BASIS_POINTS_PER_UNIT + std::max<int64_t>(rate.base(), 0) * INSOLVENCY_MAX_INSTALLMENTS;
	return MulDivSaturating(static_cast<int64_t>(annual_capacity), static_cast<int64_t>(BASIS_POINTS_PER_UNIT) * INSOLVENCY_MAX_INSTALLMENTS, per_unit, Rounding::Down);
}

/**
 * Get the number of monthly installments of a term loan: the fewest the company can serve (a year's
 * principal and interest within its capacity), between the court's least and most.
 * @param principal The loan's principal.
 * @param annual_capacity What the company can pay a year.
 * @param rate The loan's rate.
 * @return The installments; zero without a loan.
 */
uint16_t GetTermLoanInstallments(Money principal, Money annual_capacity, BasisPoints rate)
{
	if (principal <= 0) return 0;
	/* principal * (12 / n + rate) <= capacity  <=>  n >= 12 * principal / (capacity - principal * rate). */
	const int64_t capacity = MulDivSaturating(static_cast<int64_t>(annual_capacity), BASIS_POINTS_PER_UNIT, 1, Rounding::Down);
	const int64_t interest = MulDivSaturating(static_cast<int64_t>(principal), std::max<int64_t>(rate.base(), 0), 1, Rounding::Up);
	if (capacity <= interest) return INSOLVENCY_MAX_INSTALLMENTS;
	const int64_t needed = MulDivSaturating(static_cast<int64_t>(principal), INSOLVENCY_MONTHS_PER_YEAR * BASIS_POINTS_PER_UNIT, capacity - interest, Rounding::Up);
	return static_cast<uint16_t>(std::clamp<int64_t>(needed, INSOLVENCY_MIN_INSTALLMENTS, INSOLVENCY_MAX_INSTALLMENTS));
}

/**
 * Compute the settlement of a restructuring: every claim is settled at once.
 *  1. Cash above the company's reserve pays the claims in order of seniority (the sweep).
 *  2. Up to #INSOLVENCY_MAX_TERM_SHARE of what is still owed, and no more than the company can serve
 *     (GetTermLoanCapacity()), becomes one term loan, senior claims first.
 *  3. The rest is cancelled. For it the creditors receive new shares, senior claims first: worth the
 *     equity the cancellation creates, less what the old shareholders keep. Old shareholders keep
 *     their equity if it was positive (absolute priority: a company that can pay gains nothing; its
 *     creditors are paid in shares worth what was cancelled), else nothing but the floor
 *     (#INSOLVENCY_OLD_EQUITY_FLOOR of the shares, the founder's way back). What the shares do not
 *     pay for is written off: the haircut, junior claims first.
 *  With the stock exchange closed no shares can be issued: only the shortfall that would leave the
 *  equity negative is written off (junior claims first) and the rest is termed out too.
 * @param inputs The claims and the company's figures.
 * @return The plan; every claim's outcome adds up to what it was owed.
 */
/**
 * Get what a settlement adds to a company's earnings value besides the debt it cancels: before it, the
 * trailing earnings carry the interest of every claim and the multiple the default's grade; after it the
 * claims are gone (swept, termed out at the restructured loan's rate, or cancelled) and the probation's
 * grade applies. The new shares must be priced on the company as it will be, or the old shareholders' part
 * (their equity, or the floor) is worth several times what the plan meant once the market sees the result.
 * @param inputs The settlement's inputs (earnings, interest, multiples, the term rate).
 * @param termed The restructured loan's principal, which bears interest afterwards.
 * @return The change of the earnings value; zero for a company the exchange does not value.
 */
Money GetRestructuringRevaluation(const RestructuringInputs &inputs, Money termed)
{
	const Money new_interest = ApplyBasisPoints(std::max<Money>(termed, 0), inputs.term_rate, Rounding::Up);
	const Money earnings_after = inputs.annual_earnings + std::max<Money>(inputs.annual_interest, 0) - new_interest;
	return GetEarningsValue(earnings_after, inputs.multiple_after) - GetEarningsValue(inputs.annual_earnings, inputs.multiple_before);
}

RestructuringPlan PlanRestructuring(const RestructuringInputs &inputs)
{
	RestructuringPlan plan;
	const size_t count = inputs.claims.size();
	plan.claims.resize(count);
	std::vector<Money> owed(count, Money{0});
	for (size_t i = 0; i < count; i++) {
		owed[i] = std::max<Money>(inputs.claims[i].owed, 0);
		plan.claims[i].owed = owed[i];
		plan.owed += owed[i];
	}
	plan.equity_before = inputs.equity;
	plan.equity_after = inputs.equity;

	/* 1. The sweep. */
	const std::vector<Money> swept = ShareOutByRank(inputs.cash - inputs.cash_reserve, inputs.claims, owed, true);
	std::vector<Money> remaining(count, Money{0});
	Money unpaid = 0;
	for (size_t i = 0; i < count; i++) {
		plan.claims[i].swept = swept[i];
		remaining[i] = owed[i] - swept[i];
		unpaid += remaining[i];
	}

	/* 2. The term loan. */
	const Money term = std::min(ApplyBasisPoints(unpaid, INSOLVENCY_MAX_TERM_SHARE, Rounding::Down), GetTermLoanCapacity(inputs.annual_capacity, inputs.term_rate));
	const std::vector<Money> termed = ShareOutByRank(term, inputs.claims, remaining, true);
	std::vector<Money> cancelled(count, Money{0});
	Money cancelled_total = 0;
	for (size_t i = 0; i < count; i++) {
		plan.claims[i].termed = termed[i];
		cancelled[i] = remaining[i] - termed[i];
		cancelled_total += cancelled[i];
	}

	/* 3. Shares for what is cancelled, or (exchange closed) a write-off of the shortfall only. */
	if (cancelled_total > 0 && !inputs.exchange_open) {
		const Money shortfall = std::clamp<Money>(-inputs.equity, 0, cancelled_total);
		const std::vector<Money> lost = ShareOutByRank(shortfall, inputs.claims, cancelled, false);
		for (size_t i = 0; i < count; i++) {
			plan.claims[i].written_off = lost[i];
			plan.claims[i].termed += cancelled[i] - lost[i];
		}
		plan.equity_after = inputs.equity + shortfall;
	} else if (cancelled_total > 0) {
		/* Priced on the company as it will be: the debt cancelled and the settlement's revaluation (M2 review). */
		plan.revaluation = GetRestructuringRevaluation(inputs, term);
		const Money equity_after = inputs.equity + cancelled_total + plan.revaluation;
		plan.equity_after = equity_after;
		const BasisPoints creditors_most{BASIS_POINTS_PER_UNIT - INSOLVENCY_OLD_EQUITY_FLOOR.base()};
		Money value = 0;
		if (equity_after > 0) {
			value = equity_after - std::max<Money>(inputs.equity, 0);
			value = std::min(value, ApplyBasisPoints(equity_after, creditors_most, Rounding::Down));
			value = std::clamp<Money>(value, 0, cancelled_total);
		}
		const std::vector<Money> converted = ShareOutByRank(value, inputs.claims, cancelled, true);

		/* The new shares: the creditors own value / equity_after of the company afterwards; with worthless shares, the most they may own. */
		const int64_t shares = inputs.total_shares.base();
		int64_t issued = 0;
		/* Rounded up: the old shareholders never keep more than their due for a fraction of a share. */
		if (value > 0) {
			issued = MulDivSaturating(shares, static_cast<int64_t>(value), static_cast<int64_t>(equity_after - value), Rounding::Up);
		} else {
			issued = MulDivSaturating(shares, creditors_most.base(), INSOLVENCY_OLD_EQUITY_FLOOR.base(), Rounding::Up);
		}
		issued = std::clamp<int64_t>(issued, 0, std::max<int64_t>(STOCK_MAX_TOTAL_SHARES.base() - shares, 0));

		/* Shares go with the value converted; worthless shares to the most senior rank still owed. */
		std::vector<Money> weights = converted;
		if (value <= 0) {
			for (const DebtSeniority rank : RANKS_TOP_DOWN) {
				bool any = false;
				for (size_t i = 0; i < count; i++) {
					weights[i] = inputs.claims[i].seniority == rank ? cancelled[i] : Money{0};
					any |= weights[i] > 0;
				}
				if (any) break;
			}
		}
		const std::vector<int64_t> allocation = SplitInProportion(issued, weights);
		for (size_t i = 0; i < count; i++) {
			plan.claims[i].converted = converted[i];
			plan.claims[i].written_off = cancelled[i] - converted[i];
			plan.claims[i].shares = ShareCount{allocation[i]};
			plan.new_shares += plan.claims[i].shares;
		}
		plan.lists_company = plan.new_shares > 0 && !inputs.listed;
	}

	for (const RestructuringClaimOutcome &claim : plan.claims) {
		plan.swept += claim.swept;
		plan.termed += claim.termed;
		plan.converted += claim.converted;
		plan.written_off += claim.written_off;
	}

	const ShareCount after = inputs.total_shares + plan.new_shares;
	if (inputs.total_shares > 0) plan.founder_stake_before = ToBasisPoints(inputs.founder_shares.base(), inputs.total_shares.base(), Rounding::Down);
	if (after > 0) {
		plan.founder_stake_after = ToBasisPoints(inputs.founder_shares.base(), after.base(), Rounding::Down);
		plan.creditor_stake = ToBasisPoints(plan.new_shares.base(), after.base(), Rounding::Down);
	}
	if (plan.termed > 0) {
		plan.installments = GetTermLoanInstallments(plan.termed, inputs.annual_capacity, inputs.term_rate);
		plan.first_installment = GetRestructuredInstallment(plan.termed, plan.installments) + GetMonthlyInterest(plan.termed, inputs.term_rate);
	}
	return plan;
}

/**
 * Get the price at which a company in liquidation is offered as a whole: what its business is worth
 * (vehicles, shareholdings, loans to others, earnings) less the discount of a forced sale, as an
 * auction's reserve. The buyer gets the business without debts and without cash; the price pays the
 * creditors in order of seniority, and what is left the shareholders.
 * @param enterprise_value The business's value.
 * @return The price; at least one pound.
 */
Money GetGoingConcernPrice(Money enterprise_value)
{
	return std::max<Money>(GetAuctionReserve(enterprise_value), 1);
}

/**
 * Check whether a company is in distress, so that it may file for restructuring: it is in arrears, or
 * what falls due soon exceeds its cash and what the Crown Savings Bank would still lend.
 * @param in_arrears Whether it is in arrears.
 * @param due_soon What falls due within #INSOLVENCY_DISTRESS_HORIZON_MONTHS (overdue amounts included).
 * @param cash Its available cash.
 * @param crown_headroom What the Crown loan could still draw.
 * @return True when it may file.
 */
bool IsCompanyInDistress(bool in_arrears, Money due_soon, Money cash, Money crown_headroom)
{
	return in_arrears || due_soon > std::max<Money>(cash, 0) + std::max<Money>(crown_headroom, 0);
}

/**
 * Get the best grade a company on probation may have: it rises one step for every
 * #INSOLVENCY_PROBATION_CEILING_STEP_MONTHS of a clean record.
 * @param clean_months Months since the settlement or the last arrears, whichever is later.
 * @return The ceiling.
 */
CreditGrade GetProbationCeiling(uint clean_months)
{
	const size_t step = std::min<size_t>(clean_months / INSOLVENCY_PROBATION_CEILING_STEP_MONTHS, INSOLVENCY_PROBATION_CEILINGS.size() - 1);
	return INSOLVENCY_PROBATION_CEILINGS[step];
}

/**
 * Get how long a company on probation has kept a clean record: the months since its settlement, or
 * since it was last in arrears if that is more recent. The probation's grade ceiling rises with it.
 * @param months_since_settlement Months since the restructuring was settled.
 * @param months_since_arrears Months since the company was last in arrears (saturating).
 * @return The clean months.
 */
uint GetProbationCleanMonths(uint months_since_settlement, uint months_since_arrears)
{
	return std::min(months_since_settlement, months_since_arrears);
}

/**
 * Get when the grade ceiling of a probation rises next, if the record stays clean.
 * @param clean_months Months of a clean record (GetProbationCleanMonths()).
 * @return The months until the next, better ceiling; none once the best ceiling of a probation is reached.
 */
std::optional<uint> GetProbationCeilingMonthsToRise(uint clean_months)
{
	const size_t step = clean_months / INSOLVENCY_PROBATION_CEILING_STEP_MONTHS;
	if (step + 1 >= INSOLVENCY_PROBATION_CEILINGS.size()) return std::nullopt;
	return static_cast<uint>((step + 1) * INSOLVENCY_PROBATION_CEILING_STEP_MONTHS - clean_months);
}

/**
 * Get what a court takes back from a founder's fortune when proceedings open: the dividends the
 * founder banked in the last quarters (#INSOLVENCY_CLAWBACK_QUARTERS), up to the creditors' shortfall
 * (the negative equity) and the fortune. Paying out a company that then cannot pay its creditors
 * gains the founder nothing; a solvent company's founder loses nothing.
 * @param fortune The founder's fortune.
 * @param recent_dividends The dividends the founder banked in those quarters.
 * @param equity The company's equity (signed).
 * @return What is taken back.
 */
Money GetDividendClawback(Money fortune, Money recent_dividends, Money equity)
{
	return std::max<Money>(std::min({fortune, recent_dividends, -equity}), 0);
}

/**
 * Get the Crown Savings Bank's working line on probation: a few months of running costs, rounded up
 * to whole steps of the loan interval, so timing gaps of the business do not make it miss a payment.
 * @param quarterly_costs The company's running costs per quarter.
 * @return The maximum loan on probation.
 */
Money GetProbationCrownLine(Money quarterly_costs)
{
	const int64_t line = MulDivSaturating(std::max<int64_t>(static_cast<int64_t>(quarterly_costs), 0), INSOLVENCY_PROBATION_CROWN_LINE_MONTHS, 3, Rounding::Up);
	return Money{MulDivSaturating(line, 1, LOAN_INTERVAL, Rounding::Up) * LOAN_INTERVAL};
}

/**
 * Get the cash a company keeps when the court sweeps its cash to the creditors.
 * @param quarterly_costs The company's running costs per quarter.
 * @return The reserve.
 */
Money GetCashReserve(Money quarterly_costs)
{
	return MulDivSaturating(std::max<int64_t>(static_cast<int64_t>(quarterly_costs), 0), INSOLVENCY_CASH_RESERVE_MONTHS, 3, Rounding::Up);
}

/**
 * Get the day a restructuring opened today is settled: the first of a month at least
 * #INSOLVENCY_COURT_MIN_DAYS away.
 * @param today Today.
 * @param month_start The calendar.
 * @return The day.
 */
TimerGameEconomy::Date GetSettlementDate(TimerGameEconomy::Date today, MonthStartFunction month_start)
{
	const TimerGameEconomy::Date next = month_start(today, 1);
	if ((next - today).base() >= static_cast<int32_t>(INSOLVENCY_COURT_MIN_DAYS)) return next;
	return month_start(today, 2);
}

/**
 * Check whether a company may be restructured again: once per decade.
 * @param restructured The day of its last settlement; zero for never.
 * @param today Today.
 * @param month_start The calendar.
 * @return True when it was never restructured, or long enough ago.
 */
bool MayRestructureAgain(TimerGameEconomy::Date restructured, TimerGameEconomy::Date today, MonthStartFunction month_start)
{
	if (restructured == TimerGameEconomy::Date{}) return true;
	return month_start(restructured, INSOLVENCY_RESTRUCTURING_INTERVAL_MONTHS) <= today;
}
