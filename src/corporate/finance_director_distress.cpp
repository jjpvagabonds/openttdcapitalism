/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file finance_director_distress.cpp The director in distress: the first module of every review.
 *
 * A company in arrears cures them before it does anything else: it draws what the Crown still lends (the
 * Crown lends in arrears) to pay the banks it owes, sells shareholdings (investments first, a raid's stake
 * only when the default is near or the company is on probation, where a default is liquidation), and the
 * founder pays in fortune; then it repays the overdue amounts. When all of that cannot pay the arrears and
 * the default is a month away, it files for restructuring itself, if it may (once a decade): the settlement
 * the preview shows comes at once, instead of the court's at the default. On probation it repays its
 * restructured loan early once cash piles up. The court decides a company in proceedings: the shell does
 * not review it at all.
 */

#include "../stdafx.h"
#include "finance_director_review.h"
#include "stock_calc.h"

#include "../safeguards.h"

/**
 * Get what the founder's fortune would pay into the company now (the exchange's injection range).
 * @param r The review.
 * @return The most the founder may inject; zero when none.
 */
static Money GetInjectableFortune(const DirectorReview &r)
{
	return r.own.injection_range.IsEmpty() ? Money{0} : Money{r.own.injection_range.max};
}

/**
 * The founder pays fortune into the company to cure its arrears: new founder shares at the exchange's price.
 * @param r The review.
 * @param amount What is missing.
 * @return What the injection raises.
 */
static Money InjectToCure(DirectorReview &r, Money amount)
{
	const StockRange &range = r.own.injection_range;
	if (range.IsEmpty() || amount <= 0 || r.injection_decided) return 0;
	const int64_t inject = std::clamp<int64_t>(static_cast<int64_t>(amount), range.min, range.max);
	const StockQuote quote = r.markets.PreviewCapital(StockCapitalAction::InjectFortune, inject).quote;
	if (!quote.IsAllowed() || quote.shares <= 0) return 0;
	r.Push({DirectorActionKind::InjectFortune, DirectorReason::InjectToCureArrears, CompanyID::Invalid(), inject, quote.price, quote.cash, BASIS_POINTS_NONE});
	r.founder_shares += quote.shares;
	r.total_shares += quote.shares;
	r.budget.liquid += quote.cash;
	r.injection_decided = true;
	return quote.cash;
}

/**
 * Draw what the Crown still lends, to pay the other banks the company owes: the Crown lends in arrears and
 * costs least. (A draw does not cure an overdraft beyond the Crown's headroom: that needs cash of its own.)
 * @param r The review.
 * @param amount What is owed to the other banks.
 * @return What was drawn.
 */
static Money DrawCrownToCure(DirectorReview &r, Money amount)
{
	const DirectorBank &crown = r.credit.banks[to_underlying(Lender::CrownSavings)];
	if (crown.draw_refusal != BankRefusal::None || crown.available < LOAN_INTERVAL || amount <= 0) return 0;
	/* The Crown lends in whole steps of upstream's loan interval. */
	const Money steps = std::min(MulDivSaturating(static_cast<int64_t>(amount), 1, LOAN_INTERVAL, Rounding::Up), static_cast<int64_t>(crown.available) / LOAN_INTERVAL);
	const Money draw = steps * LOAN_INTERVAL;
	if (draw <= 0) return 0;
	const BankPreview preview = r.markets.PreviewBank(Lender::CrownSavings, BankAction::Draw, draw);
	if (!preview.quote.IsAllowed()) return 0;
	r.Draw(Lender::CrownSavings, draw, DirectorReason::CureArrears, crown.rate);
	return draw;
}

/**
 * Repay what is overdue to the banks and to lending companies from the cash raised: the bank collects it
 * at once instead of at the next month's service, so the script AI cannot spend the cash meanwhile.
 * Bondholders collect their overdue coupons at the monthly service from the cash the company keeps.
 * @param r The review.
 */
static void RepayOverdue(DirectorReview &r)
{
	for (const Lender lender : {Lender::UnionCommercial, Lender::MeridianCapital}) {
		const Money overdue = r.credit.banks[to_underlying(lender)].arrears;
		const Money pay = std::min(overdue, std::max<Money>(r.own.cash - r.own.escrow + (r.budget.liquid - r.finances.liquid), 0));
		if (pay > 0) r.Repay(lender, pay, DirectorReason::CureArrears, BASIS_POINTS_NONE);
	}
	for (const DirectorCompanyLoan &loan : r.credit.loans) {
		if (!loan.as_lender && loan.arrears > 0) r.RepayCompanyLoan(loan, loan.arrears, DirectorReason::CureArrears);
	}
}

/**
 * Cure arrears: the Crown's headroom pays the banks, then shareholdings are sold and the founder's fortune is
 * paid in for what is still missing, then the overdue amounts are repaid. Strategic holdings are sold too
 * once the default is a month away, or on probation, where a default is liquidation: never drift into the
 * worst outcome while something could still pay.
 * @param r The review.
 */
static void CureArrears(DirectorReview &r)
{
	const DirectorDistress &distress = r.credit.distress;
	const Money arrears = std::max(distress.arrears, r.own.arrears);
	const Money bank_arrears = r.credit.banks[to_underlying(Lender::UnionCommercial)].arrears + r.credit.banks[to_underlying(Lender::MeridianCapital)].arrears;
	const Money cash = std::max<Money>(r.own.cash - r.own.escrow, 0);
	Money missing = arrears - cash;
	if (missing > 0) missing -= DrawCrownToCure(r, std::min(missing, bank_arrears));
	const bool near = distress.months_to_deadline <= DIRECTOR_FILE_MONTHS_BEFORE_DEFAULT || distress.rung == InsolvencyRung::Probation;
	if (missing > 0) missing -= r.RaiseCashFromHoldings(missing, DirectorReason::SellToCureArrears, near);
	if (missing > 0) missing -= InjectToCure(r, missing);
	RepayOverdue(r);
}

/**
 * Decide whether to file, from the restructuring preview. A company that may restructure and cannot raise
 * its arrears (from its cash, its shareholdings, the founder's fortune and the Crown's headroom) files a
 * month before the default (DecideDirectorCourtAction()): the settlement the preview shows comes at once
 * instead of the court's at the default. When the preview shows that the founder keeps control, it files a
 * month earlier still (#DIRECTOR_FILE_EARLY_MONTHS): waiting only adds arrears. One that could pay pays.
 * @param r The review.
 * @return True when it files; the review ends.
 */
static bool ConsiderFiling(DirectorReview &r)
{
	const DirectorDistress &distress = r.credit.distress;
	DirectorInsolvencyView view;
	view.rung = distress.rung;
	view.months_to_deadline = distress.months_to_deadline;
	view.may_file = distress.may_file;
	view.arrears = std::max(distress.arrears, r.own.arrears);
	view.cash = r.own.cash - r.own.escrow + r.credit.banks[to_underlying(Lender::CrownSavings)].available;
	view.sellable = distress.sellable + GetInjectableFortune(r);
	const bool keeps_control = distress.previewed && distress.founder_stake_after > DIRECTOR_TENDER_CONDITION;
	if (keeps_control && view.months_to_deadline <= DIRECTOR_FILE_EARLY_MONTHS && view.months_to_deadline > DIRECTOR_FILE_MONTHS_BEFORE_DEFAULT) view.months_to_deadline = DIRECTOR_FILE_MONTHS_BEFORE_DEFAULT;
	if (DecideDirectorCourtAction(view) != DirectorCourtDecision::File) return false;
	r.Push({DirectorActionKind::File, DirectorReason::FileForRestructuring, distress.controller_after, static_cast<int64_t>(view.arrears), SharePrice{0}, Money{0}, distress.founder_stake_after});
	r.ended = true;
	return true;
}

/**
 * On probation, repay the restructured loan early from cash beyond #DIRECTOR_PROBATION_REPAY_RESERVES
 * reserves: its interest is dear, and the company is free of it sooner.
 * @param r The review.
 */
static void RepayRestructuredEarly(DirectorReview &r)
{
	const DirectorDistress &distress = r.credit.distress;
	if (distress.restructured_loan == 0 || distress.restructured_debt <= 0) return;
	const Money extra = MulDivSaturating(static_cast<int64_t>(r.finances.reserve), DIRECTOR_PROBATION_REPAY_RESERVES - 1, 1, Rounding::Up);
	const Money pay = std::min(distress.restructured_debt, r.budget.liquid - extra);
	if (pay < ApplyBasisPoints(r.finances.reserve, DIRECTOR_MIN_REPAYMENT_RESERVE_SHARE, Rounding::Up) && pay < distress.restructured_debt) return;
	if (pay <= 0) return;
	DirectorAction action{DirectorActionKind::RepayRestructured, DirectorReason::RepayRestructuredEarly, CompanyID::Invalid(), static_cast<int64_t>(pay), SharePrice{0}, -pay, BASIS_POINTS_NONE};
	action.subject = distress.restructured_loan;
	r.Push(action);
	r.budget.liquid -= pay;
	r.borrowed -= pay;
}

/**
 * Distress: in arrears, file when nothing can pay and the default is near, else cure; on probation without
 * arrears, repay the restructured loan early. The court decides a company in proceedings.
 * @param r The review.
 */
void ReviewDistress(DirectorReview &r)
{
	if (!r.credit.banking) return;
	const InsolvencyRung rung = r.credit.distress.rung;
	if (rung == InsolvencyRung::Restructuring || rung == InsolvencyRung::Liquidation) {
		r.ended = true;
		return;
	}
	if (std::max(r.credit.distress.arrears, r.own.arrears) > 0) {
		if (ConsiderFiling(r)) return;
		CureArrears(r);
		return;
	}
	if (rung == InsolvencyRung::Probation) RepayRestructuredEarly(r);
}
