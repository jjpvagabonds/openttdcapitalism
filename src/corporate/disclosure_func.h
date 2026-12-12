/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file disclosure_func.h What one company may see of another's affairs: the one rule every window asks.
 *
 * The company itself and an insider (a holder of 10 % or more, GAME_PLAN.md §5.2) see everything. An
 * outsider (a spectator, a smaller holder, any other company) sees:
 *  - **public**, exactly: the name, the listing, the market data of a listed company (price, market
 *    value, earnings, book value, dividend and its record, retained earnings: a listed company publishes
 *    its accounts), the share register's disclosed stakes (5 % and more), the credit grade and its date,
 *    every announced event (arrears, the court's rung and its deadlines, a loan called, an offer for its
 *    shares, an auction of its assets, a liquidation and its sale price), bonds outstanding (public
 *    securities: face, coupon, dates) and the founders' league;
 *  - **coarse** (#GetCoarseMoney(): two significant digits, shares to whole percent): the totals of the
 *    balance sheet (assets, debts, cash, earnings, interest, the asset value lenders count, leverage),
 *    what it owes each bank, what falls due soon and by year, an unlisted company's value and accounts,
 *    and the stakes below the disclosure level, lumped together;
 *  - **private**, not at all: the rating's score and components and what would move them, each bank's
 *    limit, its build-up, covenants and headroom, the bonds the company could issue, loans between
 *    companies and their offers, liens and pledges, the restructuring the court would impose, the
 *    order buttons.
 * Display policy only: nothing in game state depends on it, and the commands check their own rules.
 */

#ifndef DISCLOSURE_FUNC_H
#define DISCLOSURE_FUNC_H

#include "disclosure_calc.h"

/** What a viewer may see of a company. */
struct CompanyDisclosure {
	DisclosureLevel level = DisclosureLevel::Outsider; ///< How much it sees.

	/**
	 * Check whether the viewer sees the company's private figures and dealings exactly.
	 * @return True for the company itself and an insider.
	 */
	constexpr bool IsFull() const { return this->level != DisclosureLevel::Outsider; }

	/**
	 * Check whether the viewer is the company itself.
	 * @return True for the company itself.
	 */
	constexpr bool IsOwn() const { return this->level == DisclosureLevel::Own; }

	/**
	 * Check whether the viewer sees a figure rounded: an outsider, and a figure large enough to round.
	 * @param amount The exact figure.
	 * @return True when GetCoarseMoney() applies to it.
	 */
	bool IsRounded(Money amount) const { return !this->IsFull() && (amount >= Money{DISCLOSURE_EXACT_BELOW} || amount <= Money{-DISCLOSURE_EXACT_BELOW}); }

	/**
	 * Get a figure of the company as the viewer sees it.
	 * @param amount The exact figure.
	 * @return The figure, or its coarse form for an outsider.
	 */
	Money Figure(Money amount) const { return this->IsFull() ? amount : GetCoarseMoney(amount); }

	/**
	 * Get a share (a ratio, an undisclosed stake) as the viewer sees it.
	 * @param share The exact share.
	 * @return The share, or its coarse form for an outsider.
	 */
	BasisPoints Share(BasisPoints share) const { return this->IsFull() ? share : GetCoarseShare(share); }
};

CompanyDisclosure GetCompanyDisclosure(CompanyID viewer, CompanyID company);

#endif /* DISCLOSURE_FUNC_H */
