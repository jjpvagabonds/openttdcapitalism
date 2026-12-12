/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file finance_director_calc.h The decisions of the finance director: pure functions of a #DirectorSnapshot.
 *
 * Nothing here reads game state or draws random numbers, and nothing here prices an action: every
 * price, cost, proceeds and consequence comes from the #DirectorMarkets passed in.
 * DecideDirectorActions() is the whole decision of one monthly review; it runs the rule modules
 * (finance_director_review.h) in their priority order. What a decision is called in the log is in
 * finance_director_log.h.
 */

#ifndef FINANCE_DIRECTOR_CALC_H
#define FINANCE_DIRECTOR_CALC_H

#include "finance_director_balance.h"

/** A company's cash position as its director sees it. */
struct DirectorFinances {
	Money reserve = 0; ///< Cash the transport business keeps at hand.
	Money spare = 0; ///< Cash beyond the escrow, the total debt and the reserve, which the director may commit; negative when there is none.
	Money liquid = 0; ///< Cash beyond the escrow and the reserve, for payments of any kind; negative when the cash is short of the reserve.
	bool short_of_capital = false; ///< No spare cash, and most of the maximum loan is used: listing or an issue would help.
	bool needs_cash = false; ///< Short of capital, less cash at hand than the reserve, or in arrears: investments are sold.
	Money shortfall = 0; ///< Cash missing to have no need; zero when there is no need.
};

/** The largest holding of another company in a director's company and how dangerous it is. */
struct DirectorThreatAssessment {
	DirectorThreat level = DirectorThreat::None; ///< How dangerous it is.
	CompanyID holder = CompanyID::Invalid(); ///< The holder; invalid without a threat.
	BasisPoints stake{0}; ///< Its stake.
};

/** How many companies have each personality, indexed by #DirectorPersonality. */
using DirectorPersonalityCounts = std::array<uint32_t, DIRECTOR_PERSONALITY_COUNT>;

const DirectorProfile &GetDirectorProfile(DirectorPersonality personality);
const DirectorCreditProfile &GetDirectorCreditProfile(DirectorPersonality personality);
const DirectorAggressionProfile &GetDirectorAggressionProfile(DirectorAggression aggression);
DirectorPersonality DrawDirectorPersonality(uint32_t random);
DirectorPersonality DrawDirectorPersonality(uint32_t random, const DirectorPersonalityCounts &existing);
DirectorPersonality DeriveDirectorPersonality(uint32_t seed);

DirectorFinances AssessDirectorFinances(const DirectorOwnCompany &own);
DirectorThreatAssessment AssessDirectorThreat(const DirectorOwnCompany &own, CompanyID bidder = CompanyID::Invalid());
BasisPoints GetDirectorExpectedReturn(const DirectorRival &rival);
Money GetDirectorDebtCeiling(const DirectorSnapshot &snapshot);

DirectorDecision DecideDirectorActions(const DirectorSnapshot &snapshot, const DirectorMarkets &markets);
DirectorCourtDecision DecideDirectorCourtAction(const DirectorInsolvencyView &view);
ShareCount DecideDirectorTender(const DirectorTenderView &view);

bool IsDirectorActionDiscretionary(const DirectorAction &action);
bool IsDirectorActionBorrowing(const DirectorAction &action);
bool IsDirectorActionPredatory(const DirectorAction &action);

#endif /* FINANCE_DIRECTOR_CALC_H */
