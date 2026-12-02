/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file debt_cmd.cpp Commands of the debt instruments.
 *
 * Every command validates through the same quote a window or an AI sees (debt_func.h) and changes
 * state only when executing. Money moves through the ledger inside the execution, so the commands
 * return a zero cost. A company only ever acts for itself: the acting company is the current
 * company; the counterparty of an offer answers with its own command.
 */

#include "../stdafx.h"
#include "debt_base.h"
#include "debt_cmd.h"

#include "../command_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Turn a refusal into the command's error.
 * @param refusal The refusal.
 * @param cash For DebtRefusal::NotEnoughCash: the (negative) cash the action needs, or zero when unknown.
 * @return The error.
 */
static CommandCost MakeDebtError(DebtRefusal refusal, Money cash)
{
	if (refusal == DebtRefusal::NotEnoughCash && cash < 0) return CommandCostWithParam(STR_ERROR_NOT_ENOUGH_CASH_REQUIRES_CURRENCY, -cash);
	return CommandCost(GetDebtRefusalMessage(refusal));
}

/**
 * An action of the current company on its bonds: issue a bond to the public, or redeem one early.
 * @param flags Type of operation.
 * @param action Issue or redeem.
 * @param subject The term in years (issue: 5, 10 or 20) or the bond (redemption).
 * @param amount The face value (issue); ignored for a redemption.
 * @return The cost of this operation (always zero; money moves through the ledger) or an error.
 */
CommandCost CmdBond(DoCommandFlags flags, BondAction action, uint32_t subject, Money amount)
{
	const BondQuote quote = QuoteBondAction(_current_company, action, subject, amount, StockQueryBasis::Now);
	if (!quote.IsAllowed()) return MakeDebtError(quote.refusal, quote.cash);

	if (flags.Test(DoCommandFlag::Execute)) ExecuteBondAction(_current_company, action, subject, amount);
	return CommandCost(EXPENSES_OTHER);
}

/**
 * An action of the current company on a loan between companies: offer a loan to a company or ask one
 * for a loan, accept, decline or withdraw an offer, or repay a loan.
 * @param flags Type of operation.
 * @param action The action.
 * @param counterparty The borrower (offer) or the lender (request); ignored otherwise.
 * @param subject The offer (accept, decline, withdraw) or the loan (repay).
 * @param principal The principal (offer, request, accept), or the amount to repay (repay).
 * @param rate The fixed rate per year (offer, request, accept).
 * @param term_months The term (offer, request, accept).
 * @param security_issuer The company whose shares the borrower pledges; invalid for an unsecured loan.
 * @param security_shares The number of shares pledged.
 * @param keep_collateral Whether the lender keeps the shares on a default instead of auctioning them.
 * @return The cost of this operation (always zero; money moves through the ledger) or an error.
 */
CommandCost CmdCompanyLoan(DoCommandFlags flags, CompanyLoanAction action, CompanyID counterparty, uint32_t subject, Money principal, BasisPoints rate, uint16_t term_months, CompanyID security_issuer, ShareCount security_shares, bool keep_collateral)
{
	CompanyLoanTerms terms;
	terms.principal = principal;
	terms.rate = rate;
	terms.term_months = term_months;
	if (security_issuer != CompanyID::Invalid() || security_shares != 0) terms.security = {AssetKind::Shares, security_issuer, security_shares.base()};
	terms.keep_collateral = keep_collateral;

	const CompanyLoanQuote quote = QuoteCompanyLoanAction(_current_company, action, counterparty, subject, terms, StockQueryBasis::Now);
	if (!quote.IsAllowed()) return MakeDebtError(quote.refusal, quote.cash);

	if (flags.Test(DoCommandFlag::Execute)) ExecuteCompanyLoanAction(_current_company, action, counterparty, subject, terms);
	return CommandCost(EXPENSES_OTHER);
}

/**
 * An action of the current company on collateral or in an auction: pledge shares to a bank, release a
 * pledge, bid in an auction or withdraw a bid.
 * @param flags Type of operation.
 * @param action The action.
 * @param subject The lien (release) or the auction (bid, withdraw).
 * @param lender The bank (pledge).
 * @param issuer The company whose shares are pledged (pledge).
 * @param shares The number of shares pledged (pledge).
 * @param amount The bid (bid).
 * @return The cost of this operation (always zero; money moves through the ledger) or an error.
 */
CommandCost CmdCollateral(DoCommandFlags flags, CollateralAction action, uint32_t subject, Lender lender, CompanyID issuer, ShareCount shares, Money amount)
{
	const AssetRef asset{AssetKind::Shares, issuer, shares.base()};
	const DebtRefusal refusal = QuoteCollateralAction(_current_company, action, subject, lender, asset, amount, StockQueryBasis::Now);
	if (refusal != DebtRefusal::None) return MakeDebtError(refusal, action == CollateralAction::Bid ? -amount : Money{0});

	if (flags.Test(DoCommandFlag::Execute)) ExecuteCollateralAction(_current_company, action, subject, lender, asset, amount);
	return CommandCost(EXPENSES_OTHER);
}
