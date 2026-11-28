/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file climate_base.h State of the economic climate.
 * Only the climate itself, its savegame code and its tests use this header; other systems use climate_func.h.
 */

#ifndef CLIMATE_BASE_H
#define CLIMATE_BASE_H

#include "climate_type.h"
#include "corporate_subsystem.h"

/** The economic climate. While the business cycle is not simulated it stands still and other systems see #CLIMATE_NEUTRAL_STATE. */
extern ClimateState _climate;

/** Lifecycle callbacks of the climate. */
extern const CorporateSubsystem _climate_subsystem;

#endif /* CLIMATE_BASE_H */
