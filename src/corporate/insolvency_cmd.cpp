/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file insolvency_cmd.cpp The command of the insolvency court.
 *
 * It validates through the same quote a window or a finance director sees (insolvency_func.h) and
 * changes state only when executing. A company acts only for itself: the acting company is the current
 * company, so no company can put another into proceedings. Money moves through the ledger inside the
 * execution: the command costs nothing.
 */

#include "../stdafx.h"
#include "insolvency_base.h"
#include "insolvency_cmd.h"
#include "debt_func.h"

#include "../command_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * An action of the current company before the insolvency court.
 * @param flags Type of operation.
 * @param action File for restructuring, or repay a restructured loan.
 * @param subject The restructured loan (repayment); ignored for a filing.
 * @param amount What to repay (repayment); ignored for a filing.
 * @return The cost of this operation (always zero; money moves through the ledger) or an error.
 */
CommandCost CmdInsolvency(DoCommandFlags flags, InsolvencyAction action, uint32_t subject, Money amount)
{
	const InsolvencyActionQuote quote = QuoteInsolvencyAction(_current_company, action, subject, amount);
	if (quote.refusal == InsolvencyRefusal::Repayment) {
		if (quote.repayment.refusal == DebtRefusal::NotEnoughCash && quote.repayment.cash < 0) return CommandCostWithParam(STR_ERROR_NOT_ENOUGH_CASH_REQUIRES_CURRENCY, -quote.repayment.cash);
		return CommandCost(GetDebtRefusalMessage(quote.repayment.refusal));
	}
	if (quote.refusal != InsolvencyRefusal::None) return CommandCost(GetInsolvencyRefusalMessage(quote.refusal));

	if (flags.Test(DoCommandFlag::Execute)) ExecuteInsolvencyAction(_current_company, action, subject, amount);
	return CommandCost(EXPENSES_OTHER);
}
