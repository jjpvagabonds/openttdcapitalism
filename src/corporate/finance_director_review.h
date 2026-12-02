/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file finance_director_review.h One monthly review of a finance director, shared by its rule modules.
 *
 * DecideDirectorActions() (finance_director_calc.cpp) runs the modules in a fixed priority order over
 * one #DirectorReview. Each module is a function of the snapshot and of what the modules before it
 * decided: it reads the snapshot, asks the markets for every price, spends from the review's
 * #DirectorBudget and pushes its actions. A module never spends what an earlier one committed, and
 * the budget never lets the director spend the reserve, the escrow or more debt than its personality
 * allows. Only the decision code includes this header.
 */

#ifndef FINANCE_DIRECTOR_REVIEW_H
#define FINANCE_DIRECTOR_REVIEW_H

#include "finance_director_calc.h"

/**
 * Find the largest count whose cost fits a budget.
 * @param most The largest count considered.
 * @param budget The budget.
 * @param cost The cost of a count; must not fall as the count grows.
 * @return The count in [0, most]; 0 when not even one fits.
 */
template <typename TCost>
int64_t GetDirectorAffordableCount(int64_t most, Money budget, TCost &&cost)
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
int64_t GetDirectorSharesRaising(int64_t most, Money target, TProceeds &&proceeds)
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

/**
 * Check whether the economy is in a slump, when shares are cheap and listings sell badly.
 * @param phase The phase of the business cycle.
 * @return True in a recession or a depression.
 */
inline bool IsDirectorSlump(ClimatePhase phase)
{
	return phase == ClimatePhase::Recession || phase == ClimatePhase::Depression;
}

/**
 * Round a dividend down to whole pennies.
 * @param dividend The dividend per share; not negative.
 * @return The rounded dividend.
 */
inline SharePrice RoundDirectorDividend(SharePrice dividend)
{
	return SharePrice{dividend.base() - dividend.base() % DIRECTOR_DIVIDEND_STEP.base()};
}

/**
 * What a review may still spend, by kind of money. Every module that pays, lends or borrows draws on it,
 * in priority order, so no two rules spend the same cash or the same borrowing room.
 */
struct DirectorBudget {
	/**
	 * Own money for discretionary spending (dividends, buybacks, purchases, bids, loans to rivals, the own
	 * part of a deal): the spare cash (beyond every debt, the reserve and the escrow) less what the review
	 * committed. Negative when a dividend kept takes some of the reserve: nothing may be spent then.
	 */
	Money own = 0;
	/**
	 * Cash at hand beyond the reserve and the escrow, for any payment (repayments too): what the review
	 * pays out comes off it, what it raises (draws, bonds, loans taken, sales, issues) is added to it.
	 */
	Money liquid = 0;
	/** More debt the director's ceiling still allows: the ceiling's share of the asset value less the total debt and what the review borrowed. */
	Money credit = 0;
};

/** One monthly review of a director: the context and the budget its modules share, and their helpers. */
class DirectorReview {
public:
	DirectorReview(const DirectorSnapshot &snapshot, const DirectorMarkets &markets);

	const DirectorSnapshot &snapshot; ///< What the director sees.
	const DirectorMarkets &markets; ///< The markets, for every price and preview.
	const DirectorOwnCompany &own; ///< The director's company.
	const DirectorCredit &credit; ///< Its credit position.
	const DirectorProfile &profile; ///< How its personality behaves on the exchange.
	const DirectorCreditProfile &credit_profile; ///< How its personality uses credit.
	const DirectorAggressionProfile &aggression; ///< What the aggression setting allows.
	const DirectorFinances finances; ///< The company's cash position at the start of the review.
	DirectorBudget budget{}; ///< What is left to spend.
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
	Money borrowed = 0; ///< Debt this review took on (draws, bonds, loans accepted, financing), less what it repaid.
	std::array<Money, LENDER_COUNT> bank_change{}; ///< What this review drew from (positive) or repaid to (negative) each bank.
	std::vector<std::pair<uint32_t, Money>> loans_repaid{}; ///< Loans from companies this review repaid, and how much.
	std::vector<uint32_t> bonds_redeemed{}; ///< Bonds this review redeemed.
	Money business_need = 0; ///< What the transport business needs borrowed this month (finance_director_capital.cpp); loans offered to the company may cover it.
	bool ended = false; ///< Whether a module ended the review: a merger, or arrears that leave nothing discretionary.

	void Push(const DirectorAction &action);
	const DirectorRival *FindRival(CompanyID id) const;

	Money GetPurchaseCost(const DirectorRival &rival, int64_t shares) const;
	Money GetSaleProceeds(const DirectorRival &rival, int64_t shares) const;
	Money GetBuybackCost(int64_t shares) const;
	Money GetPayout(SharePrice dividend) const;

	void Buy(const DirectorRival &rival, int64_t shares, DirectorReason reason, BasisPoints detail);
	Money Sell(const DirectorRival &rival, int64_t shares, DirectorReason reason, BasisPoints detail);
	void BuyBack(DirectorReason reason, CompanyID holder, BasisPoints detail, BasisPoints target_stake, Money spend);
	void SetDividend(SharePrice dividend, DirectorReason reason, CompanyID other, BasisPoints detail);

	void Draw(Lender lender, Money amount, DirectorReason reason, BasisPoints detail);
	void DrawForDeal(Lender lender, Money amount, BasisPoints detail);
	void Repay(Lender lender, Money amount, DirectorReason reason, BasisPoints detail);
	void RepayCompanyLoan(const DirectorCompanyLoan &loan, Money amount, DirectorReason reason);
	Money RaiseCashFromHoldings(Money missing, DirectorReason reason, bool strategic_too);

	Money GetBankDrawn(Lender lender) const;
	Money GetRepayableBankDebt(Lender lender) const;
	Money GetBankAvailable(Lender lender) const;
	Money GetLoanOwed(const DirectorCompanyLoan &loan) const;

	int64_t GetSellableShares(const DirectorRival &rival) const;
	Money GetDebtCeiling() const;
	Money GetDebtTarget() const;
	Money GetTotalDebt() const;
	BasisPoints GetDebtRatio(Money debt) const;
	bool MayPrey() const;
	Money GetRaidSpend() const;
	bool IsDistressed() const;
	bool IsStrategicHolding(const DirectorRival &rival) const;
	bool IsMeridianCovenantTight() const;
	std::optional<Lender> GetCheapestLender(Money amount, bool for_deal) const;
};

/* The modules, in priority order (DecideDirectorActions()). */
void ReviewDistress(DirectorReview &review);
void ReviewLiquidity(DirectorReview &review);
void ReviewObligations(DirectorReview &review);
void ReviewLoanAnswers(DirectorReview &review);
void ReviewTenderHoldings(DirectorReview &review);
void ReviewDefence(DirectorReview &review);
void ReviewCapitalStructure(DirectorReview &review);
void ReviewBoardMeeting(DirectorReview &review);
void ReviewTakeovers(DirectorReview &review);
void ReviewLending(DirectorReview &review);
void ReviewInvestments(DirectorReview &review);

/* Helpers several modules share. */
BasisPoints GetLoanRateFor(const DirectorReview &review, const DirectorRival &borrower);
Money GetBusinessNeed(const DirectorReview &review);

#endif /* FINANCE_DIRECTOR_REVIEW_H */
