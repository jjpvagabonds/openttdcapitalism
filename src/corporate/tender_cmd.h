/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file tender_cmd.h The command of tender offers: launch, raise, withdraw, tender and take back,
 * multiplexed by #TenderAction. QuoteTenderAction() in tender_func.h predicts each result.
 */

#ifndef TENDER_CMD_H
#define TENDER_CMD_H

#include "../command_type.h"
#include "tender_type.h"

CommandCost CmdTenderOffer(DoCommandFlags flags, TenderAction action, uint32_t offer, CompanyID target, SharePrice price, ShareCount shares, BasisPoints condition, Lender lender, Money borrow);

DEF_CMD_TRAIT(CMD_TENDER_OFFER, CmdTenderOffer, CommandFlags{}, CommandType::MoneyManagement)

#endif /* TENDER_CMD_H */
