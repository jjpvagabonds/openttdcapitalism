/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file finance_director_capital.cpp The director's capital structure: the obligations it meets in good
 * time (dues, maturities, covenants), the capital it supplies to the transport business and takes back
 * when cash piles up, how much debt it carries through the cycle, and the instruments it uses.
 *
 * Each personality has a view of how much debt is healthy at each point of the cycle
 * (#DirectorCreditProfile::debt_target) and a ceiling it never exceeds by its own action. It borrows for the
 * business only when the script AI has spent its cash and its Crown loan and the business earns more on its
 * vehicles than the debt costs; it takes the cheapest instrument that is open to it (a bond while rates are
 * low and the company may sell one, the Union line, Meridian Capital only for a personality that takes dear
 * money); it repays the dearest debt when cash piles up and pays down to the target late in a boom; it keeps
 * its maturities apart and refinances them in good time.
 */

#include "../stdafx.h"
#include "finance_director_review.h"
#include "stock_calc.h"

#include "../safeguards.h"

/**
 * Get what falls due within #DIRECTOR_DUE_HORIZON_MONTHS that the company must pay from its cash: bank
 * principal with a deadline (a called loan, the excess over a cut line), bonds and loans from companies
 * maturing. Cash set aside for them is not idle.
 * @param r The review.
 * @return The dues.
 */
static Money GetDuesWithinHorizon(const DirectorReview &r)
{
	Money dues = 0;
	for (const Lender lender : {Lender::CrownSavings, Lender::UnionCommercial, Lender::MeridianCapital}) {
		const DirectorBank &bank = r.credit.banks[to_underlying(lender)];
		/* What this review repaid to the bank pays its dues first. */
		const Money repaid = std::max<Money>(bank.drawn - r.GetBankDrawn(lender), 0);
		if (bank.called) {
			dues += std::max<Money>(bank.drawn - repaid, 0);
		} else if (bank.due > 0 && bank.due_months <= DIRECTOR_DUE_HORIZON_MONTHS) {
			dues += std::max<Money>(bank.due - repaid, 0);
		}
	}
	for (const DirectorBond &bond : r.credit.bonds) {
		if (bond.months_to_maturity <= DIRECTOR_DUE_HORIZON_MONTHS) dues += bond.face;
	}
	for (const DirectorCompanyLoan &loan : r.credit.loans) {
		if (!loan.as_lender && loan.months_to_maturity <= DIRECTOR_DUE_HORIZON_MONTHS) dues += loan.principal;
	}
	return dues;
}

/**
 * Get the cash at hand beyond the reserve, the escrow and the dues set aside: what may repay debt early.
 * @param r The review.
 * @return The cash; zero or more.
 */
static Money GetFreeLiquidity(const DirectorReview &r)
{
	return std::max<Money>(r.budget.liquid - GetDuesWithinHorizon(r), 0);
}

/**
 * Get the business's return on its vehicles: earnings before interest against what the vehicles would fetch.
 * @param r The review.
 * @return The return a year; zero without vehicles or earnings.
 */
static BasisPoints GetBusinessReturn(const DirectorReview &r)
{
	if (r.credit.vehicles <= 0 || r.credit.ebit <= 0) return BASIS_POINTS_NONE;
	return ToBasisPoints(std::min<int64_t>(static_cast<int64_t>(r.credit.ebit), static_cast<int64_t>(r.credit.vehicles) * 100), static_cast<int64_t>(r.credit.vehicles), Rounding::Down);
}

/**
 * Get what the transport business needs borrowed this month. The script AI must have spent its cash (below
 * the reserve) and used its cheap Crown loan, the business must earn (earnings and earnings before interest
 * above zero) and earn more on its vehicles than the dearest money the director would take for it by the
 * personality's hurdle, the last tranche must have had time to go to work (#DIRECTOR_BORROW_PACING_MONTHS),
 * and the debt must stay within what the director thinks healthy at this point of the cycle. A tranche is
 * #DIRECTOR_BUSINESS_TRANCHE_RESERVES reserves.
 * @param r The review.
 * @return The amount; zero when the business needs nothing.
 */
Money GetBusinessNeed(const DirectorReview &r)
{
	if (!r.credit.banking || r.IsDistressed() || r.decision.memory.months_since_borrowing < DIRECTOR_BORROW_PACING_MONTHS) return 0;
	const DirectorBank &crown = r.credit.banks[to_underlying(Lender::CrownSavings)];
	if (crown.available > ApplyBasisPoints(r.own.max_loan, DIRECTOR_CROWN_SLACK_SHARE, Rounding::Down)) return 0;
	if (r.finances.liquid >= 0 || r.own.annual_earnings <= 0 || r.credit.ebit <= 0) return 0;
	const BasisPoints rate = r.credit.banks[to_underlying(Lender::UnionCommercial)].rate;
	if (GetBusinessReturn(r) < rate + r.credit_profile.business_hurdle) return 0;
	const Money room = std::min(r.GetDebtTarget() - r.GetTotalDebt(), r.budget.credit);
	const Money tranche = MulDivSaturating(static_cast<int64_t>(r.finances.reserve), DIRECTOR_BUSINESS_TRANCHE_RESERVES, 1, Rounding::Up);
	return std::max<Money>(std::min(tranche, room), 0);
}

/**
 * Choose the term of a bond by the base rate: twenty years while money is cheap, ten while it is
 * moderate, five while it is dear; a term whose maturity lands in the year of a bond outstanding is
 * avoided, so the maturities stay apart.
 * @param r The review.
 * @return The index of the term in #BOND_TERMS_YEARS; std::nullopt when none is on offer.
 */
static std::optional<size_t> ChooseBondTerm(const DirectorReview &r)
{
	size_t preferred = 0;
	if (r.credit.base_rate <= DIRECTOR_BOND_LONG_BASE_RATE) {
		preferred = 2;
	} else if (r.credit.base_rate <= DIRECTOR_BOND_MEDIUM_BASE_RATE) {
		preferred = 1;
	}
	for (size_t offset = 0; offset < BOND_TERM_COUNT; offset++) {
		const size_t index = (preferred + BOND_TERM_COUNT - offset) % BOND_TERM_COUNT;
		const DirectorBondTerm &term = r.credit.bond_terms[index];
		if (term.refusal != DebtRefusal::None) continue;
		const uint16_t months = static_cast<uint16_t>(term.years * 12);
		bool clash = false;
		for (const DirectorBond &bond : r.credit.bonds) {
			if (bond.months_to_maturity / 12 == months / 12) clash = true;
		}
		if (!clash) return index;
	}
	return std::nullopt;
}

/**
 * Sell a bond if the company may and rates suit the personality: listed, rated well enough (the system's
 * terms on offer), the base rate at most the personality's, a year since the last bond, at least the
 * smallest face (and at least what the caller needs), within the leverage cap, and neither a downgrade into
 * a covenant nor a call follows.
 * @param r The review.
 * @param face The face value wanted.
 * @param reason Why.
 * @param rate_tolerance How far above the personality's highest base rate a bond is still sold (refinancing a maturity).
 * @param min_face The smallest face worth selling: a bond that would be smaller is not sold at all.
 * @param replaces The debt the bond replaces at once (a bond refinanced, bank debt its proceeds repay): only the rest counts against the debt ceiling.
 * @return The net proceeds (the face less the underwriting fee); zero when no bond is sold.
 */
static Money IssueBond(DirectorReview &r, Money face, DirectorReason reason, BasisPoints rate_tolerance, Money min_face = 0, Money replaces = 0)
{
	if (!r.own.listed || r.decision.memory.months_since_bond < DIRECTOR_BOND_INTERVAL_MONTHS) return 0;
	if (r.credit.base_rate > r.credit_profile.bond_max_base_rate + rate_tolerance) return 0;
	const std::optional<size_t> index = ChooseBondTerm(r);
	if (!index.has_value()) return 0;
	const DirectorBondTerm &term = r.credit.bond_terms[*index];
	face = std::min(face, term.max_face);
	if (face < term.min_face || face < min_face || face <= 0) return 0;
	const BondPreview preview = r.markets.PreviewBondIssue(term.years, face);
	if (!preview.quote.IsAllowed() || preview.loan_called) return 0;
	/* A bond that refinances a bond replaces its face; one that terms out bank debt repays it with its proceeds. */
	const Money repaid = reason == DirectorReason::IssueBondToRefinance ? std::min(replaces, face) : std::min(replaces, preview.quote.cash);
	if (face - repaid > std::max<Money>(r.budget.credit, 0)) return 0;
	DirectorAction action{DirectorActionKind::IssueBond, reason, CompanyID::Invalid(), static_cast<int64_t>(face), SharePrice{0}, preview.quote.cash, preview.quote.coupon.total};
	action.subject = term.years;
	r.Push(action);
	r.budget.liquid += preview.quote.cash;
	r.budget.credit -= face;
	r.borrowed += face;
	r.decision.memory.months_since_bond = 0;
	return preview.quote.cash;
}

/**
 * Draw from the cheapest bank that lends, for an amount and within the borrowing room, unless the draw
 * would make a bank call its loan.
 * @param r The review.
 * @param amount The amount wanted.
 * @param reason Why.
 * @param for_deal Whether it pays for a deal.
 * @return What was drawn.
 */
static Money DrawCheapest(DirectorReview &r, Money amount, DirectorReason reason, bool for_deal)
{
	amount = std::min(amount, r.budget.credit);
	if (amount <= 0) return 0;
	const std::optional<Lender> lender = r.GetCheapestLender(amount, for_deal);
	if (!lender.has_value()) return 0;
	const DirectorBank &bank = r.credit.banks[to_underlying(*lender)];
	amount = std::min(amount, r.GetBankAvailable(*lender));
	if (amount < r.min_trade) return 0;
	const BankPreview preview = r.markets.PreviewBank(*lender, BankAction::Draw, amount);
	if (!preview.quote.IsAllowed() || preview.loan_called) return 0;
	r.Draw(*lender, amount, reason, bank.rate);
	return amount;
}

/* Obligations. */

/**
 * Check whether Meridian Capital's covenants are close to breaking: the company is
 * #DIRECTOR_COVENANT_GRADE_HEADROOM grades from the grade covenant, or its leverage headroom is less than
 * #DIRECTOR_COVENANT_DEBT_HEADROOM of the loan. Meridian lends nothing more then, and its loan is paid down.
 * @param r The review.
 * @return True when tight.
 */
static bool IsCovenantTight(const DirectorReview &r)
{
	return r.IsMeridianCovenantTight();
}

/**
 * Raise cash for a payment: the cash at hand beyond the reserve first, then a draw from another bank than
 * the one that is owed, then the sale of investments.
 * @param r The review.
 * @param amount The payment.
 * @param owed The bank that is owed, which lends nothing more; Lender::End for none.
 * @return Whether the cash is there now.
 */
static bool RaiseForPayment(DirectorReview &r, Money amount, Lender owed)
{
	Money missing = amount - std::max<Money>(r.budget.liquid, 0);
	if (missing <= 0) return true;
	for (const Lender lender : {Lender::UnionCommercial, Lender::MeridianCapital}) {
		if (lender == owed || missing <= 0) continue;
		if (lender == Lender::MeridianCapital && (!r.credit_profile.uses_meridian || IsCovenantTight(r))) continue;
		const DirectorBank &bank = r.credit.banks[to_underlying(lender)];
		if (bank.draw_refusal != BankRefusal::None || r.GetBankAvailable(lender) <= 0) continue;
		const Money draw = std::min({missing, r.GetBankAvailable(lender), std::max<Money>(r.budget.credit, 0)});
		if (draw <= 0) continue;
		const BankPreview preview = r.markets.PreviewBank(lender, BankAction::Draw, draw);
		if (!preview.quote.IsAllowed() || preview.loan_called) continue;
		r.Draw(lender, draw, DirectorReason::BorrowToMeetDue, bank.rate);
		missing -= draw;
	}
	if (missing > 0) missing -= r.RaiseCashFromHoldings(missing, DirectorReason::SellForCash, false);
	return missing <= 0;
}

/**
 * Keep Meridian Capital's covenants clear: when the company is a grade from breaking the grade covenant,
 * or its leverage headroom is less than a quarter of the loan, the loan is paid down before Meridian calls
 * it (all due in three months, in whatever market): refinanced at the Union if it lends, else repaid from
 * the cash at hand.
 * @param r The review.
 */
static void GuardCovenants(DirectorReview &r)
{
	const DirectorBank &meridian = r.credit.banks[to_underlying(Lender::MeridianCapital)];
	const Money drawn = r.GetRepayableBankDebt(Lender::MeridianCapital);
	if (drawn <= 0 || meridian.called || !IsCovenantTight(r)) return;
	const DirectorBank &union_bank = r.credit.banks[to_underlying(Lender::UnionCommercial)];
	Money repay = std::min(drawn, GetFreeLiquidity(r));
	bool refinanced = false;
	if (repay < drawn && union_bank.draw_refusal == BankRefusal::None && r.GetBankAvailable(Lender::UnionCommercial) > 0) {
		const Money draw = std::min(drawn - repay, r.GetBankAvailable(Lender::UnionCommercial));
		const BankPreview preview = r.markets.PreviewBank(Lender::UnionCommercial, BankAction::Draw, draw);
		if (preview.quote.IsAllowed() && !preview.loan_called) {
			r.Draw(Lender::UnionCommercial, draw, DirectorReason::BorrowToMeetDue, union_bank.rate);
			repay += draw;
			refinanced = true;
		}
	}
	if (repay >= r.min_trade || repay == drawn) {
		if (repay > 0) {
			r.Repay(Lender::MeridianCapital, repay, DirectorReason::RepayCovenant, BasisPoints{meridian.covenant_grade_headroom * BASIS_POINTS_PER_PERCENT});
			/* A repayment the Union's draw pays for must not take the script AI's cash when the draw was refused. */
			if (refinanced) r.decision.actions.back().funded_by_previous = true;
		}
	}
}

/**
 * Obligations: what falls due within #DIRECTOR_DUE_HORIZON_MONTHS is met in good time, never in the last
 * month of a squeeze. A called loan or the excess over a cut line is repaid as soon as the cash is there,
 * raised from another bank or from investments if it is not; for a bond or a loan from a company maturing
 * the cash is made ready (the holders collect it on the day). Then Meridian's covenants are kept clear.
 * @param r The review.
 */
void ReviewObligations(DirectorReview &r)
{
	if (!r.credit.banking) return;
	for (const Lender lender : {Lender::UnionCommercial, Lender::MeridianCapital}) {
		const DirectorBank &bank = r.credit.banks[to_underlying(lender)];
		const Money due = std::min(bank.called ? bank.drawn : (bank.due_months <= DIRECTOR_DUE_HORIZON_MONTHS ? bank.due : Money{0}), r.GetBankDrawn(lender));
		if (due <= 0) continue;
		RaiseForPayment(r, due, lender);
		const Money repay = std::min(due, std::max<Money>(r.budget.liquid, 0));
		if (repay > 0) r.Repay(lender, repay, DirectorReason::RepayDue, BASIS_POINTS_NONE);
	}
	Money maturing = 0;
	for (const DirectorBond &bond : r.credit.bonds) {
		if (bond.months_to_maturity <= DIRECTOR_DUE_HORIZON_MONTHS) maturing += bond.face;
	}
	for (const DirectorCompanyLoan &loan : r.credit.loans) {
		if (!loan.as_lender && loan.months_to_maturity <= DIRECTOR_DUE_HORIZON_MONTHS) maturing += loan.principal;
	}
	if (maturing > 0) RaiseForPayment(r, maturing, Lender::End);
	GuardCovenants(r);
}

/* Capital structure. */

/**
 * Borrow for the business (GetBusinessNeed()): a bond while rates are low and the company may sell one,
 * else the cheapest bank. What no bank lends is asked of a rival by the lending module.
 * @param r The review.
 */
static void BorrowForBusiness(DirectorReview &r)
{
	const Money need = GetBusinessNeed(r);
	if (need <= 0) return;
	Money raised = IssueBond(r, need, DirectorReason::IssueBondForBusiness, BASIS_POINTS_NONE);
	if (raised == 0) {
		const std::optional<Lender> lender = r.GetCheapestLender(need, false);
		if (lender.has_value()) {
			/* Dear money only when the business earns it. */
			const BasisPoints rate = r.credit.banks[to_underlying(*lender)].rate;
			if (GetBusinessReturn(r) >= rate + r.credit_profile.business_hurdle) raised = DrawCheapest(r, need, DirectorReason::BorrowForBusiness, false);
		}
	}
	if (raised > 0) {
		r.decision.memory.months_since_borrowing = 0;
	} else {
		r.business_need = need;
	}
}

/**
 * The debts the director may repay early from cash, dearest first: Meridian's and the Union's loans and
 * loans from companies. Bonds are redeemed only to refinance (their premium), the Crown's loan is the
 * script AI's.
 */
struct DirectorRepayable {
	BasisPoints rate{0}; ///< Its rate.
	Money owed = 0; ///< What is owed.
	Lender lender = Lender::End; ///< The bank, or Lender::End for a loan from a company.
	const DirectorCompanyLoan *loan = nullptr; ///< The loan from a company.
};

/**
 * Get the debts that may be repaid early, dearest first.
 * @param r The review.
 * @return The debts.
 */
static std::vector<DirectorRepayable> GetRepayableDebts(const DirectorReview &r)
{
	std::vector<DirectorRepayable> debts;
	for (const Lender lender : {Lender::MeridianCapital, Lender::UnionCommercial}) {
		const Money drawn = r.GetRepayableBankDebt(lender);
		if (drawn > 0) debts.push_back({r.credit.banks[to_underlying(lender)].rate, drawn, lender, nullptr});
	}
	for (const DirectorCompanyLoan &loan : r.credit.loans) {
		const Money owed = r.GetLoanOwed(loan);
		if (!loan.as_lender && owed > 0) debts.push_back({loan.rate, owed, Lender::End, &loan});
	}
	std::stable_sort(debts.begin(), debts.end(), [](const DirectorRepayable &a, const DirectorRepayable &b) { return a.rate > b.rate; });
	return debts;
}

/**
 * Repay debts, dearest first, from an amount of cash.
 * @param r The review.
 * @param amount The cash for it.
 * @param reason Why.
 * @return What was repaid.
 */
static Money RepayDearest(DirectorReview &r, Money amount, DirectorReason reason)
{
	Money repaid = 0;
	const Money min_repayment = ApplyBasisPoints(r.finances.reserve, DIRECTOR_MIN_REPAYMENT_RESERVE_SHARE, Rounding::Up);
	for (const DirectorRepayable &debt : GetRepayableDebts(r)) {
		const Money pay = std::min(debt.owed, amount - repaid);
		if (pay <= 0) break;
		if (pay < min_repayment && pay < debt.owed) break;
		if (debt.lender != Lender::End) {
			r.Repay(debt.lender, pay, reason, debt.rate);
		} else {
			const size_t before = r.decision.actions.size();
			r.RepayCompanyLoan(*debt.loan, pay, DirectorReason::RepayCompanyLoan);
			if (r.decision.actions.size() == before) continue;
		}
		repaid += pay;
	}
	return repaid;
}

/**
 * Redeem bonds early from idle cash, the dearest coupon first: idle cash earns nothing while a bond costs its
 * coupon every year, which repays the redemption premium within a few years. A bond maturing within the due
 * horizon is left to mature.
 * @param r The review.
 * @param idle The idle cash.
 */
static void RedeemBonds(DirectorReview &r, Money idle)
{
	std::vector<const DirectorBond *> bonds;
	for (const DirectorBond &bond : r.credit.bonds) {
		if (bond.redeemable && bond.months_to_maturity > DIRECTOR_DUE_HORIZON_MONTHS) bonds.push_back(&bond);
	}
	std::stable_sort(bonds.begin(), bonds.end(), [](const DirectorBond *a, const DirectorBond *b) { return a->coupon > b->coupon; });
	for (const DirectorBond *bond : bonds) {
		if (bond->redemption_cost > idle) continue;
		DirectorAction action{DirectorActionKind::RedeemBond, DirectorReason::RedeemIdleCash, CompanyID::Invalid(), 0, SharePrice{0}, -bond->redemption_cost, bond->coupon};
		action.subject = bond->id;
		r.Push(action);
		r.budget.liquid -= bond->redemption_cost;
		r.borrowed -= bond->face;
		r.bonds_redeemed.push_back(bond->id);
		idle -= bond->redemption_cost;
	}
}

/**
 * Take capital back when cash piles up: cash beyond #DIRECTOR_IDLE_CASH_RESERVES reserves (and the dues set
 * aside, and what a raid on borrowed money spends this month) earns nothing, while the debt costs its rate.
 * The dearest debt goes first; bonds are redeemed with what is left (their premium makes them the last).
 * @param r The review.
 */
static void RepayIdleCash(DirectorReview &r)
{
	const Money extra = MulDivSaturating(static_cast<int64_t>(r.finances.reserve), DIRECTOR_IDLE_CASH_RESERVES - 1, 1, Rounding::Up);
	const Money idle = GetFreeLiquidity(r) - extra - r.GetRaidSpend();
	if (idle <= 0) return;
	const Money repaid = RepayDearest(r, idle, DirectorReason::RepayIdleCash);
	RedeemBonds(r, idle - repaid);
}

/**
 * Pay down to the debt the director thinks healthy at this point of the cycle: the opportunist's and the
 * raider's targets fall late in a boom, before the squeeze. The excess is repaid from the cash at hand
 * beyond the reserve and the dues, and investments (never a strategic stake) are sold for it while their
 * prices are high.
 * @param r The review.
 */
static void Deleverage(DirectorReview &r)
{
	const Money crown = r.credit.banks[to_underlying(Lender::CrownSavings)].drawn;
	const Money excess = r.GetTotalDebt() - crown - r.GetDebtTarget();
	if (excess <= 0) return;
	Money cash = GetFreeLiquidity(r);
	if (cash < excess) cash += r.RaiseCashFromHoldings(excess - cash, DirectorReason::SellForCash, false);
	RepayDearest(r, std::min(excess, cash), DirectorReason::RepayDeleverage);
}

/**
 * Term out bank debt: while rates suit the personality and the company may sell a bond, the Union's and
 * Meridian's floating loans are replaced by a long fixed-rate bond (cheaper by the margin, safe from a
 * review or a call), and repaid from its proceeds, dearest first.
 * @param r The review.
 */
static void TermOutBankDebt(DirectorReview &r)
{
	const Money bank_debt = r.GetRepayableBankDebt(Lender::UnionCommercial) + r.GetRepayableBankDebt(Lender::MeridianCapital);
	if (bank_debt < Money{BOND_MIN_FACE}) return;
	const Money proceeds = IssueBond(r, bank_debt, DirectorReason::IssueBondToTermOut, BASIS_POINTS_NONE, 0, bank_debt);
	if (proceeds > 0) RepayDearest(r, proceeds, DirectorReason::IssueBondToTermOut);
}

/**
 * Refinance a bond in good time: one maturing within #DIRECTOR_BOND_REFINANCE_MONTHS (and beyond the horizon
 * the obligations look at), or a dear one with years left while a new bond would cost
 * #DIRECTOR_BOND_REFINANCE_GAIN less, is replaced by a new bond and redeemed from its proceeds, unless the
 * company's idle cash pays it anyway. A bond due soon is refinanced even at rates somewhat above the
 * personality's: better now than at maturity in a squeeze.
 * @param r The review.
 */
static void RefinanceBonds(DirectorReview &r)
{
	for (const DirectorBond &bond : r.credit.bonds) {
		if (std::ranges::find(r.bonds_redeemed, bond.id) != r.bonds_redeemed.end()) continue;
		const bool maturing = bond.months_to_maturity <= DIRECTOR_BOND_REFINANCE_MONTHS && bond.months_to_maturity > DIRECTOR_DUE_HORIZON_MONTHS;
		bool dear = false;
		if (!maturing && bond.months_to_maturity >= DIRECTOR_BOND_REFINANCE_MIN_MONTHS) {
			for (const DirectorBondTerm &term : r.credit.bond_terms) {
				if (term.refusal == DebtRefusal::None && term.coupon + DIRECTOR_BOND_REFINANCE_GAIN <= bond.coupon) dear = true;
			}
		}
		if (!maturing && !dear) continue;
		/* A company whose idle cash pays the bond needs no new one: the cash repays it (at maturity, or now if it is dear). */
		if (GetFreeLiquidity(r) - r.finances.reserve >= bond.face) continue;
		/* The new bond's proceeds and the cash at hand pay the redemption, or there is no refinancing. */
		const Money fee = ApplyBasisPoints(bond.face, BOND_UNDERWRITING_FEE, Rounding::Up);
		if (r.budget.liquid + bond.face - fee < bond.redemption_cost) continue;
		const Money proceeds = IssueBond(r, bond.face, DirectorReason::IssueBondToRefinance, maturing ? DIRECTOR_BOND_REFINANCE_RATE_TOLERANCE : BASIS_POINTS_NONE, bond.face, bond.face);
		if (proceeds <= 0) continue;
		DirectorAction action{DirectorActionKind::RedeemBond, DirectorReason::RedeemRefinanced, CompanyID::Invalid(), 0, SharePrice{0}, -bond.redemption_cost, bond.coupon};
		action.subject = bond.id;
		action.funded_by_previous = true;
		r.Push(action);
		r.budget.liquid -= bond.redemption_cost;
		r.borrowed -= bond.face;
		r.bonds_redeemed.push_back(bond.id);
		return;
	}
}

/**
 * End pledges to a bank that lends the company nothing: they only keep the shares from being sold.
 * @param r The review.
 */
static void ReleaseUnneededPledges(DirectorReview &r)
{
	for (const DirectorLien &lien : r.credit.liens) {
		if (lien.lender == Lender::End || lien.release_refusal != DebtRefusal::None) continue;
		if (r.GetBankDrawn(lien.lender) > 0 || r.credit.banks[to_underlying(lien.lender)].drawn > 0) continue;
		DirectorAction action{DirectorActionKind::Release, DirectorReason::ReleaseUnneeded, lien.issuer, lien.shares.base(), SharePrice{0}, Money{0}, BASIS_POINTS_NONE};
		action.subject = lien.id;
		action.lender = lien.lender;
		r.Push(action);
	}
}

/**
 * Pledge free investments to the bank that would lend the business's need, when its limit is short of it:
 * the holding whose pledge raises the bank's availability most, never a strategic one (a raid's stake, an
 * offer's target), and only for a personality that pledges.
 * @param r The review.
 */
static void PledgeForNeed(DirectorReview &r)
{
	if (!r.credit_profile.pledges || r.business_need <= 0) return;
	for (const Lender lender : {Lender::UnionCommercial, Lender::MeridianCapital}) {
		if (lender == Lender::MeridianCapital && !r.credit_profile.uses_meridian) continue;
		const DirectorBank &bank = r.credit.banks[to_underlying(lender)];
		if (bank.draw_refusal != BankRefusal::None && bank.draw_refusal != BankRefusal::AboveLimit) continue;
		const DirectorRival *best = nullptr;
		Money best_available = bank.available;
		for (const DirectorRival &rival : r.snapshot.rivals) {
			const ShareCount free = rival.held - rival.pledged;
			if (free <= 0 || r.IsStrategicHolding(rival) || r.traded.Test(rival.id)) continue;
			const CollateralPreview preview = r.markets.PreviewPledge(lender, rival.id, free);
			if (preview.quote.refusal != DebtRefusal::None || preview.available_after <= best_available) continue;
			best = &rival;
			best_available = preview.available_after;
		}
		if (best == nullptr) continue;
		DirectorAction action{DirectorActionKind::Pledge, DirectorReason::PledgeForLimit, best->id, (best->held - best->pledged).base(), SharePrice{0}, Money{0},
				r.GetDebtRatio(r.GetTotalDebt())};
		action.lender = lender;
		r.Push(action);
		r.traded.Set(best->id);
		return;
	}
}

/**
 * Capital structure: borrow for the business when it needs it, else take capital back when cash piles up
 * (not while a tranche is still going to work, #DIRECTOR_BORROW_PACING_MONTHS) and pay down to the cycle's target; term out bank debt and refinance bonds while rates suit; end pledges
 * nothing needs; pledge investments when a bank's limit is short of the business's need (it borrows next month).
 * @param r The review.
 */
void ReviewCapitalStructure(DirectorReview &r)
{
	if (!r.credit.banking) return;
	BorrowForBusiness(r);
	if (r.decision.memory.months_since_borrowing > 0) {
		/* A tranche borrowed for the business gets the months it was given to go to work before its cash counts as idle (M2 review: it was repaid the month after, and drawn again). */
		if (r.decision.memory.months_since_borrowing >= DIRECTOR_BORROW_PACING_MONTHS) RepayIdleCash(r);
		Deleverage(r);
	}
	TermOutBankDebt(r);
	RefinanceBonds(r);
	ReleaseUnneededPledges(r);
	PledgeForNeed(r);
}
