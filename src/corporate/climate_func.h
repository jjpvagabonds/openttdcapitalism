/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file climate_func.h Queries other systems use to read the economic climate.
 *
 * Never read the climate state directly. The indices change only on the first day of an economy
 * month (after all upstream monthly timers), so they are constant within a month. While the
 * business cycle is not simulated (setting off, or the corporate layer off) every query returns
 * the constant #CLIMATE_NEUTRAL_STATE: Expansion, 5 % base rate, 12x earnings, 100 % demand,
 * 100 % credit appetite.
 */

#ifndef CLIMATE_FUNC_H
#define CLIMATE_FUNC_H

#include "climate_type.h"

bool IsBusinessCycleSimulated();
ClimatePhase GetClimatePhase();
uint GetMonthsInClimatePhase();
BasisPoints GetBaseInterestRate();
BasisPoints GetMarketPriceEarningsMultiple();
BasisPoints GetDemandFactor();
BasisPoints GetCreditAppetite();

#endif /* CLIMATE_FUNC_H */
