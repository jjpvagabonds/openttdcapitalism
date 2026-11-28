/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file ledger_base.h State of the corporate ledger.
 * Only the ledger itself and its savegame code use this header; other systems use ledger_func.h.
 */

#ifndef LEDGER_BASE_H
#define LEDGER_BASE_H

#include "corporate_company_state.h"
#include "corporate_subsystem.h"
#include "ledger_type.h"

/** The corporate ledger of every company. */
extern CompanyStateTable<LedgerBook> _corporate_ledgers;

/** Lifecycle callbacks of the ledger. */
extern const CorporateSubsystem _ledger_subsystem;

#endif /* LEDGER_BASE_H */
