/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file disclosure_balance.h Tunables of disclosure: who is an insider, how coarse an outsider's figures are. */

#ifndef DISCLOSURE_BALANCE_H
#define DISCLOSURE_BALANCE_H

#include "disclosure_type.h"
#include "stock_type.h"

/** The stake level from which a holder sees a company's full statements (10 %, GAME_PLAN.md §5.2). */
static constexpr StakeLevel DISCLOSURE_INSIDER_LEVEL = StakeLevel::Insider;

/**
 * Significant digits of an amount of money as an outsider sees it (2: £1,234,567 is about £1,200,000):
 * enough to compare companies and judge an opportunity, too little to read a rival's exact position.
 */
static constexpr int DISCLOSURE_COARSE_DIGITS = 2;

/** Amounts of money below this many pounds are shown exactly also to outsiders: rounding them hides nothing worth hiding. */
static constexpr int64_t DISCLOSURE_EXACT_BELOW = 100;

/** Step of a share (a leverage, a stake that is not disclosed) as an outsider sees it: whole percent, in basis points. */
static constexpr int32_t DISCLOSURE_COARSE_SHARE_STEP = 100;

static_assert(DISCLOSURE_COARSE_DIGITS >= 1 && DISCLOSURE_EXACT_BELOW >= 1 && DISCLOSURE_COARSE_SHARE_STEP > 0);

#endif /* DISCLOSURE_BALANCE_H */
