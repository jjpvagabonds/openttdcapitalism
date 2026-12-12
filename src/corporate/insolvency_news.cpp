/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file insolvency_news.cpp What the court tells the players: the whole newspaper policy of the
 * insolvency ladder.
 *
 * Public news (NewsType::Economy), for the other players: a company is put before the court (with the
 * settlement's date), a restructuring is settled (who lost what, the founder's share; a filing is settled
 * at once, so the settlement is its news), a company is put into liquidation (its price and the end of
 * the sale: an opportunity for every rival), its assets go to auction, it is sold or wound up (what its
 * creditors recovered). Advice (NewsType::Advice), for the local company only and instead of the public
 * item, at every step: what happens next and when, and what it can still do; and, once, when it falls
 * into distress before any arrears (more due within the distress horizon than its cash and the Crown's
 * headroom: AdviseInsolvencyDistress()).
 * Everything here is display: the triggers are game state, so every client reports the same, each
 * worded for its own local company.
 */

#include "../stdafx.h"
#include "corporate_gui_common.h"
#include "corporate_news.h"
#include "insolvency_base.h"

#include "../company_base.h"
#include "../company_func.h"
#include "../news_func.h"
#include "../openttd.h"
#include "../strings_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * The company the local player played until the court put it into liquidation (a single player then
 * watches as a spectator): its last news is still the player's own. Local display state, not saved.
 */
static CompanyID _liquidated_local_company = CompanyID::Invalid();

/** The local company the distress advice was given to, until it is out of distress. Local display state, not saved. */
static CompanyID _distress_advised = CompanyID::Invalid();

/** Forget what the newspaper remembers, before a new game or a load. */
void ResetInsolvencyNews()
{
	_liquidated_local_company = CompanyID::Invalid();
	_distress_advised = CompanyID::Invalid();
}

/**
 * Get a company's name for a newspaper item.
 * @param company The company; must exist.
 * @return The name in the local language.
 */
static std::string GetInsolvencyNewsName(CompanyID company)
{
	return GetString(STR_COMPANY_NAME, company);
}

/**
 * Format a share for a newspaper text.
 * @param share The share.
 * @return E.g. "42.50%".
 */
static std::string GetInsolvencyNewsPercent(BasisPoints share)
{
	return GetString(STR_CORPORATE_PERCENT, share.base(), 2);
}

/**
 * Get the months from today to a date, for a newspaper text.
 * @param date The date.
 * @return The months; at least one.
 */
static uint GetMonthsFromToday(TimerGameEconomy::Date date)
{
	const TimerGameEconomy::YearMonthDay today = TimerGameEconomy::ConvertDateToYMD(TimerGameEconomy::date);
	const TimerGameEconomy::YearMonthDay then = TimerGameEconomy::ConvertDateToYMD(date);
	return static_cast<uint>(std::max<int32_t>((then.year.base() - today.year.base()) * 12 + then.month - today.month, 1));
}

/**
 * Check whether an event concerns the local player's own company (or the one it played until it was put into liquidation).
 * @param company The company of the event.
 * @return True when the advice is the local player's.
 */
static bool IsLocalPlayersCompany(CompanyID company)
{
	return company == _local_company || company == _liquidated_local_company;
}

/**
 * Tell the local company what restructuring proceedings will do and when, from the court's preview.
 * @param company The company.
 */
static void AdviseProceedings(CompanyID company)
{
	const RestructuringPreview preview = PreviewRestructuring(company);
	AddCorporateNewsItem(GetEncodedString(STR_INSOLVENCY_ADVICE_PROCEEDINGS, GetMonthsFromToday(preview.settlement), preview.plan.termed, preview.plan.converted,
			GetInsolvencyNewsPercent(preview.plan.founder_stake_before), GetInsolvencyNewsPercent(preview.plan.founder_stake_after), preview.plan.written_off), NewsType::Advice, CorporateNewsWindow::Banking, company);
}

/**
 * Tell the local company what its restructuring did and what its probation means.
 * @param event The settlement.
 */
static void AdviseSettled(const InsolvencyEvent &event)
{
	Money installment = 0;
	for (const RestructuredLoanInfo &info : GetRestructuredLoans(event.company)) {
		if (info.loan.debtor == event.company) installment += info.next_installment;
	}
	AddCorporateNewsItem(GetEncodedString(STR_INSOLVENCY_ADVICE_SETTLED, GetInsolvencyNewsPercent(event.stake_after), event.paid, INSOLVENCY_PAYMENT_HOLIDAY_MONTHS, installment,
			INSOLVENCY_PROBATION_MONTHS, INSOLVENCY_RESTRUCTURING_INTERVAL_MONTHS / 12), NewsType::Advice, CorporateNewsWindow::Banking, event.company);
}

/**
 * Put an event of the court in the newspaper, and advise the local company.
 * @param event The event.
 */
void AnnounceInsolvencyEvent(const InsolvencyEvent &event)
{
	if (_game_mode == GM_MENU || !Company::IsValidID(event.company)) return;
	const bool local = IsLocalPlayersCompany(event.company);
	const std::string name = GetInsolvencyNewsName(event.company);
	switch (event.kind) {
		case InsolvencyEventKind::Filed:
			/* The settlement follows at once: its item tells the others, its advice the company. */
			break;
		case InsolvencyEventKind::ProceedingsOpened:
			if (local) {
				AdviseProceedings(event.company);
				break;
			}
			AddCorporateNewsItem(GetEncodedString(STR_INSOLVENCY_NEWS_OPENED, name, event.amount, GetMonthsFromToday(event.date)), NewsType::Economy, CorporateNewsWindow::Banking, event.company);
			break;
		case InsolvencyEventKind::Settled:
			if (local) {
				AdviseSettled(event);
				break;
			}
			AddCorporateNewsItem(GetEncodedString(STR_INSOLVENCY_NEWS_SETTLED, name, event.residual, event.lost, GetInsolvencyNewsPercent(event.stake_after)), NewsType::Economy, CorporateNewsWindow::Banking, event.company);
			break;
		case InsolvencyEventKind::ProbationEnded:
			if (local) AddCorporateNewsItem(GetEncodedString(STR_INSOLVENCY_ADVICE_PROBATION_ENDED, INSOLVENCY_RESTRUCTURING_INTERVAL_MONTHS / 12), NewsType::Advice, CorporateNewsWindow::Banking, event.company);
			break;
		case InsolvencyEventKind::LiquidationOpened:
			if (local) {
				_liquidated_local_company = event.company;
				AddCorporateNewsItem(GetEncodedString(STR_INSOLVENCY_ADVICE_LIQUIDATION, event.amount, GetMonthsFromToday(event.date), GetFounderFortune(event.company)), NewsType::Advice, CorporateNewsWindow::Banking, event.company);
				break;
			}
			AddCorporateNewsItem(GetEncodedString(STR_INSOLVENCY_NEWS_LIQUIDATION, name, event.amount, GetMonthsFromToday(event.date)), NewsType::Economy, CorporateNewsWindow::Auctions);
			break;
		case InsolvencyEventKind::AuctionsOpened:
			AddCorporateNewsItem(GetEncodedString(STR_INSOLVENCY_NEWS_AUCTIONS, name, static_cast<int64_t>(event.paid), event.amount, GetMonthsFromToday(event.date)), NewsType::Economy, CorporateNewsWindow::Auctions);
			break;
		case InsolvencyEventKind::Sold:
			if (local) {
				AddCorporateNewsItem(GetEncodedString(STR_INSOLVENCY_ADVICE_WOUND_UP, event.paid, event.residual, GetFounderFortune(event.company)), NewsType::Advice, CorporateNewsWindow::Banking, event.company);
				break;
			}
			AddCorporateNewsItem(GetEncodedString(STR_INSOLVENCY_NEWS_SOLD, name, Company::IsValidID(event.other) ? GetInsolvencyNewsName(event.other) : std::string{}, event.amount, event.paid, event.lost),
					NewsType::Economy, CorporateNewsWindow::Banking, event.company);
			break;
		case InsolvencyEventKind::Dissolved:
			if (local) {
				AddCorporateNewsItem(GetEncodedString(STR_INSOLVENCY_ADVICE_WOUND_UP, event.paid, event.residual, GetFounderFortune(event.company)), NewsType::Advice, CorporateNewsWindow::Banking, event.company);
				break;
			}
			AddCorporateNewsItem(GetEncodedString(STR_INSOLVENCY_NEWS_DISSOLVED, name, event.amount, event.paid, event.lost, event.residual), NewsType::Economy, CorporateNewsWindow::Banking, event.company);
			break;
		case InsolvencyEventKind::ClawedBack:
			if (local) AddCorporateNewsItem(GetEncodedString(STR_INSOLVENCY_ADVICE_CLAWBACK, event.amount, INSOLVENCY_CLAWBACK_QUARTERS), NewsType::Advice, CorporateNewsWindow::Banking, event.company);
			break;
		default:
			break;
	}
}

/**
 * Tell the local company, when it falls into arrears, how long it has to pay, what the court does then
 * and what it can do meanwhile. Called by the banks' newspaper for the arrears' start.
 * @param company The company in arrears.
 */
void AdviseInsolvencyArrears(CompanyID company)
{
	if (_game_mode == GM_MENU || company != _local_company) return;
	const InsolvencyStatus status = GetInsolvencyStatus(company);
	if (!status.active) return;
	const StringID text = status.rung == InsolvencyRung::Probation ? STR_INSOLVENCY_ADVICE_ARREARS_PROBATION :
			(status.may_restructure ? STR_INSOLVENCY_ADVICE_ARREARS_RESTRUCTURE : STR_INSOLVENCY_ADVICE_ARREARS_LIQUIDATE);
	AddCorporateNewsItem(GetEncodedString(text, status.arrears, CREDIT_DEFAULT_GRACE_MONTHS), NewsType::Advice, CorporateNewsWindow::Banking, company);
}

/**
 * The monthly reminder of a company in arrears: a month before the default it is told a last time.
 * @param company The company in arrears.
 */
void AdviseInsolvencyDeadline(CompanyID company)
{
	if (_game_mode == GM_MENU || company != _local_company) return;
	const InsolvencyStatus status = GetInsolvencyStatus(company);
	if (!status.active || status.months_to_deadline != INSOLVENCY_WARNING_MONTHS) return;
	if (status.rung != InsolvencyRung::Arrears && !(status.rung == InsolvencyRung::Probation && status.next == InsolvencyRung::Liquidation)) return;
	const StringID text = status.next == InsolvencyRung::Restructuring ? STR_INSOLVENCY_ADVICE_LAST_MONTH_RESTRUCTURE : STR_INSOLVENCY_ADVICE_LAST_MONTH_LIQUIDATE;
	AddCorporateNewsItem(GetEncodedString(text, status.arrears), NewsType::Advice, CorporateNewsWindow::Banking, company);
}

/**
 * Remind the local company, a month ahead (#INSOLVENCY_WARNING_MONTHS), that its restructured loan's
 * holiday ends: from then on every month pays an installment of the principal besides the interest.
 * Display only, from the court's monthly work.
 * @param company A company on probation.
 */
void AdviseRestructuredHolidayEnd(CompanyID company)
{
	if (_game_mode == GM_MENU || company != _local_company) return;
	for (const RestructuredLoanInfo &info : GetRestructuredLoans(company)) {
		const RestructuredLoan &loan = info.loan;
		if (loan.debtor != company || loan.first_payment <= TimerGameEconomy::date || GetMonthsFromToday(loan.first_payment) != INSOLVENCY_WARNING_MONTHS) continue;
		AddCorporateNewsItem(GetEncodedString(STR_INSOLVENCY_ADVICE_HOLIDAY_ENDS, GetCorporateDateString(loan.first_payment), info.owed, info.next_installment, GetAvailableMoney(company)),
				NewsType::Advice, CorporateNewsWindow::Banking, company);
	}
}

/**
 * Warn the local company once when it falls into distress before any arrears: more falls due within
 * the distress horizon than its cash and the Crown Savings Bank's headroom cover. Said again only after
 * it was out of distress. Display only, from the court's monthly work.
 * @param company A company that is not in arrears.
 */
void AdviseInsolvencyDistress(CompanyID company)
{
	if (_game_mode == GM_MENU || company != _local_company) return;
	const InsolvencyStatus status = GetInsolvencyStatus(company);
	if (!status.active || !status.in_distress) {
		if (_distress_advised == company) _distress_advised = CompanyID::Invalid();
		return;
	}
	if (_distress_advised == company) return;
	_distress_advised = company;
	const StringID text = status.rung == InsolvencyRung::Probation ? STR_INSOLVENCY_ADVICE_DISTRESS_PROBATION : STR_INSOLVENCY_ADVICE_DISTRESS;
	AddCorporateNewsItem(GetEncodedString(text, status.due_soon, INSOLVENCY_DISTRESS_HORIZON_MONTHS), NewsType::Advice, CorporateNewsWindow::Banking, company);
}
