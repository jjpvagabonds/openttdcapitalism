/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file debt_cmd.h Commands of the debt instruments: one for bonds, one for loans between companies
 * and their offers, one for collateral and auctions. Each multiplexes its actions through an enum;
 * the Quote...() functions of debt_func.h predict their results.
 */

#ifndef DEBT_CMD_H
#define DEBT_CMD_H

#include "../command_type.h"
#include "bond_type.h"
#include "company_loan_type.h"
#include "lien_type.h"

CommandCost CmdBond(DoCommandFlags flags, BondAction action, uint32_t subject, Money amount);
CommandCost CmdCompanyLoan(DoCommandFlags flags, CompanyLoanAction action, CompanyID counterparty, uint32_t subject, Money principal, BasisPoints rate, uint16_t term_months, CompanyID security_issuer, ShareCount security_shares, bool keep_collateral);
CommandCost CmdCollateral(DoCommandFlags flags, CollateralAction action, uint32_t subject, Lender lender, CompanyID issuer, ShareCount shares, Money amount);

DEF_CMD_TRAIT(CMD_BOND, CmdBond, CommandFlags{}, CommandType::MoneyManagement)
DEF_CMD_TRAIT(CMD_COMPANY_LOAN, CmdCompanyLoan, CommandFlags{}, CommandType::MoneyManagement)
DEF_CMD_TRAIT(CMD_COLLATERAL, CmdCollateral, CommandFlags{}, CommandType::MoneyManagement)

#endif /* DEBT_CMD_H */
