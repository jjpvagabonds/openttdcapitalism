/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file insolvency_cmd.h The command of the insolvency court: a company files for restructuring or
 * repays its restructured loan early. Everything else on the ladder happens to a company, in the
 * monthly work; buying a company in liquidation is upstream's CMD_BUY_COMPANY, bidding for its assets
 * CMD_COLLATERAL. QuoteInsolvencyAction() of insolvency_func.h predicts the result.
 */

#ifndef INSOLVENCY_CMD_H
#define INSOLVENCY_CMD_H

#include "../command_type.h"
#include "insolvency_type.h"

CommandCost CmdInsolvency(DoCommandFlags flags, InsolvencyAction action, uint32_t subject, Money amount);

DEF_CMD_TRAIT(CMD_INSOLVENCY, CmdInsolvency, CommandFlags{}, CommandType::MoneyManagement)

#endif /* INSOLVENCY_CMD_H */
