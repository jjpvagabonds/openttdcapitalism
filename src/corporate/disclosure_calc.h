/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file disclosure_calc.h Pure functions of disclosure: who sees what, and how coarse an outsider's
 * figures are. No game state.
 */

#ifndef DISCLOSURE_CALC_H
#define DISCLOSURE_CALC_H

#include "disclosure_balance.h"

DisclosureLevel GetDisclosureLevel(bool own, StakeLevel stake);
Money GetCoarseMoney(Money amount);
BasisPoints GetCoarseShare(BasisPoints share);

#endif /* DISCLOSURE_CALC_H */
