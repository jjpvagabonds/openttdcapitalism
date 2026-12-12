/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file insolvency_balance.h Tunables of the insolvency ladder (GAME_PLAN.md §5.3, DEV_NOTES.md
 * "Insolvency"). A game month lasts about a real minute: every step is announced at least a month
 * before it happens.
 */

#ifndef INSOLVENCY_BALANCE_H
#define INSOLVENCY_BALANCE_H

#include "credit_type.h"

/** Days at least between the opening of restructuring proceedings and the settlement (it falls on the first of a month): long enough for the collateral's auctions and for rivals to bid. */
static constexpr uint INSOLVENCY_COURT_MIN_DAYS = 28;

/** Share of the claims (after the cash sweep) the court terms out at most; the rest is converted into shares or written off. At least half of what is owed is so taken off the company's debt. */
static constexpr BasisPoints INSOLVENCY_MAX_TERM_SHARE{5'000};

/** Share of the company's earnings before interest (trailing year, positive part) the restructured loan's installments may take: the schedule the company can actually meet. */
static constexpr BasisPoints INSOLVENCY_SERVICE_SHARE{5'000};

/** Most monthly installments of a restructured loan after its payment holiday (eight years: with the holiday it ends within the decade a company may restructure once). */
static constexpr uint16_t INSOLVENCY_MAX_INSTALLMENTS = 96;

/** Fewest monthly installments of a restructured loan after its payment holiday. */
static constexpr uint16_t INSOLVENCY_MIN_INSTALLMENTS = 24;

/** Months from the settlement during which a restructured loan asks neither interest nor principal: interest frozen at first. */
static constexpr uint16_t INSOLVENCY_PAYMENT_HOLIDAY_MONTHS = 12;

/** Margin over the base rate (at the settlement) of a restructured loan's fixed rate, per year. */
static constexpr BasisPoints INSOLVENCY_TERM_LOAN_MARGIN{100};

/** Share of the company its old shareholders keep at least after a conversion: the founder's way back. */
static constexpr BasisPoints INSOLVENCY_OLD_EQUITY_FLOOR{1'000};

/** Months of running costs a company keeps of its cash when the court sweeps the rest to the creditors. */
static constexpr uint INSOLVENCY_CASH_RESERVE_MONTHS = 1;

/** Months of probation after a restructuring: no dividends, buybacks, mergers or new unsecured borrowing. */
static constexpr uint INSOLVENCY_PROBATION_MONTHS = 36;

/** Months of a clean record that lift the probation's rating ceiling by one step. */
static constexpr uint INSOLVENCY_PROBATION_CEILING_STEP_MONTHS = 12;

/** The best grade a company on probation may have, by completed steps of a clean record (#INSOLVENCY_PROBATION_CEILING_STEP_MONTHS). */
static constexpr std::array<CreditGrade, 3> INSOLVENCY_PROBATION_CEILINGS{CreditGrade::CCC, CreditGrade::B, CreditGrade::BB};

/** Months of running costs the Crown Savings Bank still lends on probation (its working line): timing gaps of the business, not new borrowing. */
static constexpr uint INSOLVENCY_PROBATION_CROWN_LINE_MONTHS = 3;

/** Months at least between two restructurings of a company: once per decade. A company that defaults sooner is liquidated. */
static constexpr uint INSOLVENCY_RESTRUCTURING_INTERVAL_MONTHS = 120;

/** Months ahead in which payments falling due make a company "clearly unable to meet upcoming payments" when its cash and the Crown's headroom do not cover them: it may then file. */
static constexpr uint INSOLVENCY_DISTRESS_HORIZON_MONTHS = 3;

/** Quarters of dividends a founder banked before proceedings open that the court takes back from the fortune (up to the creditors' shortfall). */
static constexpr size_t INSOLVENCY_CLAWBACK_QUARTERS = 4;

/** Months a company in liquidation is offered to the other companies as a going concern before its assets are auctioned. */
static constexpr uint LIQUIDATION_SALE_MONTHS = 2;

/** Months the auctions of a company in liquidation run before it is dissolved. */
static constexpr uint LIQUIDATION_AUCTION_MONTHS = 1;

/** Months before a deadline of the ladder at which the company is warned a last time. */
static constexpr uint INSOLVENCY_WARNING_MONTHS = 1;

static_assert(INSOLVENCY_MIN_INSTALLMENTS <= INSOLVENCY_MAX_INSTALLMENTS);
static_assert(INSOLVENCY_PAYMENT_HOLIDAY_MONTHS + INSOLVENCY_MAX_INSTALLMENTS < INSOLVENCY_RESTRUCTURING_INTERVAL_MONTHS, "a restructured loan ends before the company may restructure again");
static_assert(INSOLVENCY_PROBATION_MONTHS <= INSOLVENCY_PROBATION_CEILING_STEP_MONTHS * INSOLVENCY_PROBATION_CEILINGS.size());
static_assert(INSOLVENCY_OLD_EQUITY_FLOOR > BASIS_POINTS_NONE && INSOLVENCY_OLD_EQUITY_FLOOR < BASIS_POINTS_FULL);

#endif /* INSOLVENCY_BALANCE_H */
