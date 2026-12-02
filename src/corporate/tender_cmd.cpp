/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file tender_cmd.cpp The command of tender offers.
 *
 * It validates through the same quote the windows and the finance directors see (tender_func.h) and
 * changes state only when executing. Money moves through the ledger inside the execution (the fee, the
 * financing, the escrow is held, not moved), so the command returns a zero cost.
 */

#include "../stdafx.h"
#include "tender_base.h"
#include "tender_cmd.h"

#include "../command_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * An action of the current company on tender offers.
 * @param flags Type of operation.
 * @param action Launch, raise, withdraw, tender or take back.
 * @param offer The offer (raise, withdraw, tender, take back); ignored for a launch.
 * @param target The company whose shares are sought (launch); ignored otherwise.
 * @param price The price per share (launch, raise).
 * @param shares The shares sought (launch, raise) or tendered in all (tender).
 * @param condition The condition (launch, raise): the bidder must end with more than this share; 50 % for control, zero for none.
 * @param lender The bank that finances the offer against the shares it buys (launch, raise); Lender::End for none.
 * @param borrow What to borrow from that bank (launch, raise).
 * @return The cost of this operation (always zero; money moves through the ledger) or an error.
 */
CommandCost CmdTenderOffer(DoCommandFlags flags, TenderAction action, uint32_t offer, CompanyID target, SharePrice price, ShareCount shares, BasisPoints condition, Lender lender, Money borrow)
{
	if (to_underlying(action) >= to_underlying(TenderAction::End)) return CommandCost(GetTenderRefusalMessage(TenderRefusal::InvalidAction));
	if (lender != Lender::End && !IsValidLender(lender)) return CommandCost(GetTenderRefusalMessage(TenderRefusal::NoPledgesTaken));
	TenderRequest request;
	request.action = action;
	request.actor = _current_company;
	request.offer = offer;
	request.target = target;
	request.price = price;
	request.shares = shares;
	request.condition = condition;
	request.lender = lender;
	request.borrow = borrow;

	const TenderQuote quote = QuoteTenderAction(_current_company, request);
	if (!quote.IsAllowed()) {
		if (quote.refusal == TenderRefusal::NotEnoughCash) return CommandCostWithParam(STR_ERROR_NOT_ENOUGH_CASH_REQUIRES_CURRENCY, quote.cash_needed);
		return CommandCost(GetTenderRefusalMessage(quote.refusal));
	}

	if (flags.Test(DoCommandFlag::Execute)) ExecuteTenderAction(_current_company, request);
	return CommandCost(EXPENSES_OTHER);
}
