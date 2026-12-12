/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file debt_news.cpp What the debt instruments tell the players: the whole newspaper policy of
 * bonds, loans between companies, liens and auctions.
 *
 * Public news (NewsType::Economy), for every player, opening the auctions window when clicked: an auction
 * of seized shares opens (a rival's default is everybody's opportunity), is won by a rival, or sells to
 * the public. Advice (NewsType::Advice), only for the local company, with the deadline and the options,
 * opening the window to act in:
 *  - loans between companies (the loans window, the offer selected): another company offers it a loan or
 *    asks for one (the terms and when it lapses), again a fortnight before it lapses unanswered; its own
 *    offer is accepted, declined or lapses; a borrower misses a payment on its loan, or it misses one;
 *  - collateral: its pledged shares are seized (or kept by a lending company), or it seizes or keeps a
 *    borrower's (the loans window); it wins an auction (the auctions window);
 *  - bonds: one falls due within a year, and again within the distress horizon, while its cash does not
 *    cover it (the banking window).
 * Issues, coupons paid, redemptions and repayments, bids (sealed) and withdrawals are no news; a missed
 * coupon or principal is arrears, which the banks' newspaper reports. Everything here is display:
 * triggers are events and dates of the game state, so every client reports the same, each worded for its
 * own local company.
 */

#include "../stdafx.h"
#include "corporate_gui_common.h"
#include "corporate_news.h"
#include "debt_base.h"
#include "debt_func.h"

#include "../company_base.h"
#include "../company_func.h"
#include "../news_func.h"
#include "../openttd.h"
#include "../strings_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Get a company's name for a newspaper item.
 * @param company The company.
 * @return The name in the local language; "a former company" for one that does not exist.
 */
static std::string GetDebtNewsCompanyName(CompanyID company)
{
	return GetCorporateCompanyName(company);
}

/**
 * Find an open offer of a loan by its number, as the local company sees it.
 * @param offer The offer.
 * @return The offer, if it is open and concerns the local company.
 */
static std::optional<LoanOfferInfo> FindLocalLoanOffer(uint32_t offer)
{
	if (!Company::IsValidID(_local_company)) return std::nullopt;
	for (const LoanOfferInfo &info : GetLoanOffers(_local_company)) {
		if (info.id == offer) return info;
	}
	return std::nullopt;
}

/**
 * Advise the local company of an offer or a request addressed to it: who, how much, at what rate, for how
 * long, against what security, and until when it may answer.
 * @param info The offer.
 * @param reminder Whether this is the reminder before it lapses.
 */
static void AdviseLoanOffer(const LoanOfferInfo &info, bool reminder)
{
	const CompanyLoanTerms &t = info.proposal.terms;
	StringID text = info.proposal.by_lender ? STR_DEBT_ADVICE_LOAN_OFFERED : STR_DEBT_ADVICE_LOAN_REQUESTED;
	if (reminder) text = info.proposal.by_lender ? STR_DEBT_ADVICE_LOAN_OFFER_LAPSING : STR_DEBT_ADVICE_LOAN_REQUEST_LAPSING;
	AddCorporateNewsItem(GetEncodedString(text, GetDebtNewsCompanyName(info.from), t.principal, GetCorporatePercentString(t.rate), GetCorporateMonthsString(t.term_months),
			GetString(t.security.IsValid() ? STR_DEBT_ADVICE_LOAN_SECURED : STR_DEBT_ADVICE_LOAN_UNSECURED, t.security.quantity, GetDebtNewsCompanyName(t.security.issuer)),
			GetCorporateDateString(info.expires)), NewsType::Advice, CorporateNewsWindow::CompanyLoans, CompanyID::Invalid(), info.id);
}

/**
 * Tell the local company how an auction it bid in ended, when it did not win: who bought (or the public),
 * and whether its own bid even counted (a bidder in arrears or short of cash at the close is passed over).
 * The record of the auction says what was bid.
 * @param event The end of the auction: awarded, sold to the public or cancelled.
 */
static void AdviseLosingBidder(const DebtEvent &event)
{
	const CompanyID local = _local_company;
	if (!Company::IsValidID(local) || event.other == local || event.asset.kind != AssetKind::Shares) return;
	for (const AuctionResult &result : GetAuctionResults(local)) {
		if (result.id != event.id) continue;
		const auto bid = std::ranges::find(result.bids, local, &AuctionBid::bidder);
		if (bid == result.bids.end()) return;
		if (result.cancelled) {
			AddCorporateNewsItem(GetEncodedString(STR_DEBT_ADVICE_AUCTION_CANCELLED, event.asset.quantity, GetDebtNewsCompanyName(event.asset.issuer)), NewsType::Advice, CorporateNewsWindow::Auctions);
			return;
		}
		const std::string buyer = Company::IsValidID(result.winner) ? GetDebtNewsCompanyName(result.winner) : GetString(STR_DEBT_ADVICE_AUCTION_THE_PUBLIC);
		const StringID text = bid->amount >= result.price ? STR_DEBT_ADVICE_AUCTION_BID_VOID : STR_DEBT_ADVICE_AUCTION_LOST;
		AddCorporateNewsItem(GetEncodedString(text, event.asset.quantity, GetDebtNewsCompanyName(event.asset.issuer), bid->amount, buyer, result.price), NewsType::Advice, CorporateNewsWindow::Auctions);
		return;
	}
}

/**
 * Put an event of the debt instruments in the newspaper, if it is news.
 * @param event The event.
 */
void AnnounceDebtEvent(const DebtEvent &event)
{
	if (_game_mode == GM_MENU) return;
	const CompanyID local = _local_company;
	const bool playing = Company::IsValidID(local);
	switch (event.kind) {
		case DebtEventKind::AuctionOpened:
			if (event.asset.kind != AssetKind::Shares) break;
			/* A pledge seized by a creditor (a bank, or a lending company): its owner is told, and the item opens the lot. */
			if (playing && event.company == local && (event.lender != Lender::End || Company::IsValidID(event.other))) {
				AddCorporateNewsItem(GetEncodedString(STR_DEBT_ADVICE_PLEDGE_SEIZED, event.asset.quantity, GetDebtNewsCompanyName(event.asset.issuer)), NewsType::Advice,
						CorporateNewsWindow::Auctions, CompanyID::Invalid(), event.id);
				break;
			}
			AddCorporateNewsItem(GetEncodedString(STR_DEBT_NEWS_AUCTION_OPENED, event.asset.quantity, GetDebtNewsCompanyName(event.asset.issuer), GetDebtNewsCompanyName(event.company), event.amount),
					NewsType::Economy, CorporateNewsWindow::Auctions, CompanyID::Invalid(), event.id);
			break;
		case DebtEventKind::AuctionAwarded:
			if (event.asset.kind != AssetKind::Shares) break;
			if (playing && event.other == local) {
				AddCorporateNewsItem(GetEncodedString(STR_DEBT_ADVICE_AUCTION_WON, event.asset.quantity, GetDebtNewsCompanyName(event.asset.issuer), event.amount), NewsType::Advice, CorporateNewsWindow::Auctions);
				break;
			}
			AdviseLosingBidder(event);
			AddCorporateNewsItem(GetEncodedString(STR_DEBT_NEWS_AUCTION_AWARDED, GetDebtNewsCompanyName(event.other), event.amount, event.asset.quantity, GetDebtNewsCompanyName(event.asset.issuer)),
					NewsType::Economy, CorporateNewsWindow::Auctions);
			break;
		case DebtEventKind::SoldToPublic:
			if (event.asset.kind != AssetKind::Shares) break;
			AdviseLosingBidder(event);
			AddCorporateNewsItem(GetEncodedString(STR_DEBT_NEWS_SOLD_TO_PUBLIC, event.asset.quantity, GetDebtNewsCompanyName(event.asset.issuer), event.amount), NewsType::Economy, CorporateNewsWindow::Auctions);
			break;
		case DebtEventKind::LoanOffered:
		case DebtEventKind::LoanRequested:
			if (!playing || event.other != local) break;
			if (const std::optional<LoanOfferInfo> info = FindLocalLoanOffer(event.id); info.has_value()) AdviseLoanOffer(*info, false);
			break;
		case DebtEventKind::OfferAccepted:
			/* The proposer hears that its offer (or request) was taken up; the acceptor acted itself. */
			if (!playing || event.other != local) break;
			AddCorporateNewsItem(GetEncodedString(STR_DEBT_ADVICE_OFFER_ACCEPTED, GetDebtNewsCompanyName(event.company), event.amount), NewsType::Advice, CorporateNewsWindow::CompanyLoans);
			break;
		case DebtEventKind::OfferDeclined:
			if (!playing || event.other != local) break;
			AddCorporateNewsItem(GetEncodedString(STR_DEBT_ADVICE_OFFER_DECLINED, GetDebtNewsCompanyName(event.company), event.amount), NewsType::Advice, CorporateNewsWindow::CompanyLoans);
			break;
		case DebtEventKind::AuctionCancelled:
			AdviseLosingBidder(event);
			break;
		case DebtEventKind::OfferWithdrawn:
			/* The addressee hears that the proposal it could have answered is gone. */
			if (!playing || event.other != local) break;
			AddCorporateNewsItem(GetEncodedString(STR_DEBT_ADVICE_OFFER_WITHDRAWN, GetDebtNewsCompanyName(event.company), event.amount), NewsType::Advice, CorporateNewsWindow::CompanyLoans);
			break;
		case DebtEventKind::OfferVoid:
			if (!playing || (event.company != local && event.other != local)) break;
			AddCorporateNewsItem(GetEncodedString(STR_DEBT_ADVICE_OFFER_VOID, event.amount, GetDebtNewsCompanyName(event.company == local ? event.other : event.company)), NewsType::Advice,
					CorporateNewsWindow::CompanyLoans);
			break;
		case DebtEventKind::OfferLapsed:
			if (!playing || (event.company != local && event.other != local)) break;
			AddCorporateNewsItem(GetEncodedString(event.company == local ? STR_DEBT_ADVICE_OWN_OFFER_LAPSED : STR_DEBT_ADVICE_OFFER_LAPSED, GetDebtNewsCompanyName(event.company == local ? event.other : event.company), event.amount),
					NewsType::Advice, CorporateNewsWindow::CompanyLoans);
			break;
		case DebtEventKind::PaymentMissed:
			/* Only loans between companies name a lending company; a missed coupon or bank payment is arrears (bank_news.cpp). */
			if (!playing || !Company::IsValidID(event.other) || event.other == event.company) break;
			if (event.other == local) {
				AddCorporateNewsItem(GetEncodedString(STR_DEBT_ADVICE_BORROWER_MISSED, GetDebtNewsCompanyName(event.company), event.amount, COMPANY_LOAN_SEIZURE_MONTHS), NewsType::Advice, CorporateNewsWindow::CompanyLoans, CompanyID::Invalid(), event.id);
			}
			break;
		case DebtEventKind::ProceedsPaid:
			/* A lending company hears what the sale of its borrower's pledge paid it (a bank's share is the borrower's business). */
			if (!playing || event.other != local || event.company == local) break;
			AddCorporateNewsItem(GetEncodedString(STR_DEBT_ADVICE_PROCEEDS_RECEIVED, GetDebtNewsCompanyName(event.company), event.amount), NewsType::Advice, CorporateNewsWindow::CompanyLoans);
			break;
		case DebtEventKind::CollateralKept:
			if (!playing || event.asset.kind != AssetKind::Shares) break;
			if (event.company == local) {
				AddCorporateNewsItem(GetEncodedString(STR_DEBT_ADVICE_COLLATERAL_TAKEN, GetDebtNewsCompanyName(event.other), event.asset.quantity, GetDebtNewsCompanyName(event.asset.issuer)), NewsType::Advice,
						CorporateNewsWindow::CompanyLoans);
			} else if (event.other == local) {
				AddCorporateNewsItem(GetEncodedString(STR_DEBT_ADVICE_COLLATERAL_KEPT, event.asset.quantity, GetDebtNewsCompanyName(event.asset.issuer), GetDebtNewsCompanyName(event.company)), NewsType::Advice,
						CorporateNewsWindow::CompanyShares, event.asset.issuer);
			}
			break;
		default:
			break;
	}
}

/**
 * Remind the local company, a fortnight before it lapses (#COMPANY_LOAN_REMINDER_DAYS), of an offer or a
 * request addressed to it that it has not answered. Display only, from the debt market's daily work.
 */
void RemindLoanOffersLapsing()
{
	if (_game_mode == GM_MENU || !Company::IsValidID(_local_company)) return;
	for (const LoanOfferInfo &info : GetLoanOffers(_local_company)) {
		if (info.to != _local_company || info.expires != TimerGameEconomy::date + COMPANY_LOAN_REMINDER_DAYS) continue;
		AdviseLoanOffer(info, true);
	}
}

/**
 * Count the whole months from today to the first of a month.
 * @param date The first of a month.
 * @return The months; zero when it is not later.
 */
static int GetMonthsAhead(TimerGameEconomy::Date date)
{
	const TimerGameEconomy::YearMonthDay today = TimerGameEconomy::ConvertDateToYMD(TimerGameEconomy::date);
	const TimerGameEconomy::YearMonthDay then = TimerGameEconomy::ConvertDateToYMD(date);
	return std::max<int32_t>((then.year.base() - today.year.base()) * 12 + then.month - today.month, 0);
}

/**
 * Warn the local company, on the first of a month, of a bond or a loan from another company that falls
 * due in exactly one of the warning months ahead (#BOND_MATURITY_WARNING_MONTHS) while its cash does not
 * cover what is owed on it.
 * Display only, from the debt market's monthly work.
 * @param company The company; nothing happens unless it is the local one.
 */
void AdviseDebtMaturities(CompanyID company)
{
	if (_game_mode == GM_MENU || company != _local_company || !Company::IsValidID(company)) return;
	const Money cash = GetAvailableMoney(company);
	for (const BondInfo &info : GetCompanyBonds(company)) {
		const Bond &bond = info.bond;
		if (bond.HasMatured()) continue;
		const int months = GetMonthsAhead(bond.maturity);
		if (std::ranges::find(BOND_MATURITY_WARNING_MONTHS, months) == BOND_MATURITY_WARNING_MONTHS.end()) continue;
		const Money owed = bond.face + bond.coupons_overdue;
		if (owed <= cash) continue;
		AddCorporateNewsItem(GetEncodedString(STR_DEBT_ADVICE_BOND_MATURES, GetCorporateMonthsString(months), owed, bond.id, GetCorporateDateString(bond.maturity), cash), NewsType::Advice,
				CorporateNewsWindow::Banking, company);
	}
	/* Loans from other companies fall due as bonds do: unpaid at maturity they are arrears, and the lender seizes what was pledged. */
	for (const CompanyLoanInfo &info : GetCompanyLoans(company)) {
		const CompanyLoan &loan = info.loan;
		if (loan.borrower != company || loan.principal <= 0) continue;
		const int months = GetMonthsAhead(loan.maturity);
		if (std::ranges::find(BOND_MATURITY_WARNING_MONTHS, months) == BOND_MATURITY_WARNING_MONTHS.end()) continue;
		if (loan.principal <= cash) continue;
		AddCorporateNewsItem(GetEncodedString(STR_DEBT_ADVICE_LOAN_MATURES, GetCorporateMonthsString(months), loan.principal, GetDebtNewsCompanyName(loan.lender), GetCorporateDateString(loan.maturity), cash),
				NewsType::Advice, CorporateNewsWindow::CompanyLoans, CompanyID::Invalid(), loan.id);
	}
}
