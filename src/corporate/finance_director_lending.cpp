/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file finance_director_lending.cpp The director's loans between companies: the answers to the offers and
 * requests addressed to its company, the loans it offers rivals, and the loans it asks for.
 *
 * Idle cash earns nothing, so a cash-rich director lends it to sound rivals that have used their own credit,
 * a little cheaper than their bank: the rival takes it, the lender earns the rate. A borrower takes money that
 * it needs and that is cheaper than its banks', and refuses a loan from a holder whose claim could become
 * control in a restructuring. A raider lends to weak rivals because a default would turn its claim into their
 * shares. Every loan is within the lender's budget, its exposure to one borrower, and the system's own checks
 * (the quote).
 */

#include "../stdafx.h"
#include "company_loan_balance.h"
#include "finance_director_review.h"
#include "stock_calc.h"

#include "../safeguards.h"

/**
 * Get the rate a director offers a rival: a little below the rival's bank (so the rival takes it), never
 * below the base rate plus the lender's own margin; for a rival no bank lends to, the base rate plus the
 * lender's margin and #DIRECTOR_LOAN_NO_BANK_PREMIUM.
 * @param review The review of the lender.
 * @param borrower The rival.
 * @return The rate a year.
 */
BasisPoints GetLoanRateFor(const DirectorReview &review, const DirectorRival &borrower)
{
	const BasisPoints floor = review.credit.base_rate + review.credit_profile.lend_min_margin;
	if (borrower.bank_rate <= 0) return floor + DIRECTOR_LOAN_NO_BANK_PREMIUM;
	return std::max(borrower.bank_rate - DIRECTOR_LOAN_DISCOUNT_TO_BANK, floor);
}

/**
 * Get what the director may still lend in all this review: the personality's share of the own money, and
 * never more than the cash at hand beyond the reserve.
 * @param r The review.
 * @return The budget; zero when it does not lend.
 */
static Money GetLendingBudget(const DirectorReview &r)
{
	if (!r.credit.company_loans || r.IsDistressed()) return 0;
	const Money share = ApplyBasisPoints(std::max<Money>(r.budget.own, 0), r.credit_profile.lend_share, Rounding::Down);
	return std::min(share, std::max<Money>(r.budget.liquid, 0));
}

/**
 * Get what the director may still lend one borrower: #DIRECTOR_LOAN_EXPOSURE_SHARE of its own asset value,
 * less what the borrower owes it.
 * @param r The review.
 * @param borrower The borrower.
 * @return The room; zero or more.
 */
static Money GetExposureRoom(const DirectorReview &r, const DirectorRival &borrower)
{
	return std::max<Money>(ApplyBasisPoints(std::max<Money>(r.credit.asset_value, 0), DIRECTOR_LOAN_EXPOSURE_SHARE, Rounding::Down) - borrower.lent, 0);
}

/**
 * Check whether a rival is sound enough for the director to lend to: rated at least the personality's
 * weakest grade, in neither arrears nor the court, earning.
 * @param r The review.
 * @param borrower The rival.
 * @return True when sound.
 */
static bool IsSoundBorrower(const DirectorReview &r, const DirectorRival &borrower)
{
	if (borrower.grade == CreditGrade::End || borrower.grade > r.credit_profile.lend_min_grade) return false;
	return !borrower.in_arrears && borrower.rung == InsolvencyRung::Solvent && borrower.annual_earnings > 0;
}

/**
 * Check whether a rival is a weak borrower a raider lends to: rated from #DIRECTOR_PREDATORY_MAX_GRADE down to
 * #DIRECTOR_PREDATORY_MIN_GRADE, outside arrears and the court, listed (a restructuring converts claims into
 * listed shares), and of a kind the setting lets directors raid.
 * @param r The review.
 * @param borrower The rival.
 * @return True when a predatory loan is worth offering.
 */
static bool IsPrey(const DirectorReview &r, const DirectorRival &borrower)
{
	if (!r.credit_profile.predatory || !r.MayPrey()) return false;
	if (borrower.human && !r.aggression.raids_human_companies) return false;
	if (borrower.grade < DIRECTOR_PREDATORY_MAX_GRADE || borrower.grade > DIRECTOR_PREDATORY_MIN_GRADE) return false;
	return borrower.listed && !borrower.in_arrears && borrower.rung == InsolvencyRung::Solvent;
}

/**
 * Get the cheapest rate the company could borrow at from a bank now (other than the Crown's loan, which the
 * script AI manages): its alternative to a loan from a rival.
 * @param r The review.
 * @return The rate; zero when no bank lends.
 */
static BasisPoints GetOwnBankRate(const DirectorReview &r)
{
	BasisPoints best{0};
	for (const Lender lender : {Lender::UnionCommercial, Lender::MeridianCapital}) {
		const DirectorBank &bank = r.credit.banks[to_underlying(lender)];
		if (bank.draw_refusal != BankRefusal::None || bank.available <= 0) continue;
		if (best == 0 || bank.rate < best) best = bank.rate;
	}
	return best;
}

/**
 * Push an answer to an offer or a request.
 * @param r The review.
 * @param offer The offer.
 * @param accept Whether to accept it.
 * @param reason Why.
 * @param detail The figure behind the reason.
 */
static void Answer(DirectorReview &r, const DirectorLoanOffer &offer, bool accept, DirectorReason reason, BasisPoints detail)
{
	const Money principal = offer.terms.principal;
	const bool lends = !offer.by_lender;
	DirectorAction action{accept ? DirectorActionKind::AcceptLoan : DirectorActionKind::DeclineLoan, reason, offer.from, static_cast<int64_t>(principal), SharePrice{0},
			accept ? (lends ? -principal : principal) : Money{0}, detail};
	action.subject = offer.id;
	action.terms = offer.terms;
	r.Push(action);
	if (!accept) return;
	if (lends) {
		r.budget.own -= principal;
		r.budget.liquid -= principal;
	} else {
		r.budget.liquid += principal;
		r.budget.credit -= principal;
		r.borrowed += principal;
		r.decision.memory.months_since_borrowing = 0;
	}
}

/**
 * Get the bank debt a loan at a rate would refinance: what the company owes Union Commercial and Meridian
 * Capital at a rate at least #DIRECTOR_LOAN_REFINANCE_GAIN above it.
 * @param r The review.
 * @param rate The loan's rate.
 * @return The debt.
 */
static Money GetRefinanceableDebt(const DirectorReview &r, BasisPoints rate)
{
	Money debt = 0;
	for (const Lender lender : {Lender::UnionCommercial, Lender::MeridianCapital}) {
		if (r.credit.banks[to_underlying(lender)].rate >= rate + DIRECTOR_LOAN_REFINANCE_GAIN) debt += r.GetRepayableBankDebt(lender);
	}
	return debt;
}

/**
 * Repay bank debt dearer than a loan from a company with the loan's money, dearest first.
 * @param r The review.
 * @param amount The loan's principal.
 * @param rate The loan's rate.
 */
static void RefinanceBankDebt(DirectorReview &r, Money amount, BasisPoints rate)
{
	std::array<Lender, 2> lenders{Lender::MeridianCapital, Lender::UnionCommercial};
	if (r.credit.banks[to_underlying(Lender::UnionCommercial)].rate > r.credit.banks[to_underlying(Lender::MeridianCapital)].rate) std::swap(lenders[0], lenders[1]);
	for (const Lender lender : lenders) {
		if (r.credit.banks[to_underlying(lender)].rate < rate + DIRECTOR_LOAN_REFINANCE_GAIN) continue;
		const Money pay = std::min(amount, r.GetRepayableBankDebt(lender));
		if (pay <= 0) continue;
		r.Repay(lender, pay, DirectorReason::RepayRefinanced, r.credit.banks[to_underlying(lender)].rate);
		/* Paid with the loan just accepted (or the repayment before, which it paid): nothing without it. */
		r.decision.actions.back().funded_by_previous = true;
		amount -= pay;
	}
}

/**
 * Answer an offer of a loan to the company. It takes money that it needs (the business's need, or arrears to
 * cure) and that is cheaper than its banks' (any rate when no bank lends) within its debt ceiling, or money
 * that refinances dearer bank debt (GetRefinanceableDebt()), repaid at once; never with a strategic holding as
 * security, nor from a lender holding a stake that a default could turn into control
 * (#DIRECTOR_LOAN_CONTROL_RISK_STAKE, for a loan of #DIRECTOR_LOAN_CONTROL_RISK_SIZE of the company's market
 * value). Everything else is declined, with the reason.
 * @param r The review.
 * @param offer The offer.
 * @param need What the company needs borrowed.
 */
static void AnswerOffer(DirectorReview &r, const DirectorLoanOffer &offer, Money &need)
{
	const CompanyLoanTerms &terms = offer.terms;
	if (offer.accept_refusal != DebtRefusal::None) return Answer(r, offer, false, DirectorReason::DeclineRefused, terms.rate);
	const bool needed = need > 0 && terms.principal <= need + r.finances.reserve;
	const bool refinances = !r.IsDistressed() && terms.principal <= GetRefinanceableDebt(r, terms.rate);
	if (!needed && !refinances) return Answer(r, offer, false, DirectorReason::DeclineUnneeded, terms.rate);
	const BasisPoints bank = GetOwnBankRate(r);
	if (!refinances && bank > 0 && terms.rate >= bank) return Answer(r, offer, false, DirectorReason::DeclineTooDear, terms.rate);
	if (!refinances && terms.principal > r.budget.credit && !r.IsDistressed()) return Answer(r, offer, false, DirectorReason::DeclineTooDear, terms.rate);
	if (offer.from < MAX_COMPANIES) {
		const BasisPoints stake = GetStakeShare(r.own.held_by[offer.from.base()], r.own.total_shares);
		const Money market_value = GetSharesValue(r.own.total_shares, r.own.price, Rounding::Down);
		if (stake >= DIRECTOR_LOAN_CONTROL_RISK_STAKE && terms.principal >= ApplyBasisPoints(market_value, DIRECTOR_LOAN_CONTROL_RISK_SIZE, Rounding::Down)) {
			return Answer(r, offer, false, DirectorReason::DeclineControlRisk, stake);
		}
	}
	if (terms.security.IsValid()) {
		const DirectorRival *issuer = r.FindRival(terms.security.issuer);
		if (issuer == nullptr || r.IsStrategicHolding(*issuer)) return Answer(r, offer, false, DirectorReason::DeclineControlRisk, terms.rate);
	}
	Answer(r, offer, true, DirectorReason::AcceptOffer, terms.rate);
	if (refinances && !needed) {
		RefinanceBankDebt(r, terms.principal, terms.rate);
	} else {
		need -= terms.principal;
	}
}

/**
 * Answer a request for a loan from the company. A lender accepts a sound borrower (IsSoundBorrower()) at a
 * rate of at least the base rate plus its margin, within its lending budget and its exposure to the borrower;
 * a raider also lends to prey (IsPrey()). Everything else is declined, with the reason.
 * @param r The review.
 * @param offer The request.
 * @param budget The lending budget left.
 */
static void AnswerRequest(DirectorReview &r, const DirectorLoanOffer &offer, Money &budget)
{
	const CompanyLoanTerms &terms = offer.terms;
	if (offer.accept_refusal != DebtRefusal::None) return Answer(r, offer, false, DirectorReason::DeclineRefused, terms.rate);
	const DirectorRival *borrower = r.FindRival(offer.from);
	if (borrower == nullptr) return Answer(r, offer, false, DirectorReason::DeclineUnsound, terms.rate);
	const bool prey = IsPrey(r, *borrower);
	Money available = budget;
	if (prey) available = std::max(available, std::min(ApplyBasisPoints(std::max<Money>(r.budget.own, 0), r.aggression.raid_budget_share, Rounding::Down), std::max<Money>(r.budget.liquid, 0)));
	if (r.IsDistressed() || available <= 0 || terms.principal > available) return Answer(r, offer, false, DirectorReason::DeclineNoBudget, terms.rate);
	if (!prey && !IsSoundBorrower(r, *borrower)) return Answer(r, offer, false, DirectorReason::DeclineUnsound, terms.rate);
	if (terms.rate < r.credit.base_rate + r.credit_profile.lend_min_margin) return Answer(r, offer, false, DirectorReason::DeclineUnsound, terms.rate);
	if (!prey && terms.principal > GetExposureRoom(r, *borrower)) return Answer(r, offer, false, DirectorReason::DeclineUnsound, terms.rate);
	Answer(r, offer, true, DirectorReason::AcceptRequest, terms.rate);
	budget = std::max<Money>(budget - terms.principal, 0);
}

/**
 * Answers: every offer and request addressed to the company is answered at its monthly review, in the order
 * of the offers (an answer is fairer to the proposer than letting it lapse). In distress the company may take
 * a loan that helps, but lends nothing.
 * @param r The review.
 */
void ReviewLoanAnswers(DirectorReview &r)
{
	Money need = r.IsDistressed() ? std::max<Money>(r.credit.distress.arrears - std::max<Money>(r.own.cash - r.own.escrow, 0), 0) : GetBusinessNeed(r);
	Money budget = GetLendingBudget(r);
	for (const DirectorLoanOffer &offer : r.credit.offers) {
		if (offer.to != r.own.id) continue;
		if (offer.by_lender) {
			AnswerOffer(r, offer, need);
		} else {
			AnswerRequest(r, offer, budget);
		}
	}
}

/**
 * Check whether the director may propose a loan to a company now: it has no offer or request open with it,
 * and it did not propose to it last within #DIRECTOR_LOAN_REPEAT_MONTHS (the company answered; asking again
 * at once would only hear the same answer).
 * @param r The review.
 * @param company The company.
 * @return True when it may.
 */
static bool MayProposeTo(const DirectorReview &r, CompanyID company)
{
	for (const DirectorLoanOffer &offer : r.credit.offers) {
		if (offer.from == r.own.id && offer.to == company) return false;
	}
	return company != r.decision.memory.loan_offer_to || r.decision.memory.months_since_loan_offer >= DIRECTOR_LOAN_REPEAT_MONTHS;
}

/**
 * Push an offer or a request when the system accepts it.
 * @param r The review.
 * @param kind An offer or a request.
 * @param reason Why.
 * @param counterparty The borrower (offer) or the lender (request).
 * @param terms The terms.
 * @return True when pushed.
 */
static bool Propose(DirectorReview &r, DirectorActionKind kind, DirectorReason reason, CompanyID counterparty, const CompanyLoanTerms &terms)
{
	const CompanyLoanAction action_kind = kind == DirectorActionKind::OfferLoan ? CompanyLoanAction::Offer : CompanyLoanAction::Request;
	if (!r.markets.QuoteLoan(action_kind, counterparty, 0, terms).IsAllowed()) return false;
	DirectorAction action{kind, reason, counterparty, static_cast<int64_t>(terms.principal), SharePrice{0}, Money{0}, terms.rate};
	action.terms = terms;
	r.Push(action);
	r.decision.memory.months_since_loan_offer = 0;
	r.decision.memory.loan_offer_to = counterparty;
	if (kind == DirectorActionKind::OfferLoan) {
		/* The money must be there when the borrower accepts: it is committed from now on. */
		r.budget.own -= terms.principal;
		r.budget.liquid -= terms.principal;
	}
	return true;
}

/**
 * Get what a rival would take of a loan at a rate, as far as a lender can tell from outside (the borrower's
 * own rule is AnswerOffer()): a Crown-sized tranche when it has used its own credit (its Crown loan nearly all
 * drawn, its cash below the reserve a director keeps at the least), or its bank debt when the rate undercuts
 * every bank it owes by #DIRECTOR_LOAN_REFINANCE_GAIN, so the loan refinances it.
 * @param rival The rival.
 * @param rate The loan's rate.
 * @return The amount; zero when it would take none.
 */
static Money GetRivalCreditNeed(const DirectorRival &rival, BasisPoints rate)
{
	const Money reserve = ApplyBasisPoints(rival.max_loan, DIRECTOR_RESERVE_MAX_LOAN_SHARE, Rounding::Up);
	const bool used_credit = rival.crown_loan >= ApplyBasisPoints(rival.max_loan, DIRECTOR_RIVAL_CROWN_USED_SHARE, Rounding::Up) && rival.cash < reserve;
	const bool refinances = rival.debt_rate > 0 && rival.debt_rate >= rate + DIRECTOR_LOAN_REFINANCE_GAIN;
	return std::max(used_credit ? rival.max_loan : Money{0}, refinances ? rival.bank_debt : Money{0});
}

/**
 * Get what a rival's free shares of a third company would secure (GatherRivalSecurity()): their value at
 * the settled price over #DIRECTOR_SECURITY_COVER.
 * @param rival The rival.
 * @return The most a loan against them may lend; zero without security.
 */
static Money GetSecuredLimit(const DirectorRival &rival)
{
	if (rival.security_issuer == CompanyID::Invalid() || rival.security_free <= 0) return 0;
	return MulDivSaturating(static_cast<int64_t>(GetSharesValue(rival.security_free, rival.security_price, Rounding::Down)), BASIS_POINTS_PER_UNIT, DIRECTOR_SECURITY_COVER.base(), Rounding::Down);
}

/**
 * Check whether a rival rated below the lender's grade may borrow against security: at least
 * #DIRECTOR_SECURED_MIN_GRADE, in neither arrears nor the court, earning, with free shares to pledge.
 * @param r The review.
 * @param borrower The rival.
 * @return True when a secured loan may be offered.
 */
static bool MayBorrowSecured(const DirectorReview &r, const DirectorRival &borrower)
{
	if (borrower.grade == CreditGrade::End || borrower.grade <= r.credit_profile.lend_min_grade || borrower.grade > DIRECTOR_SECURED_MIN_GRADE) return false;
	return !borrower.in_arrears && borrower.rung == InsolvencyRung::Solvent && borrower.annual_earnings > 0 && GetSecuredLimit(borrower) >= Money{COMPANY_LOAN_MIN_PRINCIPAL};
}

/**
 * Offer idle cash to a rival that would take it (GetRivalCreditNeed()): unsecured to a sound one
 * (IsSoundBorrower()), against shares it holds to one rated below the lender's grade (MayBorrowSecured(); on
 * a default they are auctioned for the lender). The best-rated first, then the one earning most. What it could
 * use, a little cheaper than the rival's bank, for #DIRECTOR_LOAN_TERM_MONTHS, within the lending budget, the
 * exposure to it and the security's value. Only a cash-rich lender (#DIRECTOR_LENDER_MIN_RESERVES) lends unasked.
 * @param r The review.
 * @return True when an offer is made.
 */
static bool OfferToSoundRival(DirectorReview &r)
{
	const Money budget = GetLendingBudget(r);
	if (budget <= 0 || r.finances.spare < Money{MulDivSaturating(static_cast<int64_t>(r.finances.reserve), DIRECTOR_LENDER_MIN_RESERVES, 1, Rounding::Up)}) return false;
	const DirectorRival *best = nullptr;
	for (const DirectorRival &rival : r.snapshot.rivals) {
		if ((!IsSoundBorrower(r, rival) && !MayBorrowSecured(r, rival)) || !MayProposeTo(r, rival.id)) continue;
		if (GetRivalCreditNeed(rival, GetLoanRateFor(r, rival)) < Money{COMPANY_LOAN_MIN_PRINCIPAL}) continue;
		if (GetExposureRoom(r, rival) < Money{COMPANY_LOAN_MIN_PRINCIPAL}) continue;
		if (best == nullptr || rival.grade < best->grade || (rival.grade == best->grade && rival.annual_earnings > best->annual_earnings)) best = &rival;
	}
	if (best == nullptr) return false;
	CompanyLoanTerms terms;
	terms.rate = GetLoanRateFor(r, *best);
	terms.principal = std::min({GetRivalCreditNeed(*best, terms.rate), budget, GetExposureRoom(r, *best)});
	terms.term_months = DIRECTOR_LOAN_TERM_MONTHS;
	const bool secured = !IsSoundBorrower(r, *best);
	if (secured) {
		terms.principal = std::min(terms.principal, GetSecuredLimit(*best));
		const Money cover = ApplyBasisPoints(terms.principal, DIRECTOR_SECURITY_COVER, Rounding::Up);
		const int64_t shares = MulDivSaturating(static_cast<int64_t>(cover), SHARE_PRICE_SCALE, std::max<int64_t>(best->security_price.base(), 1), Rounding::Up);
		terms.security = AssetRef{AssetKind::Shares, best->security_issuer, std::min(shares, best->security_free.base())};
	}
	if (terms.principal < Money{COMPANY_LOAN_MIN_PRINCIPAL}) return false;
	return Propose(r, DirectorActionKind::OfferLoan, secured ? DirectorReason::OfferSecured : DirectorReason::OfferToRival, best->id, terms);
}

/**
 * A raider offers a weak rival (IsPrey()) a large unsecured loan, a little cheaper than the rival's dear
 * bank money: should the rival default, the court converts the claim into its shares. As much as the rival
 * would take (GetRivalCreditNeed()), at most #DIRECTOR_PREDATORY_LOAN_SHARE of its market value, out of the
 * raid budget.
 * @param r The review.
 * @return True when an offer is made.
 */
static bool OfferToWeakRival(DirectorReview &r)
{
	if (!r.credit.company_loans || r.IsDistressed()) return false;
	const Money budget = std::min(ApplyBasisPoints(std::max<Money>(r.budget.own, 0), r.aggression.raid_budget_share, Rounding::Down), std::max<Money>(r.budget.liquid, 0));
	if (budget < Money{COMPANY_LOAN_MIN_PRINCIPAL}) return false;
	for (const DirectorRival &rival : r.snapshot.rivals) {
		if (!IsPrey(r, rival) || !MayProposeTo(r, rival.id)) continue;
		const Money market_value = GetSharesValue(rival.total_shares, rival.price, Rounding::Down);
		const Money room = ApplyBasisPoints(market_value, DIRECTOR_PREDATORY_LOAN_SHARE, Rounding::Down) - rival.lent;
		CompanyLoanTerms terms;
		terms.rate = std::max(GetLoanRateFor(r, rival), r.credit.base_rate + r.credit_profile.lend_min_margin);
		terms.principal = std::min({budget, room, GetRivalCreditNeed(rival, terms.rate)});
		if (terms.principal < Money{COMPANY_LOAN_MIN_PRINCIPAL}) continue;
		terms.term_months = DIRECTOR_LOAN_TERM_MONTHS;
		if (Propose(r, DirectorActionKind::OfferLoan, DirectorReason::OfferToWeakRival, rival.id, terms)) return true;
	}
	return false;
}

/**
 * Get what a raid needs borrowed that its own money does not pay: the toehold in the raid's target (the
 * stake from which a tender offer may be launched), for a personality that borrows for raids.
 * @param r The review.
 * @return The amount; zero when none.
 */
static Money GetDealNeed(const DirectorReview &r)
{
	if (!r.credit_profile.borrows_for_raids || !r.MayPrey()) return 0;
	const DirectorRival *target = r.FindRival(r.decision.memory.raid_target);
	if (target == nullptr || target->toehold_cost <= 0) return 0;
	const Money own_money = ApplyBasisPoints(std::max<Money>(r.budget.own, 0), r.aggression.raid_budget_share, Rounding::Down);
	return std::min(std::max<Money>(target->toehold_cost - own_money, 0), r.budget.credit);
}

/**
 * Ask a rival for the money the business needs and no bank lends (the capital module left it in
 * DirectorReview::business_need), or that a raid needs (GetDealNeed()): the AI rival with the most cash
 * beyond its debt, at least twice the loan, at a rate a little below the company's own bank (or the base
 * rate plus #DIRECTOR_LOAN_REQUEST_MARGIN when no bank lends), for #DIRECTOR_LOAN_TERM_MONTHS, unsecured.
 * @param r The review.
 * @return True when a request is made.
 */
static bool AskForLoan(DirectorReview &r)
{
	const bool for_deal = r.business_need <= 0;
	const Money need = for_deal ? GetDealNeed(r) : r.business_need;
	if (!r.credit.company_loans || need < Money{COMPANY_LOAN_MIN_PRINCIPAL} || need > r.budget.credit) return false;
	const DirectorRival *best = nullptr;
	for (const DirectorRival &rival : r.snapshot.rivals) {
		if (rival.human || rival.in_arrears || rival.rung != InsolvencyRung::Solvent || !MayProposeTo(r, rival.id)) continue;
		if (rival.cash - rival.loan < need * 2) continue;
		if (best == nullptr || rival.cash - rival.loan > best->cash - best->loan) best = &rival;
	}
	if (best == nullptr) return false;
	CompanyLoanTerms terms;
	terms.principal = need;
	const BasisPoints bank = GetOwnBankRate(r);
	terms.rate = bank > 0 ? std::max(bank - DIRECTOR_LOAN_DISCOUNT_TO_BANK, r.credit.base_rate) : r.credit.base_rate + DIRECTOR_LOAN_REQUEST_MARGIN;
	terms.term_months = DIRECTOR_LOAN_TERM_MONTHS;
	return Propose(r, DirectorActionKind::RequestLoan, for_deal ? DirectorReason::AskForDealLoan : DirectorReason::AskForLoan, best->id, terms);
}

/**
 * Lending: at most one offer or request every #DIRECTOR_LOAN_OFFER_INTERVAL_MONTHS. A company that needs
 * money no bank lends asks for it; a cash-rich lender offers its idle cash to a sound rival; a raider offers
 * a weak rival a loan it may not repay.
 * @param r The review.
 */
void ReviewLending(DirectorReview &r)
{
	if (!r.credit.banking || !r.credit.company_loans || r.decision.memory.months_since_loan_offer < DIRECTOR_LOAN_OFFER_INTERVAL_MONTHS) return;
	if (AskForLoan(r)) return;
	if (r.credit_profile.lend_share > 0 && OfferToSoundRival(r)) return;
	OfferToWeakRival(r);
}
