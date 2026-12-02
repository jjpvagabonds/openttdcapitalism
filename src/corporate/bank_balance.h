/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file bank_balance.h Tunables of the banks (GAME_PLAN.md §5.3 and §11): one profile per bank.
 *
 * The three banks differ only in these profiles; the credit market has no code path of its own for
 * any of them, except that the Crown Savings Bank's principal is upstream's loan.
 */

#ifndef BANK_BALANCE_H
#define BANK_BALANCE_H

#include "../economy_type.h"
#include "bank_type.h"

/** What a bank's limit is based on. */
enum class LenderLimitBasis : uint8_t {
	UpstreamMaxLoan, ///< Upstream's maximum loan (Company::GetMaxLoan()), for the bank's own loan; nobody else's debt counts.
	AssetValue, ///< A share of the asset value, for the company's total debt.
};

/** How one bank lends. */
struct LenderProfile {
	Lender lender; ///< The bank; must equal the row's position in #_lender_profiles.
	std::string_view name; ///< Its name, for the log and the console.
	const char *save_key; ///< Name of its facilities in the savegame. Never change it once released.
	LenderLimitBasis basis; ///< What the limit is based on.
	BasisPoints advance; ///< #LenderLimitBasis::AssetValue: share of the asset value the company's total debt may reach.
	BasisPoints appetite_sensitivity; ///< How strongly the credit appetite moves the limit (10'000: one to one; 0: not at all).
	std::array<BasisPoints, CREDIT_GRADE_COUNT> grade_factor; ///< Share of the limit lent at each grade; zero where the bank does not lend.
	bool margin_from_setting; ///< The margin follows upstream's interest setting (see #CROWN_REFERENCE_BASE_RATE) instead of #margin.
	BasisPoints margin; ///< Margin over the base rate, per year.
	bool rating_spread; ///< Whether the rate adds the spread of the company's grade.
	BasisPoints min_rate; ///< Lowest rate the bank charges, per year.
	bool charges_into_overdraft; ///< Interest is charged even when the cash does not cover it, as upstream charged its loan interest; otherwise a shortfall goes into arrears.
	bool lends_in_arrears; ///< Whether it lends to a company in arrears.
	uint8_t review_months; ///< Months between reviews of a committed line; zero for a bank without lines.
	uint8_t excess_months; ///< Months a company has to repay what it drew above a line the review cut.
	CreditGrade covenant_min_grade; ///< Covenant: the lowest grade the company may fall to; CreditGrade::End for none.
	int64_t covenant_max_leverage; ///< Covenant: the highest leverage (net debt / asset value, basis points); zero for none. Debt secured by collateral pledged to the bank (up to its lending value) does not count.
	uint8_t call_notice_months; ///< Months between a call and the date the whole loan is due.
	BasisPoints secured_advance; ///< #LenderLimitBasis::AssetValue: share of the asset value the total debt may reach when collateral is pledged to the bank; zero for a bank that takes no pledges.
	BasisPoints collateral_advance; ///< Share of a pledged asset's value the bank lends against (its lending value); zero for a bank that takes no pledges.
	uint8_t seizure_months; ///< Months of default (beyond the grace period of the arrears) after which the bank seizes the collateral of its loan.
};

/** Grade factors of a bank that lends to anyone. */
inline constexpr std::array<BasisPoints, CREDIT_GRADE_COUNT> LEND_TO_ANYONE{
	BASIS_POINTS_FULL, BASIS_POINTS_FULL, BASIS_POINTS_FULL, BASIS_POINTS_FULL, BASIS_POINTS_FULL,
	BASIS_POINTS_FULL, BASIS_POINTS_FULL, BASIS_POINTS_FULL, BASIS_POINTS_FULL, BASIS_POINTS_FULL,
};

/**
 * The banks, in #Lender order.
 * - Crown Savings Bank: upstream's loan. Same limit (upstream's maximum loan), same commands, lends to
 *   anyone, never calls; its rate follows the base rate (see #CROWN_REFERENCE_BASE_RATE). Like
 *   upstream it charges interest even into an overdraft, and on the overdraft itself.
 * - Union Commercial Bank: a committed line of up to 40 % of the asset value for the total debt, from
 *   BB, at base + 2 % + the rating spread. The line is reviewed every year and follows the grade
 *   down; an excess over a cut line must be repaid within six months.
 *   Against pledged shareholdings the total debt may reach 50 %, the extra 10 % of the asset value
 *   lent against half the pledged shares' value; it seizes them three months into a default.
 * - Meridian Capital: up to 60 % of the asset value for the total debt, from CCC, at base + 5 % + the
 *   spread, most sensitive to the credit appetite. Against pledged shareholdings (plan: "80 % against
 *   liens") up to 80 %, the extra 20 % lent against 60 % of the pledged shares' value; it seizes
 *   them as soon as the company defaults. Covenants: grade CCC or better and leverage up to 70 %
 *   (the secured part not counted); a breach calls the loan with three months' notice.
 */
inline constexpr std::array<LenderProfile, LENDER_COUNT> _lender_profiles{{
	{Lender::CrownSavings, "Crown Savings Bank", "crown", LenderLimitBasis::UpstreamMaxLoan, BASIS_POINTS_NONE, BASIS_POINTS_NONE, LEND_TO_ANYONE,
		true, BASIS_POINTS_NONE, false, BasisPoints{50}, true, true, 0, 0, CreditGrade::End, 0, 0, BASIS_POINTS_NONE, BASIS_POINTS_NONE, 0},
	{Lender::UnionCommercial, "Union Commercial Bank", "union", LenderLimitBasis::AssetValue, BasisPoints{4'000}, BASIS_POINTS_FULL,
		{BASIS_POINTS_FULL, BASIS_POINTS_FULL, BASIS_POINTS_FULL, BasisPoints{9'000}, BasisPoints{7'500}, BASIS_POINTS_NONE, BASIS_POINTS_NONE, BASIS_POINTS_NONE, BASIS_POINTS_NONE, BASIS_POINTS_NONE},
		false, BasisPoints{200}, true, BasisPoints{0}, false, false, 12, 6, CreditGrade::End, 0, 0, BasisPoints{5'000}, BasisPoints{5'000}, 3},
	{Lender::MeridianCapital, "Meridian Capital", "meridian", LenderLimitBasis::AssetValue, BasisPoints{6'000}, BasisPoints{15'000},
		{BASIS_POINTS_FULL, BASIS_POINTS_FULL, BASIS_POINTS_FULL, BASIS_POINTS_FULL, BASIS_POINTS_FULL, BasisPoints{9'000}, BasisPoints{7'500}, BASIS_POINTS_NONE, BASIS_POINTS_NONE, BASIS_POINTS_NONE},
		false, BasisPoints{500}, true, BasisPoints{0}, false, false, 0, 0, CreditGrade::CCC, 7'000, 3, BasisPoints{8'000}, BasisPoints{6'000}, 0},
}};

/**
 * The Crown Savings Bank's margin is upstream's interest setting less this rate, so that over a
 * business cycle its rate averages what upstream's flat loan interest costs: the base rate averages
 * about 5.1 %, and the floor (LenderProfile::min_rate) lifts the trough. Tuned by simulating cycles
 * (corporate_bank_market.cpp, "Crown rate averages upstream's"): with the default 2 % setting the
 * margin is -3.25 %, the rate runs from 0.5 % in a slump to about 5.75 % late in a boom and averages
 * 2.1 % (2.9 % and 3.9 % for the 3 % and 4 % settings).
 */
static constexpr BasisPoints CROWN_REFERENCE_BASE_RATE{525};

/** Months in a year, for monthly interest. */
static constexpr int64_t BANK_MONTHS_PER_YEAR = 12;

/**
 * Check the consistency of the bank profiles, at compile time.
 * @return True when the profiles are in order and their numbers make sense.
 */
constexpr bool IsBankBalanceValid()
{
	for (size_t i = 0; i < _lender_profiles.size(); i++) {
		const LenderProfile &profile = _lender_profiles[i];
		if (to_underlying(profile.lender) != i) return false;
		if (profile.basis == LenderLimitBasis::AssetValue && (profile.advance <= BASIS_POINTS_NONE || profile.advance > BASIS_POINTS_FULL)) return false;
		if (profile.appetite_sensitivity < BASIS_POINTS_NONE || profile.min_rate < BASIS_POINTS_NONE) return false;
		for (size_t g = 0; g < CREDIT_GRADE_COUNT; g++) {
			if (profile.grade_factor[g] < BASIS_POINTS_NONE || profile.grade_factor[g] > BASIS_POINTS_FULL) return false;
			/* A worse grade never gets more. */
			if (g > 0 && profile.grade_factor[g] > profile.grade_factor[g - 1]) return false;
		}
		if (profile.review_months == 0 && profile.excess_months != 0) return false;
		if (profile.covenant_min_grade != CreditGrade::End && profile.grade_factor[to_underlying(profile.covenant_min_grade)] <= BASIS_POINTS_NONE) return false;
		if ((profile.covenant_min_grade != CreditGrade::End || profile.covenant_max_leverage != 0) && profile.call_notice_months == 0) return false;
		/* A bank takes pledges with both a secured ceiling above its own and a lending value, or not at all; upstream's loan takes none. */
		const bool takes_pledges = profile.collateral_advance > BASIS_POINTS_NONE;
		if (profile.collateral_advance < BASIS_POINTS_NONE || profile.collateral_advance > BASIS_POINTS_FULL || profile.secured_advance > BASIS_POINTS_FULL) return false;
		if (takes_pledges != (profile.secured_advance > profile.advance)) return false;
		if (!takes_pledges && (profile.secured_advance != BASIS_POINTS_NONE || profile.seizure_months != 0)) return false;
		if (takes_pledges && profile.basis != LenderLimitBasis::AssetValue) return false;
	}
	/* Only the Crown Savings Bank is upstream's loan. */
	return _lender_profiles[to_underlying(Lender::CrownSavings)].basis == LenderLimitBasis::UpstreamMaxLoan &&
			_lender_profiles[to_underlying(Lender::UnionCommercial)].basis == LenderLimitBasis::AssetValue &&
			_lender_profiles[to_underlying(Lender::MeridianCapital)].basis == LenderLimitBasis::AssetValue &&
			CROWN_REFERENCE_BASE_RATE >= BASIS_POINTS_NONE;
}
static_assert(IsBankBalanceValid(), "inconsistent bank balance");

#endif /* BANK_BALANCE_H */
