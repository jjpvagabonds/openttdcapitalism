/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_finance_director_fixture.h What the finance director's tests share: snapshots of a healthy
 * company and its rivals, a credit position, the markets priced with the systems' own formulas for the
 * snapshot's companies (the director prices nothing itself), and the check that a decision keeps every
 * promise of the director.
 */

#ifndef CORPORATE_FINANCE_DIRECTOR_FIXTURE_H
#define CORPORATE_FINANCE_DIRECTOR_FIXTURE_H

#include "../3rdparty/catch2/catch.hpp"

#include "../corporate/company_loan_balance.h"
#include "../corporate/finance_director_calc.h"
#include "../corporate/finance_director_log.h"
#include "../corporate/stock_calc.h"
#include "../corporate/tender_calc.h"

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
inline DirectorOwnCompany MakeOwn()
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
inline void MakeUnlisted(DirectorOwnCompany &own)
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
inline Money EstimateToeholdCost(const DirectorRival &rival)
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
inline DirectorRival MakeRival(CompanyID id)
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
	rival.max_loan = 300'000;
	rival.buy_max = 1'000;
	rival.toehold_cost = EstimateToeholdCost(rival);
	rival.grade = CreditGrade::A;
	return rival;
}

/**
 * A snapshot of a healthy listed company without rivals, outside a board meeting, without banking.
 * @param personality The director's personality.
 * @return The snapshot.
 */
inline DirectorSnapshot MakeSnapshot(DirectorPersonality personality)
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
 * Switch banking on for a snapshot: an AA company with an asset value of £10M, earning £1.2M before interest
 * on £3M of vehicles; the Crown lends its maximum loan, the Union £3M at 6 %, Meridian £5M at 9 % with its
 * covenants far away; bonds of every term are on offer at 4.5 / 5 / 5.5 %; the base rate is 4 %.
 * @param snapshot The snapshot to change.
 */
inline void EnableBanking(DirectorSnapshot &snapshot)
{
	DirectorCredit &credit = snapshot.credit;
	credit.banking = true;
	credit.company_loans = true;
	credit.tenders = true;
	credit.base_rate = BasisPoints{400};
	credit.grade = CreditGrade::AA;
	credit.asset_value = 10'000'000;
	credit.ebit = 1'200'000;
	credit.vehicles = 3'000'000;
	credit.annual_interest = 0;
	DirectorBank &crown = credit.banks[to_underlying(Lender::CrownSavings)];
	crown.draw_refusal = BankRefusal::None;
	crown.drawn = 0;
	crown.available = snapshot.own.max_loan;
	crown.rate = BasisPoints{150};
	DirectorBank &union_bank = credit.banks[to_underlying(Lender::UnionCommercial)];
	union_bank.draw_refusal = BankRefusal::None;
	union_bank.available = 3'000'000;
	union_bank.rate = BasisPoints{600};
	DirectorBank &meridian = credit.banks[to_underlying(Lender::MeridianCapital)];
	meridian.draw_refusal = BankRefusal::None;
	meridian.available = 5'000'000;
	meridian.rate = BasisPoints{900};
	meridian.covenants = true;
	meridian.covenant_grade_headroom = 5;
	meridian.covenant_debt_headroom = 5'000'000;
	for (size_t i = 0; i < BOND_TERM_COUNT; i++) {
		credit.bond_terms[i] = {BOND_TERMS_YEARS[i], snapshot.own.listed ? DebtRefusal::None : DebtRefusal::NotListed, BasisPoints{450 + 50 * static_cast<int32_t>(i)}, BOND_MIN_FACE, 4'000'000};
	}
}

/**
 * Give the director's company debt: the Crown loan at its maximum, and loans of the Union and Meridian.
 * @param snapshot The snapshot to change.
 * @param union_debt What it owes the Union.
 * @param meridian_debt What it owes Meridian.
 */
inline void SetDebt(DirectorSnapshot &snapshot, Money union_debt, Money meridian_debt)
{
	DirectorCredit &credit = snapshot.credit;
	credit.banks[to_underlying(Lender::CrownSavings)].drawn = snapshot.own.max_loan;
	credit.banks[to_underlying(Lender::CrownSavings)].available = 0;
	credit.banks[to_underlying(Lender::UnionCommercial)].drawn = union_debt;
	credit.banks[to_underlying(Lender::MeridianCapital)].drawn = meridian_debt;
	snapshot.own.loan = snapshot.own.max_loan + union_debt + meridian_debt;
}

/**
 * The markets as the tests price them: the exchange's, the banks' and the tender book's own formulas
 * applied to the snapshot's companies, with no price impact left from earlier trades this month. The fair
 * equity of a company is its fair value times its shares.
 */
class TestMarkets : public DirectorMarkets {
public:
	/**
	 * Price for a snapshot.
	 * @param snapshot The snapshot; must outlive the markets.
	 * @param price_factor A factor on every trade's price, to check that the director's figures come from here.
	 */
	explicit TestMarkets(const DirectorSnapshot &snapshot, BasisPoints price_factor = BASIS_POINTS_FULL) : snapshot(snapshot), price_factor(price_factor) {}

	StockQuote QuoteTrade(StockTradeAction action, CompanyID issuer, ShareCount shares) const override
	{
		const DirectorRival *rival = this->Find(issuer);
		if (rival == nullptr || !rival->listed) return StockQuote::Refused(StockRefusal::NotListed);
		const bool buy = action == StockTradeAction::Buy;
		if (shares <= 0) return StockQuote::Refused(StockRefusal::InvalidAmount);
		if (buy && shares > rival->public_float) return StockQuote::Refused(StockRefusal::NotEnoughFloat);
		if (buy && shares.base() > rival->buy_max) return StockQuote::Refused(StockRefusal::MonthlyVolumeExceeded);
		if (!buy && (shares > rival->held - rival->pledged || shares.base() > rival->sell_max)) return StockQuote::Refused(StockRefusal::NotEnoughShares);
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

	BankPreview PreviewBank(Lender lender, BankAction action, Money amount) const override
	{
		BankPreview preview;
		if (!this->snapshot.credit.banking) {
			preview.quote = BankQuote::Refused(BankRefusal::BankingDisabled);
			return preview;
		}
		const DirectorBank &bank = this->snapshot.credit.banks[to_underlying(lender)];
		if (amount <= 0) {
			preview.quote = BankQuote::Refused(BankRefusal::InvalidAmount);
		} else if (action == BankAction::Draw) {
			if (bank.draw_refusal != BankRefusal::None) {
				preview.quote = BankQuote::Refused(bank.draw_refusal);
			} else if (amount > bank.available) {
				preview.quote = BankQuote::Refused(BankRefusal::AboveLimit);
			}
		} else if (amount > bank.drawn) {
			preview.quote = BankQuote::Refused(BankRefusal::RepayTooMuch);
		}
		if (!preview.quote.IsAllowed()) return preview;
		preview.quote.amount = amount;
		preview.quote.cash = action == BankAction::Draw ? amount : -amount;
		preview.quote.rate = bank.rate;
		preview.grade_after = this->snapshot.credit.grade;
		return preview;
	}

	BondPreview PreviewBondIssue(uint8_t years, Money face) const override
	{
		BondPreview preview;
		for (const DirectorBondTerm &term : this->snapshot.credit.bond_terms) {
			if (term.years != years) continue;
			if (term.refusal != DebtRefusal::None) {
				preview.quote = BondQuote::Refused(term.refusal);
			} else if (face < term.min_face) {
				preview.quote = BondQuote::Refused(DebtRefusal::BelowMinimum);
			} else if (face > term.max_face) {
				preview.quote = BondQuote::Refused(DebtRefusal::AboveLeverageCap);
			} else {
				preview.quote.face = face;
				preview.quote.fee = ApplyBasisPoints(face, BOND_UNDERWRITING_FEE, Rounding::Up);
				preview.quote.cash = face - preview.quote.fee;
				preview.quote.coupon.total = term.coupon;
				preview.grade_after = this->snapshot.credit.grade;
			}
			return preview;
		}
		preview.quote = BondQuote::Refused(DebtRefusal::InvalidTerm);
		return preview;
	}

	CompanyLoanQuote QuoteLoan(CompanyLoanAction action, CompanyID counterparty, uint32_t subject, const CompanyLoanTerms &terms) const override
	{
		if (!this->snapshot.credit.banking) return CompanyLoanQuote::Refused(DebtRefusal::BankingDisabled);
		const bool makes_a_loan = action == CompanyLoanAction::Offer || action == CompanyLoanAction::Request;
		if (makes_a_loan && !this->snapshot.credit.company_loans) return CompanyLoanQuote::Refused(DebtRefusal::CompanyLoansDisabled);
		if (makes_a_loan && terms.principal < Money{COMPANY_LOAN_MIN_PRINCIPAL}) return CompanyLoanQuote::Refused(DebtRefusal::BelowMinimum);
		if (makes_a_loan && (terms.rate < this->snapshot.credit.base_rate || terms.rate > this->snapshot.credit.base_rate + COMPANY_LOAN_MAX_MARGIN)) return CompanyLoanQuote::Refused(DebtRefusal::InvalidRate);
		CompanyLoanQuote quote;
		quote.terms = terms;
		quote.lender = action == CompanyLoanAction::Offer ? SELF : counterparty;
		quote.borrower = action == CompanyLoanAction::Offer ? counterparty : SELF;
		quote.amount = action == CompanyLoanAction::Repay ? terms.principal : Money{0};
		quote.cash = action == CompanyLoanAction::Repay ? -terms.principal : Money{0};
		(void)subject;
		return quote;
	}

	CollateralPreview PreviewPledge(Lender lender, CompanyID issuer, ShareCount shares) const override
	{
		CollateralPreview preview;
		const DirectorRival *rival = this->Find(issuer);
		if (lender == Lender::CrownSavings || rival == nullptr || shares > rival->held - rival->pledged) {
			preview.quote.refusal = lender == Lender::CrownSavings ? DebtRefusal::NoPledgesTaken : DebtRefusal::NotEnoughFreeAssets;
			return preview;
		}
		const BasisPoints advance{lender == Lender::UnionCommercial ? 5'000 : 6'000};
		preview.available_after = this->snapshot.credit.banks[to_underlying(lender)].available + ApplyBasisPoints(GetSharesValue(shares, rival->price, Rounding::Down), advance, Rounding::Down);
		return preview;
	}

	TenderPreview PreviewTender(const TenderRequest &request) const override
	{
		TenderPreview preview;
		TenderQuote &quote = preview.quote;
		const DirectorTenderOffer *offer = nullptr;
		for (const DirectorTenderOffer &open : this->snapshot.credit.tenders_open) {
			if (open.id == request.offer) offer = &open;
		}
		const CompanyID target = request.action == TenderAction::Launch ? request.target : (offer != nullptr ? offer->target : CompanyID::Invalid());
		const DirectorRival *rival = this->Find(target);
		if (!this->snapshot.credit.tenders || rival == nullptr || !rival->listed) return {TenderQuote::Refused(TenderRefusal::NotListed)};
		if (request.action == TenderAction::Launch && rival->cooling_off) return {TenderQuote::Refused(TenderRefusal::CoolingOff)};
		if (request.action == TenderAction::Launch && !rival->in_play && GetStakeLevel(rival->held, rival->total_shares) < StakeLevel::Tender) return {TenderQuote::Refused(TenderRefusal::StakeTooSmall)};
		SharePrice best_rival{0};
		for (const DirectorTenderOffer &open : this->snapshot.credit.tenders_open) {
			if (open.target == target && open.bidder != SELF) best_rival = std::max(best_rival, open.price);
		}
		if (offer != nullptr) best_rival = std::max(best_rival, offer->price);
		quote.market_price = rival->price;
		quote.best_rival_price = best_rival;
		quote.min_price = GetTenderMinimumPrice(rival->price, best_rival);
		quote.available = rival->total_shares - rival->founder_shares - rival->held;
		quote.shares = request.shares;
		if (request.price < quote.min_price) {
			quote.refusal = TenderRefusal::PriceTooLow;
			return preview;
		}
		if (request.shares > quote.available) {
			quote.refusal = TenderRefusal::TooManyShares;
			return preview;
		}
		if (request.shares < GetTenderMinimumSought(rival->total_shares, quote.available)) {
			quote.refusal = TenderRefusal::TooFewShares;
			return preview;
		}
		if (!IsTenderConditionReachable(rival->held, request.shares, rival->total_shares, request.condition)) {
			quote.refusal = TenderRefusal::ConditionUnreachable;
			return preview;
		}
		quote.consideration = GetTenderConsideration(request.price, request.shares);
		const Money escrow_before = offer != nullptr ? GetTenderConsideration(offer->price, offer->sought) : Money{0};
		quote.escrow_added = quote.consideration - escrow_before;
		quote.fee = GetTenderAdviserFee(quote.escrow_added);
		if (request.lender != Lender::End) {
			const BasisPoints advance{request.lender == Lender::UnionCommercial ? 5'000 : 6'000};
			const DirectorBank &bank = this->snapshot.credit.banks[to_underlying(request.lender)];
			quote.borrow_limit = bank.draw_refusal == BankRefusal::None ? bank.available + ApplyBasisPoints(GetSharesValue(request.shares, rival->price, Rounding::Down), advance, Rounding::Down) : Money{0};
			if (request.borrow > quote.borrow_limit) {
				quote.refusal = TenderRefusal::FinancingRefused;
				return preview;
			}
		}
		quote.borrow = request.borrow;
		quote.cash_needed = quote.escrow_added + quote.fee - request.borrow;
		quote.cash_available = this->snapshot.own.cash - this->snapshot.own.escrow;
		if (quote.cash_available < quote.cash_needed) {
			quote.refusal = TenderRefusal::NotEnoughCash;
			return preview;
		}
		TenderAcceptanceInputs acceptance;
		acceptance.offer_price = request.price;
		acceptance.market_price = rival->price;
		acceptance.fair_value = rival->fair_value;
		preview.acceptance = EstimatePublicAcceptance(acceptance);
		TenderOutcomeInputs outcome;
		outcome.public_float = rival->public_float;
		outcome.held = rival->held;
		outcome.total_shares = rival->total_shares;
		outcome.sought = request.shares;
		outcome.condition = request.condition;
		outcome.expected = GetPublicAcceptance(acceptance);
		preview.success_chance = GetTenderSuccessChance(outcome);
		return preview;
	}

private:
	const DirectorSnapshot &snapshot; ///< The snapshot whose companies are priced.
	BasisPoints price_factor; ///< Factor on every trade's price.

	/**
	 * Find a company of the snapshot.
	 * @param id The company.
	 * @return The company, or nullptr.
	 */
	const DirectorRival *Find(CompanyID id) const
	{
		for (const DirectorRival &r : this->snapshot.rivals) {
			if (r.id == id) return &r;
		}
		return nullptr;
	}
};

/** The tests of the exchange's rules call the markets by their old name. */
using TestExchange = TestMarkets;

/**
 * Find the actions of a kind.
 * @param decision The decision.
 * @param kind The kind.
 * @return The actions of that kind, in order.
 */
inline std::vector<DirectorAction> Find(const DirectorDecision &decision, DirectorActionKind kind)
{
	std::vector<DirectorAction> found;
	for (const DirectorAction &action : decision.actions) {
		if (action.kind == kind) found.push_back(action);
	}
	return found;
}

/**
 * Find the actions taken for a reason.
 * @param decision The decision.
 * @param reason The reason.
 * @return The actions, in order.
 */
inline std::vector<DirectorAction> FindReason(const DirectorDecision &decision, DirectorReason reason)
{
	std::vector<DirectorAction> found;
	for (const DirectorAction &action : decision.actions) {
		if (action.reason == reason) found.push_back(action);
	}
	return found;
}

/**
 * Get the own money a discretionary action commits: purchases, buybacks, mergers, bids, loans made, the own
 * part of a tender offer, a company bought.
 * @param action The action.
 * @return The money; zero for an action that commits none.
 */
inline Money GetCommittedMoney(const DirectorAction &action)
{
	switch (action.kind) {
		case DirectorActionKind::Buy:
		case DirectorActionKind::Buyback:
		case DirectorActionKind::Merge:
		case DirectorActionKind::Bid:
		case DirectorActionKind::LaunchTender:
		case DirectorActionKind::RaiseTender:
		case DirectorActionKind::BuyCompany:
			return std::max<Money>(-action.cash, 0);
		case DirectorActionKind::OfferLoan:
			return action.terms.principal;
		case DirectorActionKind::AcceptLoan:
			return action.reason == DirectorReason::AcceptRequest ? action.terms.principal : Money{0};
		default:
			return 0;
	}
}

/**
 * Check that a decision keeps every promise of the director: it spends no more own money than the spare cash
 * (purchases, buybacks, mergers, bids, loans, offers, plus the next dividend) and what it borrowed for a deal;
 * it never pays out of the reserve or the escrow except to cure arrears; it never takes the debt above its
 * personality's ceiling; in distress it takes no discretionary action; passive directors never prey; and every
 * action is within what the systems accept according to the snapshot (the ranges, and the markets' own quotes
 * of draws, bonds, loans offered or asked for, pledges, bids and tender offers).
 * @param snapshot What the director saw.
 * @param decision What it decided.
 */
inline void CheckDecisionIsSound(const DirectorSnapshot &snapshot, const DirectorDecision &decision)
{
	const DirectorFinances finances = AssessDirectorFinances(snapshot.own);
	SharePrice dividend = snapshot.own.dividend_per_share;
	Money spent = 0;
	Money borrowed_for_deals = 0;
	Money debt = snapshot.own.loan;
	Money liquid = finances.liquid;
	CompanyMask traded{};
	int buybacks = 0;
	const bool distressed = snapshot.own.arrears > 0 || snapshot.credit.distress.rung != InsolvencyRung::Solvent;
	Money merged_assets = 0;
	for (const DirectorAuction &lot : snapshot.credit.auctions) liquid -= lot.own_bid;
	for (const DirectorLoanOffer &offer : snapshot.credit.offers) {
		if (offer.from == snapshot.own.id && offer.by_lender) liquid -= offer.terms.principal;
	}
	const Money liquid_start = liquid;
	const TestMarkets markets(snapshot);
	std::string all;
	for (const DirectorAction &action : decision.actions) all += fmt::format("\n  {} (cash {})", DescribeDirectorAction(action, snapshot), static_cast<int64_t>(action.cash));
	INFO("decision:" << all);
	const bool files = !decision.actions.empty() && decision.actions.back().kind == DirectorActionKind::File;
	for (size_t i = 0; i < decision.actions.size(); i++) {
		const DirectorAction &action = decision.actions[i];
		INFO("action " << i << ": " << DescribeDirectorAction(action, snapshot));
		const DirectorRival *rival = nullptr;
		for (const DirectorRival &r : snapshot.rivals) {
			if (r.id == action.other) rival = &r;
		}
		if (distressed) CHECK_FALSE(IsDirectorActionDiscretionary(action));
		if (snapshot.aggression == DirectorAggression::Passive) CHECK_FALSE(IsDirectorActionPredatory(action));
		spent += GetCommittedMoney(action);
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
				/* A raid on borrowed money pays with cash it would otherwise repay: debt kept for the deal, like a draw. */
				CHECK(action.borrow >= 0);
				if (action.borrow > 0) CHECK((action.reason == DirectorReason::BuyTowardsControl || action.reason == DirectorReason::BuyToehold));
				borrowed_for_deals += action.borrow;
				break;
			case DirectorActionKind::Sell:
				REQUIRE(rival != nullptr);
				CHECK(action.amount > 0);
				CHECK(action.amount <= std::min((rival->held - rival->pledged).base(), rival->sell_max));
				CHECK_FALSE(traded.Test(action.other));
				traded.Set(action.other);
				break;
			case DirectorActionKind::Merge:
				REQUIRE(rival != nullptr);
				CHECK((rival->merger_allowed || rival->merger_refusal == StockRefusal::NotEnoughCash));
				CHECK(i + 1 == decision.actions.size());
				debt += rival->loan;
				break;
			case DirectorActionKind::Draw: {
				const DirectorBank &bank = snapshot.credit.banks[to_underlying(action.lender)];
				CHECK(snapshot.credit.banking);
				CHECK(bank.draw_refusal == BankRefusal::None);
				CHECK(action.amount > 0);
				CHECK(Money{action.amount} <= bank.available);
				if (action.reason == DirectorReason::BorrowForDeal) borrowed_for_deals += action.amount;
				debt += action.amount;
				break;
			}
			case DirectorActionKind::Repay:
				CHECK(action.amount > 0);
				CHECK(Money{action.amount} <= snapshot.credit.banks[to_underlying(action.lender)].drawn);
				debt -= action.amount;
				break;
			case DirectorActionKind::IssueBond:
				CHECK(snapshot.own.listed);
				CHECK(markets.PreviewBondIssue(static_cast<uint8_t>(action.subject), Money{action.amount}).quote.IsAllowed());
				debt += action.amount;
				break;
			case DirectorActionKind::OfferLoan:
			case DirectorActionKind::RequestLoan:
				CHECK(markets.QuoteLoan(action.kind == DirectorActionKind::OfferLoan ? CompanyLoanAction::Offer : CompanyLoanAction::Request, action.other, 0, action.terms).IsAllowed());
				break;
			case DirectorActionKind::Pledge:
				CHECK(markets.PreviewPledge(action.lender, action.other, ShareCount{action.amount}).quote.refusal == DebtRefusal::None);
				break;
			case DirectorActionKind::Bid: {
				const DirectorAuction *lot = nullptr;
				for (const DirectorAuction &auction : snapshot.credit.auctions) {
					if (auction.id == action.subject) lot = &auction;
				}
				REQUIRE(lot != nullptr);
				CHECK(lot->bid_refusal == DebtRefusal::None);
				CHECK(lot->own_bid == 0);
				CHECK(Money{action.amount} >= lot->reserve);
				break;
			}
			case DirectorActionKind::RedeemBond:
			case DirectorActionKind::RepayLoan:
			case DirectorActionKind::RepayRestructured:
				debt += action.cash;
				break;
			case DirectorActionKind::AcceptLoan:
				if (action.reason == DirectorReason::AcceptOffer) debt += action.terms.principal;
				break;
			case DirectorActionKind::LaunchTender:
			case DirectorActionKind::RaiseTender: {
				CHECK(snapshot.aggression != DirectorAggression::Passive);
				CHECK(action.condition > 0);
				TenderRequest request;
				request.action = action.kind == DirectorActionKind::LaunchTender ? TenderAction::Launch : TenderAction::Raise;
				request.offer = action.subject;
				request.target = action.other;
				request.price = action.price;
				request.shares = ShareCount{action.amount};
				request.condition = action.condition;
				request.lender = action.lender;
				request.borrow = action.borrow;
				CHECK(markets.PreviewTender(request).quote.IsAllowed());
				debt += action.borrow;
				break;
			}
			default:
				break;
		}
		/* What the action does to the cash at hand: a dividend is paid at the quarter, a merger is checked by its quote, a loan offered is committed now. */
		if (action.kind == DirectorActionKind::OfferLoan) {
			liquid -= action.terms.principal;
		} else if (action.kind != DirectorActionKind::SetDividend && action.kind != DirectorActionKind::Merge) {
			liquid += action.cash;
		}
		if (action.kind == DirectorActionKind::Merge && rival != nullptr) merged_assets += rival->asset_value;
	}
	CHECK(buybacks <= 1);
	/* A company that files is the court's: nothing else matters. */
	if (files) return;
	/* A dividend the retained earnings no longer cover is cut before it is missed. */
	if (!snapshot.own.dividend_range.IsEmpty()) CHECK(dividend.base() <= snapshot.own.dividend_range.max);
	/* The next dividend is paid on the shares outstanding now; new shares of this review bring their own cash. A
	 * dividend the review set takes no more than the spare cash, one it kept may take half the reserve as well. */
	const Money spare = std::max<Money>(finances.spare, 0);
	const Money payout = GetDividendPayout(snapshot.own.total_shares, dividend);
	const bool kept = dividend == snapshot.own.dividend_per_share;
	INFO("spent " << static_cast<int64_t>(spent) << ", payout " << static_cast<int64_t>(payout) << ", spare " << static_cast<int64_t>(finances.spare) << ", borrowed for deals " << static_cast<int64_t>(borrowed_for_deals));
	if (kept) {
		CHECK(payout <= std::max<Money>(finances.spare + ApplyBasisPoints(finances.reserve, DIRECTOR_DIVIDEND_CUT_RESERVE_SHARE, Rounding::Down), 0));
	} else {
		CHECK(payout <= spare);
	}
	CHECK(spent <= std::max<Money>(spare - payout, 0) + borrowed_for_deals);
	/* The reserve and the escrow are never spent, unless the cash was short of them already (then the actions only cure, meet dues or answer). */
	if (!distressed && liquid_start >= 0) CHECK(liquid >= 0);
	/* Never above the personality's debt ceiling by the director's own action (for a merger, of both companies' assets). */
	if (snapshot.credit.banking && !distressed) {
		DirectorSnapshot merged = snapshot;
		merged.credit.asset_value += merged_assets;
		CHECK(debt <= std::max(GetDirectorDebtCeiling(merged), snapshot.own.loan));
	}
}

/**
 * Decide and check that the decision is sound.
 * @param snapshot What the director sees.
 * @return The decision.
 */
inline DirectorDecision Decide(const DirectorSnapshot &snapshot)
{
	const DirectorDecision decision = DecideDirectorActions(snapshot, TestMarkets(snapshot));
	CheckDecisionIsSound(snapshot, decision);
	return decision;
}

#endif /* CORPORATE_FINANCE_DIRECTOR_FIXTURE_H */
