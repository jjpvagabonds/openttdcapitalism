/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file finance_director_base.h State of the finance directors.
 *
 * Only the finance director's own files and the savegame use this header; other systems use
 * finance_director_func.h.
 */

#ifndef FINANCE_DIRECTOR_BASE_H
#define FINANCE_DIRECTOR_BASE_H

#include "corporate_company_state.h"
#include "corporate_subsystem.h"
#include "finance_director_type.h"

/** The finance director of every company: personality and memory. Human companies have one too, unused while a human plays them. */
extern CompanyStateTable<DirectorState> _director_states;

/** Lifecycle and periodic callbacks of the finance directors. */
extern const CorporateSubsystem _finance_director_subsystem;

#endif /* FINANCE_DIRECTOR_BASE_H */
