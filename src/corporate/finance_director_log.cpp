/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file finance_director_log.cpp The finance director's decisions in words, for the debug log. */

#include "../stdafx.h"
#include "bank_func.h"
#include "corporate_text.h"
#include "credit_calc.h"
#include "finance_director_calc.h"
#include "finance_director_log.h"
#include "stock_calc.h"

#include "../safeguards.h"

/**
 * Describe what an action on the company's own shares or on other companies' shares does, for the log.
 * @param action The action.
 * @return The text, e.g. "buys 480 of company 1 at 212.50"; empty for an action of another kind.
 */
static std::string DescribeShareAction(const DirectorAction &action)
{
	switch (action.kind) {
		case DirectorActionKind::Ipo: return fmt::format("lists {} new shares at {}", action.amount, FormatLogPrice(action.price));
		case DirectorActionKind::Issue: return fmt::format("issues {} new shares at {}", action.amount, FormatLogPrice(action.price));
		case DirectorActionKind::Buyback: return fmt::format("buys back {} shares at {}", action.amount, FormatLogPrice(action.price));
		case DirectorActionKind::InjectFortune: return fmt::format("injects {} of the founder's fortune at {} per share", FormatLogMoney(action.amount), FormatLogPrice(action.price));
		case DirectorActionKind::SetDividend: return fmt::format("sets the dividend to {} (was {})", FormatLogPrice(SharePrice{action.amount}), FormatLogPrice(action.price));
		case DirectorActionKind::Buy: return fmt::format("buys {} of company {} at {}", action.amount, action.other, FormatLogPrice(action.price));
		case DirectorActionKind::Sell: return fmt::format("sells {} of company {} at {}", action.amount, action.other, FormatLogPrice(action.price));
		case DirectorActionKind::Merge: return fmt::format("merges company {}, net cost {}", action.other, FormatLogMoney(-action.cash));
		default: return {};
	}
}

/**
 * Describe what an action on the company's debts or on control does, for the log.
 * @param action The action.
 * @return The text, e.g. "draws 300k from Union Commercial Bank".
 */
static std::string DescribeCreditAction(const DirectorAction &action)
{
	const std::string terms = fmt::format("{} at {} for {} months", FormatLogMoney(action.terms.principal), FormatLogPercent(action.terms.rate), action.terms.term_months);
	switch (action.kind) {
		case DirectorActionKind::Draw: return fmt::format("draws {} from {}", FormatLogMoney(action.amount), GetLenderName(action.lender));
		case DirectorActionKind::Repay: return fmt::format("repays {} to {}", FormatLogMoney(action.amount), GetLenderName(action.lender));
		case DirectorActionKind::IssueBond: return fmt::format("sells a {}-year bond of {} at {}", action.subject, FormatLogMoney(action.amount), FormatLogPercent(action.detail));
		case DirectorActionKind::RedeemBond: return fmt::format("redeems bond #{} for {}", action.subject, FormatLogMoney(-action.cash));
		case DirectorActionKind::OfferLoan: return fmt::format("offers company {} a loan of {}", action.other, terms);
		case DirectorActionKind::RequestLoan: return fmt::format("asks company {} for a loan of {}", action.other, terms);
		case DirectorActionKind::AcceptLoan: return fmt::format("accepts {} #{} of company {}: {}", action.reason == DirectorReason::AcceptRequest ? "loan request" : "loan offer", action.subject, action.other, terms);
		case DirectorActionKind::DeclineLoan: return fmt::format("declines loan offer #{} of company {}: {}", action.subject, action.other, terms);
		case DirectorActionKind::RepayLoan: return fmt::format("repays {} of loan #{} to company {}", FormatLogMoney(action.amount), action.subject, action.other);
		case DirectorActionKind::Pledge: return fmt::format("pledges {} shares of company {} to {}", action.amount, action.other, GetLenderName(action.lender));
		case DirectorActionKind::Release: return fmt::format("releases lien #{} on {} shares of company {} at {}", action.subject, action.amount, action.other, GetLenderName(action.lender));
		case DirectorActionKind::Bid: return fmt::format("bids {} in auction #{} of shares of company {}", FormatLogMoney(action.amount), action.subject, action.other);
		case DirectorActionKind::LaunchTender:
		case DirectorActionKind::RaiseTender: {
			const std::string financing = action.borrow > 0 ? fmt::format(", {} borrowed from {}", FormatLogMoney(action.borrow), GetLenderName(action.lender)) : std::string{", paid in cash"};
			const std::string what = action.kind == DirectorActionKind::LaunchTender ? fmt::format("launches a tender offer for company {}", action.other) : fmt::format("raises tender offer #{} for company {}", action.subject, action.other);
			return fmt::format("{}: {} shares at {}, condition more than {}{}", what, action.amount, FormatLogPrice(action.price), FormatLogPercent(action.condition), financing);
		}
		case DirectorActionKind::WithdrawTender: return fmt::format("withdraws tender offer #{} for company {} at {}", action.subject, action.other, FormatLogPrice(action.price));
		case DirectorActionKind::TenderShares: return fmt::format("tenders {} shares of company {} to offer #{} at {}", action.amount, action.other, action.subject, FormatLogPrice(action.price));
		case DirectorActionKind::File: return "files for restructuring";
		case DirectorActionKind::RepayRestructured: return fmt::format("repays {} of restructured loan #{} early", FormatLogMoney(action.amount), action.subject);
		case DirectorActionKind::BuyCompany: return fmt::format("buys company {} in liquidation for {}", action.other, FormatLogMoney(action.amount));
		default: return "does nothing";
	}
}

/**
 * Describe what an action does, for the log.
 * @param action The action.
 * @return The text.
 */
static std::string DescribeWhat(const DirectorAction &action)
{
	std::string text = DescribeShareAction(action);
	return text.empty() ? DescribeCreditAction(action) : text;
}

/**
 * Describe why an action on the company's own shares or on other companies' shares is taken.
 * @param action The action.
 * @param snapshot What the director saw.
 * @return The text; empty for a reason of another rule.
 */
static std::string DescribeShareReason(const DirectorAction &action, const DirectorSnapshot &snapshot)
{
	const DirectorOwnCompany &own = snapshot.own;
	const DirectorFinances finances = AssessDirectorFinances(own);
	const std::string spare = FormatLogMoney(finances.spare);
	const std::string founder = FormatLogPercent(GetStakeShare(own.founder_shares, own.total_shares));
	const std::string detail = FormatLogPercent(action.detail);
	const std::string_view signed_plus = action.detail > 0 ? "+" : "";
	switch (action.reason) {
		case DirectorReason::ListForCapital: return fmt::format("short of capital: loan {} of {}, spare cash {}; founder's stake {}{} once listed", FormatLogMoney(own.loan), FormatLogMoney(own.max_loan), spare, signed_plus, detail);
		case DirectorReason::ListWhileSharesAreDear: return fmt::format("shares are dear: the market pays {}; founder's stake {}{} once listed", FormatLogMultiple(snapshot.market_multiple), signed_plus, detail);
		case DirectorReason::ListAtOnce: return fmt::format("a raider lists as soon as it may; founder's stake {}{} once listed", signed_plus, detail);
		case DirectorReason::ListWhenCalm: return fmt::format("eligible for {} months, the economy is calm; founder's stake {}{} once listed", snapshot.memory.months_eligible + 1, signed_plus, detail);
		case DirectorReason::ListAfterWaiting: return fmt::format("eligible for {} months, waited long enough; founder's stake {}{} once listed", snapshot.memory.months_eligible + 1, signed_plus, detail);
		case DirectorReason::IssueForCapital: return fmt::format("short of capital: spare cash {}, market sentiment {}{}", spare, signed_plus, detail);
		case DirectorReason::IssueWhileSharesAreDear: return fmt::format("shares are dear: the market pays {}, sentiment {}{}, founder {}", FormatLogMultiple(snapshot.market_multiple), signed_plus, detail, founder);
		case DirectorReason::DividendStart: return fmt::format("pays out {} of earnings {}, retained earnings {}, spare cash {}", detail, FormatLogMoney(own.annual_earnings), FormatLogMoney(own.retained_earnings), spare);
		case DirectorReason::DividendRaise: return fmt::format("earnings {} allow {} payout, retained earnings {}, spare cash {}", FormatLogMoney(own.annual_earnings), detail, FormatLogMoney(own.retained_earnings), spare);
		case DirectorReason::DividendTrim: return fmt::format("earnings {} no longer cover the dividend", FormatLogMoney(own.annual_earnings));
		case DirectorReason::DividendCutCashTight: return fmt::format("cash tight: spare cash {}", spare);
		case DirectorReason::DividendCutProfits:
			if (own.arrears > 0) return fmt::format("in arrears ({} overdue): no dividends", FormatLogMoney(own.arrears));
			return fmt::format("retained earnings {} no longer cover a quarter of it", FormatLogMoney(own.retained_earnings));
		case DirectorReason::DividendDefence: return fmt::format("defence: company {} holds {}", action.other, detail);
		case DirectorReason::BuybackDefence: return fmt::format("defence: company {} holds {}, founder {}", action.other, detail, founder);
		case DirectorReason::InjectDefence: return fmt::format("defence: company {} holds {}, founder {}", action.other, detail, founder);
		case DirectorReason::BuyOutlook: return fmt::format("outlook and dividend {} a year, spare cash {}", detail, spare);
		case DirectorReason::BuyTowardsControl: return fmt::format("raid: stake {} after the purchase, spare cash {}", detail, spare);
		case DirectorReason::BuyToehold: return fmt::format("toehold: stake {} after the purchase, from which a tender offer may follow, spare cash {}", detail, spare);
		case DirectorReason::SellOvervalued: return fmt::format("overvalued {}", detail);
		case DirectorReason::SellOutlook: return fmt::format("outlook and dividend {} a year", detail);
		case DirectorReason::SellForCash: return fmt::format("needs cash: spare cash {}", spare);
		case DirectorReason::SellWeakIssuer: return "the company stopped paying dividends or makes losses";
		case DirectorReason::MergeControlled: return fmt::format("controls {}, spare cash {}", detail, spare);
		default: return {};
	}
}

/**
 * Describe why an action of the credit and control rules is taken.
 * @param action The action.
 * @param snapshot What the director saw.
 * @return The text.
 */
static std::string DescribeCreditReason(const DirectorAction &action, const DirectorSnapshot &snapshot)
{
	const DirectorOwnCompany &own = snapshot.own;
	const DirectorCredit &credit = snapshot.credit;
	const std::string detail = FormatLogPercent(action.detail);
	const std::string debt = fmt::format("debt {} of asset value {}", FormatLogMoney(own.loan), FormatLogMoney(credit.asset_value));
	switch (action.reason) {
		case DirectorReason::BorrowForBusiness: return fmt::format("the business spent its cash ({}) and its Crown loan, earns {} on its vehicles against a rate of {}; {}", FormatLogMoney(own.cash), FormatLogMoney(credit.ebit), detail, debt);
		case DirectorReason::BorrowForDeal: return fmt::format("pays for a deal; debt {} of the asset value afterwards", detail);
		case DirectorReason::BorrowToMeetDue: return fmt::format("a debt falls due and this bank lends at {}", detail);
		case DirectorReason::RepayIdleCash: return fmt::format("cash {} piled up, the dearest debt at {} goes first", FormatLogMoney(own.cash), detail);
		case DirectorReason::RepayDeleverage: return fmt::format("{} is above what a {} thinks healthy in this phase of the cycle", debt, GetDirectorProfile(snapshot.personality).name);
		case DirectorReason::RepayCovenant: return fmt::format("Meridian Capital's covenants are close (rated {}, {}): paid down before it calls", GetCreditGradeName(credit.grade), debt);
		case DirectorReason::RepayDue: return "falls due soon: met in good time";
		case DirectorReason::RepayRefinanced: return fmt::format("refinanced by a cheaper loan from a company; the bank charged {}", detail);
		case DirectorReason::IssueBondForBusiness: return fmt::format("long fixed-rate money for the business while the base rate is {}", FormatLogPercent(credit.base_rate));
		case DirectorReason::IssueBondToTermOut: return fmt::format("bank debt termed out at a fixed rate while the base rate is {}", FormatLogPercent(credit.base_rate));
		case DirectorReason::IssueBondToRefinance: return fmt::format("a bond is refinanced in good time; base rate {}", FormatLogPercent(credit.base_rate));
		case DirectorReason::RedeemRefinanced: return fmt::format("repaid from the new bond, coupon was {}", detail);
		case DirectorReason::RedeemIdleCash: return fmt::format("cash piled up, coupon {}", detail);
		case DirectorReason::PledgeForLimit: return fmt::format("raises the bank's limit for the business's need; debt {} of the asset value", detail);
		case DirectorReason::ReleaseUnneeded: return "the bank lends nothing now";
		case DirectorReason::OfferToRival: return fmt::format("idle cash lent to a sound rival that used its credit, cheaper than its bank; spare cash {}", FormatLogMoney(AssessDirectorFinances(own).spare));
		case DirectorReason::OfferToWeakRival: return "a weak rival: a default would turn the claim into its shares";
		case DirectorReason::OfferSecured: return fmt::format("idle cash lent to a rival below its grade against {} shares of company {}, auctioned on a default", action.terms.security.quantity, action.terms.security.issuer);
		case DirectorReason::AskForLoan: return "the business needs money no bank lends cheaply";
		case DirectorReason::AskForDealLoan: return "a raid's toehold costs more than the raid's own money";
		case DirectorReason::AcceptRequest: return fmt::format("a sound borrower at {}, within the lending budget", detail);
		case DirectorReason::AcceptOffer: return fmt::format("cheaper than the banks at {}, for money the company needs or for dearer bank debt it repays", detail);
		case DirectorReason::DeclineUnneeded: return "the company does not need the money";
		case DirectorReason::DeclineTooDear: return fmt::format("the banks lend for less than {}", detail);
		case DirectorReason::DeclineControlRisk: return fmt::format("the lender holds {}: a default could hand it control", detail);
		case DirectorReason::DeclineUnsound: return "the borrower is not sound enough for the rate";
		case DirectorReason::DeclineNoBudget: return "no cash to spare for it";
		case DirectorReason::DeclineRefused: return "the terms no longer stand";
		case DirectorReason::RepayCompanyLoan: return fmt::format("cash piled up, the dearest debt at {} goes first", detail);
		case DirectorReason::TenderForControl: return fmt::format("control in reach: the bankers give it {}", detail);
		case DirectorReason::TenderContest: return fmt::format("the company is in play and worth more to it: the bankers give it {}", detail);
		case DirectorReason::TenderRaise: return fmt::format("outbid or short of acceptances: still worth it, the bankers give it {}", detail);
		case DirectorReason::TenderWithdraw: return "outbid, and the target is not worth more to it";
		case DirectorReason::TenderSharesToOffer: return fmt::format("the offer pays {} over what the shares are worth", detail);
		case DirectorReason::BidForStake: return fmt::format("the lot lifts its stake to {}", detail);
		case DirectorReason::BidAsInvestment: return fmt::format("a sound issuer, {} below its market value", detail);
		case DirectorReason::BuyCompanyForSale: return fmt::format("its business earns {} of the price a year", detail);
		case DirectorReason::CureArrears: return fmt::format("{} overdue: cured before anything else", FormatLogMoney(std::max(credit.distress.arrears, own.arrears)));
		case DirectorReason::SellToCureArrears: return fmt::format("{} overdue: shareholdings pay it", FormatLogMoney(std::max(credit.distress.arrears, own.arrears)));
		case DirectorReason::InjectToCureArrears: return fmt::format("{} overdue: the founder pays in", FormatLogMoney(std::max(credit.distress.arrears, own.arrears)));
		case DirectorReason::FileForRestructuring: return fmt::format("{} overdue, default in {} month(s), cash, shareholdings, fortune and the Crown cannot pay it; the founder keeps {}",
				FormatLogMoney(action.amount), credit.distress.months_to_deadline, detail);
		case DirectorReason::RepayRestructuredEarly: return "on probation, cash piled up";
		default: return "no reason";
	}
}

/**
 * Describe why an action is taken, for the log: the rule and the figures it decided on.
 * @param action The action.
 * @param snapshot What the director saw.
 * @return The text, e.g. "outlook and dividend 3.1% a year, spare cash 1.2M".
 */
static std::string DescribeWhy(const DirectorAction &action, const DirectorSnapshot &snapshot)
{
	std::string text = DescribeShareReason(action, snapshot);
	return text.empty() ? DescribeCreditReason(action, snapshot) : text;
}

/**
 * Describe an action for the log: what it does and why.
 * @param action The action.
 * @param snapshot What the director saw when it decided.
 * @return The text, e.g. "buys 480 of company 1 at 212.50 - outlook and dividend 3.1% a year, spare cash 1.2M".
 */
std::string DescribeDirectorAction(const DirectorAction &action, const DirectorSnapshot &snapshot)
{
	return fmt::format("{} - {}", DescribeWhat(action), DescribeWhy(action, snapshot));
}
