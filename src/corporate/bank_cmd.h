/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file bank_cmd.h Commands of the banks.
 *
 * One command draws on and repays every facility, the Crown Savings Bank's included (which is
 * upstream's loan; upstream's own loan commands keep serving it as well). QuoteBankAction() in
 * bank_func.h predicts its result.
 */

#ifndef BANK_CMD_H
#define BANK_CMD_H

#include "../command_type.h"
#include "bank_type.h"

CommandCost CmdBankFacility(DoCommandFlags flags, BankAction action, Lender lender, Money amount);

DEF_CMD_TRAIT(CMD_BANK_FACILITY, CmdBankFacility, CommandFlags{}, CommandType::MoneyManagement)

#endif /* BANK_CMD_H */
