/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file bond_type.h Types of bonds: a listed company borrows from the public at a fixed coupon for
 * five, ten or twenty years and repays the whole principal at maturity (GAME_PLAN.md §5.3).
 */

#ifndef BOND_TYPE_H
#define BOND_TYPE_H

#include "debt_type.h"

/** Actions on bonds (#CMD_BOND). The numeric values are sent over the network: append only. */
enum class BondAction : uint8_t {
	Issue, ///< Sell a new bond to the public. Subject: the term in years; amount: the face value.
	Redeem, ///< Repay a bond early, at a premium. Subject: the bond.

	End, ///< End marker.
};

/** One bond: what the issuer owes the bondholders and when. Saved. */
struct Bond {
	uint32_t id = 0; ///< The bond's number; never reused.
	CompanyID issuer = CompanyID::Invalid(); ///< The company that owes it.
	Money face = 0; ///< Principal owed, due at maturity (including any part of it that is overdue).
	BasisPoints coupon{0}; ///< Fixed interest per year, set at the issue.
	uint8_t term_years = 0; ///< Term at the issue.
	TimerGameEconomy::Date issued{}; ///< Day of the issue.
	TimerGameEconomy::Date accrual_start{}; ///< Day the current coupon starts accruing: the issue, then the last coupon date.
	TimerGameEconomy::Date period_start{}; ///< Start of the current coupon period for the day count: the first of the month of the issue, then the last coupon date. A first period shorter than six months pays its share of a coupon.
	TimerGameEconomy::Date next_coupon{}; ///< Day the next coupon is due (the first of a month); after #maturity once the last coupon was due.
	TimerGameEconomy::Date maturity{}; ///< Day the principal is due (the first of a month); a coupon date.
	Money coupons_overdue = 0; ///< Coupons (and interest on overdue amounts) not paid when due; owed on top of #face.
	Money principal_overdue = 0; ///< The part of #face that is overdue (after maturity).

	/**
	 * Check whether the last coupon has fallen due: only overdue amounts remain.
	 * @return True after maturity.
	 */
	bool HasMatured() const { return this->next_coupon > this->maturity; }

	/**
	 * Compare two bonds field by field.
	 * @param other The bond to compare with.
	 * @return True when both are identical.
	 */
	bool operator==(const Bond &other) const = default;
};

/** How a bond's coupon is built up: what a company would pay at a term now. */
struct BondCouponBuildUp {
	BasisPoints base{0}; ///< The central bank's base rate.
	BasisPoints spread{0}; ///< The rating spread of the company's grade.
	BasisPoints term_premium{0}; ///< What the term adds: the longer the dearer.
	BasisPoints total{0}; ///< The coupon: the sum of the parts.
};

/** An issue, with everything the bond book needs to check and price it. */
struct BondIssueRequest {
	CompanyID company = CompanyID::Invalid(); ///< The issuer.
	uint8_t term_years = 0; ///< The term.
	Money face = 0; ///< The face value.
	bool listed = false; ///< Whether the company is listed on the stock exchange.
	CreditGrade grade = CreditGrade::End; ///< Its credit grade.
	bool in_arrears = false; ///< Whether it is in arrears with any creditor.
	Money total_debt = 0; ///< Its total debt now, every creditor's.
	Money asset_value = 0; ///< Its asset value (credit_calc.h).
	Money cash = 0; ///< Its cash, for an overflow.
	CreditContext context{}; ///< The base rate, the date and the calendar.
};

/** An early redemption. */
struct BondRedeemRequest {
	CompanyID company = CompanyID::Invalid(); ///< The issuer.
	uint32_t bond = 0; ///< The bond.
	Money available_cash = 0; ///< Cash the company may spend.
	CreditContext context{}; ///< The date.
};

/** The terms of an issue or a redemption as they would be executed now. */
struct BondQuote {
	DebtRefusal refusal = DebtRefusal::None; ///< Why it is refused; DebtRefusal::None when allowed.
	Money face = 0; ///< The face value issued or redeemed.
	BondCouponBuildUp coupon{}; ///< Issue: the coupon and its parts. Redemption: the bond's coupon in #BondCouponBuildUp::total.
	Money fee = 0; ///< Issue: the underwriting fee.
	Money premium = 0; ///< Redemption: the premium over the face value.
	Money accrued = 0; ///< Redemption: the coupon accrued since the last coupon date.
	Money overdue = 0; ///< Redemption: overdue coupons paid with it.
	Money cash = 0; ///< Change of the company's cash: the net proceeds of an issue, minus the price of a redemption. For DebtRefusal::NotEnoughCash the (negative) cash it would need.
	Money max_face = 0; ///< Issue: the largest face value the leverage cap allows now.
	TimerGameEconomy::Date first_coupon{}; ///< Issue: the day of the first coupon.
	Money first_coupon_amount = 0; ///< Issue: the first coupon (its share of a full coupon when the first period is short).
	TimerGameEconomy::Date maturity{}; ///< The day the principal is due.

	/**
	 * Check whether the action is allowed.
	 * @return True when nothing refuses it.
	 */
	constexpr bool IsAllowed() const { return this->refusal == DebtRefusal::None; }

	/**
	 * Make the quote of a refused action.
	 * @param refusal Why it is refused.
	 * @return The quote.
	 */
	static constexpr BondQuote Refused(DebtRefusal refusal)
	{
		BondQuote quote;
		quote.refusal = refusal;
		return quote;
	}
};

#endif /* BOND_TYPE_H */
