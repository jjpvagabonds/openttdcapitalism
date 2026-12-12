/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file finance_director_act.cpp How a finance director acts: the markets answered by the systems' own
 * quotes and previews, the check of an action against the system's quote before it is executed, and its
 * execution as an ordinary command of the company (Command<>::Do() under a backup of #_current_company, the
 * way upstream's game loop acts for other companies: autoreplace, towns). Every client runs the same
 * commands in the same tick; nothing goes over the network.
 */

#include "../stdafx.h"
#include "bank_cmd.h"
#include "bank_func.h"
#include "debt_cmd.h"
#include "debt_func.h"
#include "finance_director_shell.h"
#include "insolvency_cmd.h"
#include "insolvency_func.h"
#include "stock_cmd.h"
#include "stock_func.h"
#include "tender_cmd.h"
#include "tender_func.h"

#include "../command_func.h"
#include "../company_func.h"
#include "../core/backup_type.hpp"
#include "../economy_cmd.h"
#include "../strings_func.h"

#include "../safeguards.h"

/**
 * Prepare the markets of a company; gathers its fundamentals once for the exchange's capital quotes.
 * @param company The director's company.
 */
GameDirectorMarkets::GameDirectorMarkets(CompanyID company) : company(company), capital(company) {}

StockQuote GameDirectorMarkets::QuoteTrade(StockTradeAction action, CompanyID issuer, ShareCount shares) const
{
	return QuoteStockTrade(this->company, action, issuer, shares);
}

StockOrderPreview GameDirectorMarkets::PreviewCapital(StockCapitalAction action, int64_t amount) const
{
	return this->capital.Preview(action, amount);
}

BankPreview GameDirectorMarkets::PreviewBank(Lender lender, BankAction action, Money amount) const
{
	return PreviewBankAction(this->company, lender, action, amount, StockQueryBasis::Now);
}

BondPreview GameDirectorMarkets::PreviewBondIssue(uint8_t years, Money face) const
{
	return PreviewBondAction(this->company, BondAction::Issue, years, face, StockQueryBasis::Now);
}

CompanyLoanQuote GameDirectorMarkets::QuoteLoan(CompanyLoanAction action, CompanyID counterparty, uint32_t subject, const CompanyLoanTerms &terms) const
{
	return QuoteCompanyLoanAction(this->company, action, counterparty, subject, terms, StockQueryBasis::Now);
}

CollateralPreview GameDirectorMarkets::PreviewPledge(Lender lender, CompanyID issuer, ShareCount shares) const
{
	return PreviewCollateralAction(this->company, CollateralAction::Pledge, 0, lender, AssetRef{AssetKind::Shares, issuer, shares.base()}, StockQueryBasis::Now);
}

TenderPreview GameDirectorMarkets::PreviewTender(const TenderRequest &request) const
{
	return PreviewTenderAction(this->company, request);
}

/**
 * Get the capital action of the exchange that executes a director's action on its own shares.
 * @param kind The director's action; one on the company's own shares.
 * @return The capital action.
 */
static StockCapitalAction GetCapitalAction(DirectorActionKind kind)
{
	switch (kind) {
		case DirectorActionKind::Ipo: return StockCapitalAction::Ipo;
		case DirectorActionKind::Issue: return StockCapitalAction::Issue;
		case DirectorActionKind::Buyback: return StockCapitalAction::Buyback;
		case DirectorActionKind::InjectFortune: return StockCapitalAction::InjectFortune;
		case DirectorActionKind::SetDividend: return StockCapitalAction::SetDividend;
		default: NOT_REACHED();
	}
}

/**
 * Get the action of the loan command that executes a director's action on a loan between companies.
 * @param kind The director's action; one on a loan between companies.
 * @return The loan action.
 */
static CompanyLoanAction GetLoanAction(DirectorActionKind kind)
{
	switch (kind) {
		case DirectorActionKind::OfferLoan: return CompanyLoanAction::Offer;
		case DirectorActionKind::RequestLoan: return CompanyLoanAction::Request;
		case DirectorActionKind::AcceptLoan: return CompanyLoanAction::Accept;
		case DirectorActionKind::DeclineLoan: return CompanyLoanAction::Decline;
		case DirectorActionKind::RepayLoan: return CompanyLoanAction::Repay;
		default: NOT_REACHED();
	}
}

/**
 * Get the request of the tender command that executes a director's action on a tender offer.
 * @param action The director's action; one on a tender offer.
 * @return The request.
 */
static TenderRequest GetTenderRequest(const DirectorAction &action)
{
	TenderRequest request;
	switch (action.kind) {
		case DirectorActionKind::LaunchTender: request.action = TenderAction::Launch; break;
		case DirectorActionKind::RaiseTender: request.action = TenderAction::Raise; break;
		case DirectorActionKind::WithdrawTender: request.action = TenderAction::Withdraw; break;
		case DirectorActionKind::TenderShares: request.action = TenderAction::Tender; break;
		default: NOT_REACHED();
	}
	request.offer = action.subject;
	request.target = action.kind == DirectorActionKind::LaunchTender ? action.other : CompanyID::Invalid();
	request.price = action.price;
	request.shares = ShareCount{action.amount};
	request.condition = action.condition;
	request.lender = action.lender;
	request.borrow = action.borrow;
	return request;
}

/**
 * Get the terms a loan command carries for a director's action: the amount of a repayment is its principal.
 * @param action The director's action on a loan between companies.
 * @return The terms.
 */
static CompanyLoanTerms GetLoanTerms(const DirectorAction &action)
{
	if (action.kind != DirectorActionKind::RepayLoan) return action.terms;
	CompanyLoanTerms terms;
	terms.principal = action.amount;
	return terms;
}

/**
 * Ask the system whether it accepts an action now, as the command will.
 * @param company The director's company.
 * @param action The action.
 * @return The name of the system's refusal; empty when the action is accepted.
 */
std::string GetDirectorActionRefusal(CompanyID company, const DirectorAction &action)
{
	switch (action.kind) {
		case DirectorActionKind::Buy:
		case DirectorActionKind::Sell: {
			const StockQuote quote = QuoteStockTrade(company, action.kind == DirectorActionKind::Buy ? StockTradeAction::Buy : StockTradeAction::Sell, action.other, ShareCount{action.amount});
			return quote.IsAllowed() ? std::string{} : std::string{GetStockRefusalName(quote.refusal)};
		}
		case DirectorActionKind::Merge: {
			const StockQuote quote = QuoteStockMerger(company, action.other, StockQueryBasis::Now);
			return quote.IsAllowed() ? std::string{} : std::string{GetStockRefusalName(quote.refusal)};
		}
		case DirectorActionKind::Ipo:
		case DirectorActionKind::Issue:
		case DirectorActionKind::Buyback:
		case DirectorActionKind::InjectFortune:
		case DirectorActionKind::SetDividend: {
			const StockQuote quote = QuoteStockCapitalAction(company, GetCapitalAction(action.kind), action.amount, StockQueryBasis::Now);
			return quote.IsAllowed() ? std::string{} : std::string{GetStockRefusalName(quote.refusal)};
		}
		case DirectorActionKind::Draw:
		case DirectorActionKind::Repay: {
			const BankQuote quote = QuoteBankAction(company, action.lender, action.kind == DirectorActionKind::Draw ? BankAction::Draw : BankAction::Repay, Money{action.amount}, StockQueryBasis::Now);
			return quote.IsAllowed() ? std::string{} : std::string{GetBankRefusalName(quote.refusal)};
		}
		case DirectorActionKind::IssueBond:
		case DirectorActionKind::RedeemBond: {
			const bool issue = action.kind == DirectorActionKind::IssueBond;
			const BondQuote quote = QuoteBondAction(company, issue ? BondAction::Issue : BondAction::Redeem, action.subject, issue ? Money{action.amount} : Money{0}, StockQueryBasis::Now);
			return quote.IsAllowed() ? std::string{} : std::string{GetDebtRefusalName(quote.refusal)};
		}
		case DirectorActionKind::OfferLoan:
		case DirectorActionKind::RequestLoan:
		case DirectorActionKind::AcceptLoan:
		case DirectorActionKind::DeclineLoan:
		case DirectorActionKind::RepayLoan: {
			const CompanyLoanQuote quote = QuoteCompanyLoanAction(company, GetLoanAction(action.kind), action.other, action.subject, GetLoanTerms(action), StockQueryBasis::Now);
			return quote.IsAllowed() ? std::string{} : std::string{GetDebtRefusalName(quote.refusal)};
		}
		case DirectorActionKind::Pledge:
		case DirectorActionKind::Release:
		case DirectorActionKind::Bid: {
			const CollateralAction collateral = action.kind == DirectorActionKind::Pledge ? CollateralAction::Pledge : (action.kind == DirectorActionKind::Release ? CollateralAction::Release : CollateralAction::Bid);
			const AssetRef asset = action.kind == DirectorActionKind::Pledge ? AssetRef{AssetKind::Shares, action.other, action.amount} : AssetRef{};
			const DebtRefusal refusal = QuoteCollateralAction(company, collateral, action.subject, action.lender, asset, action.kind == DirectorActionKind::Bid ? Money{action.amount} : Money{0}, StockQueryBasis::Now);
			return refusal == DebtRefusal::None ? std::string{} : std::string{GetDebtRefusalName(refusal)};
		}
		case DirectorActionKind::LaunchTender:
		case DirectorActionKind::RaiseTender:
		case DirectorActionKind::WithdrawTender:
		case DirectorActionKind::TenderShares: {
			const TenderQuote quote = QuoteTenderAction(company, GetTenderRequest(action));
			return quote.IsAllowed() ? std::string{} : std::string{GetTenderRefusalName(quote.refusal)};
		}
		case DirectorActionKind::File:
		case DirectorActionKind::RepayRestructured: {
			const bool file = action.kind == DirectorActionKind::File;
			const InsolvencyActionQuote quote = QuoteInsolvencyAction(company, file ? InsolvencyAction::File : InsolvencyAction::RepayRestructured, file ? 0 : action.subject, file ? Money{0} : Money{action.amount});
			return quote.IsAllowed() ? std::string{} : std::string{GetInsolvencyRefusalName(quote.refusal)};
		}
		case DirectorActionKind::BuyCompany: {
			for (const CompanyForSale &sale : GetCompaniesForSale(company)) {
				if (sale.company != action.other) continue;
				if (!sale.asked || sale.refusal != INVALID_STRING_ID) return "not for sale to it";
				/* A player's purchase is checked against its cash by the command framework (DoCommandP); the game loop's is not (M2 review). */
				return GetAvailableMoney(company) >= sale.price ? std::string{} : std::string{"not enough cash"};
			}
			return "not for sale";
		}
		default:
			return "unknown action";
	}
}

/**
 * Execute an action as a command of the company, as the game loop does for other actors. Corporate commands
 * move money through the ledger themselves; upstream's purchase of a company returns its price, which the
 * game loop must book itself (as autoreplace books what its commands return).
 * @param company The director's company.
 * @param action The action.
 * @return The command's result.
 */
CommandCost ExecuteDirectorAction(CompanyID company, const DirectorAction &action)
{
	AutoRestoreBackup cur_company(_current_company, company);
	const DoCommandFlags execute{DoCommandFlag::Execute};
	switch (action.kind) {
		case DirectorActionKind::Buy: return Command<CMD_STOCK_TRADE>::Do(execute, StockTradeAction::Buy, action.other, ShareCount{action.amount});
		case DirectorActionKind::Sell: return Command<CMD_STOCK_TRADE>::Do(execute, StockTradeAction::Sell, action.other, ShareCount{action.amount});
		case DirectorActionKind::Merge: return Command<CMD_STOCK_CONTROL>::Do(execute, StockControlAction::Merge, action.other);
		case DirectorActionKind::Ipo:
		case DirectorActionKind::Issue:
		case DirectorActionKind::Buyback:
		case DirectorActionKind::InjectFortune:
		case DirectorActionKind::SetDividend:
			return Command<CMD_STOCK_CAPITAL>::Do(execute, GetCapitalAction(action.kind), action.amount);
		case DirectorActionKind::Draw: return Command<CMD_BANK_FACILITY>::Do(execute, BankAction::Draw, action.lender, Money{action.amount});
		case DirectorActionKind::Repay: return Command<CMD_BANK_FACILITY>::Do(execute, BankAction::Repay, action.lender, Money{action.amount});
		case DirectorActionKind::IssueBond: return Command<CMD_BOND>::Do(execute, BondAction::Issue, action.subject, Money{action.amount});
		case DirectorActionKind::RedeemBond: return Command<CMD_BOND>::Do(execute, BondAction::Redeem, action.subject, Money{0});
		case DirectorActionKind::OfferLoan:
		case DirectorActionKind::RequestLoan:
		case DirectorActionKind::AcceptLoan:
		case DirectorActionKind::DeclineLoan:
		case DirectorActionKind::RepayLoan: {
			const CompanyLoanTerms terms = GetLoanTerms(action);
			return Command<CMD_COMPANY_LOAN>::Do(execute, GetLoanAction(action.kind), action.other, action.subject, terms.principal, terms.rate, terms.term_months,
					terms.security.IsValid() ? terms.security.issuer : CompanyID::Invalid(), ShareCount{terms.security.quantity}, terms.keep_collateral);
		}
		case DirectorActionKind::Pledge: return Command<CMD_COLLATERAL>::Do(execute, CollateralAction::Pledge, uint32_t{0}, action.lender, action.other, ShareCount{action.amount}, Money{0});
		case DirectorActionKind::Release: return Command<CMD_COLLATERAL>::Do(execute, CollateralAction::Release, action.subject, Lender::End, CompanyID::Invalid(), ShareCount{0}, Money{0});
		case DirectorActionKind::Bid: return Command<CMD_COLLATERAL>::Do(execute, CollateralAction::Bid, action.subject, Lender::End, CompanyID::Invalid(), ShareCount{0}, Money{action.amount});
		case DirectorActionKind::LaunchTender:
		case DirectorActionKind::RaiseTender:
		case DirectorActionKind::WithdrawTender:
		case DirectorActionKind::TenderShares: {
			const TenderRequest request = GetTenderRequest(action);
			return Command<CMD_TENDER_OFFER>::Do(execute, request.action, request.offer, request.target, request.price, request.shares, request.condition, request.lender, request.borrow);
		}
		case DirectorActionKind::File: return Command<CMD_INSOLVENCY>::Do(execute, InsolvencyAction::File, uint32_t{0}, Money{0});
		case DirectorActionKind::RepayRestructured: return Command<CMD_INSOLVENCY>::Do(execute, InsolvencyAction::RepayRestructured, action.subject, Money{action.amount});
		case DirectorActionKind::BuyCompany: {
			const CommandCost result = Command<CMD_BUY_COMPANY>::Do(execute, action.other, false);
			if (result.Succeeded()) SubtractMoneyFromCompany(result);
			return result;
		}
		default: NOT_REACHED();
	}
}
