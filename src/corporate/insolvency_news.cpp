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
 * Public news (NewsType::Economy), for every player: a company files or is put before the court (with
 * the settlement's date), a restructuring is settled (who lost what, the founder's share), a company is
 * put into liquidation (its price and the end of the sale: an opportunity for every rival), its assets
 * go to auction, it is sold or wound up (what its creditors recovered). Advice (NewsType::Advice), for
 * the local company only, at every step: what happens next and when, and what it can still do.
 * Everything here is display: the triggers are game state, so every client reports the same, each
 * worded for its own local company.
 */

#include "../stdafx.h"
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

/** Forget what the newspaper remembers, before a new game or a load. */
void ResetInsolvencyNews()
{
	_liquidated_local_company = CompanyID::Invalid();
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
	AddNewsItem(GetEncodedString(STR_INSOLVENCY_ADVICE_PROCEEDINGS, GetMonthsFromToday(preview.settlement), preview.plan.termed, preview.plan.converted,
			GetInsolvencyNewsPercent(preview.plan.founder_stake_before), GetInsolvencyNewsPercent(preview.plan.founder_stake_after), preview.plan.written_off), NewsType::Advice, NewsStyle::Normal, {});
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
	AddNewsItem(GetEncodedString(STR_INSOLVENCY_ADVICE_SETTLED, GetInsolvencyNewsPercent(event.stake_after), event.paid, INSOLVENCY_PAYMENT_HOLIDAY_MONTHS, installment,
			INSOLVENCY_PROBATION_MONTHS, INSOLVENCY_RESTRUCTURING_INTERVAL_MONTHS / 12), NewsType::Advice, NewsStyle::Normal, {});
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
			/* The settlement follows at once; its advice tells the company what it did. */
			AddNewsItem(GetEncodedString(STR_INSOLVENCY_NEWS_FILED, name, event.amount), NewsType::Economy, NewsStyle::Normal, {});
			break;
		case InsolvencyEventKind::ProceedingsOpened:
			AddNewsItem(GetEncodedString(STR_INSOLVENCY_NEWS_OPENED, name, event.amount, GetMonthsFromToday(event.date)), NewsType::Economy, NewsStyle::Normal, {});
			if (local) AdviseProceedings(event.company);
			break;
		case InsolvencyEventKind::Settled:
			AddNewsItem(GetEncodedString(STR_INSOLVENCY_NEWS_SETTLED, name, event.residual, event.lost, GetInsolvencyNewsPercent(event.stake_after)), NewsType::Economy, NewsStyle::Normal, {});
			if (local) AdviseSettled(event);
			break;
		case InsolvencyEventKind::ProbationEnded:
			if (local) AddNewsItem(GetEncodedString(STR_INSOLVENCY_ADVICE_PROBATION_ENDED, INSOLVENCY_RESTRUCTURING_INTERVAL_MONTHS / 12), NewsType::Advice, NewsStyle::Normal, {});
			break;
		case InsolvencyEventKind::LiquidationOpened:
			AddNewsItem(GetEncodedString(STR_INSOLVENCY_NEWS_LIQUIDATION, name, event.amount, GetMonthsFromToday(event.date)), NewsType::Economy, NewsStyle::Normal, {});
			if (local) {
				_liquidated_local_company = event.company;
				AddNewsItem(GetEncodedString(STR_INSOLVENCY_ADVICE_LIQUIDATION, event.amount, GetMonthsFromToday(event.date), GetFounderFortune(event.company)), NewsType::Advice, NewsStyle::Normal, {});
			}
			break;
		case InsolvencyEventKind::AuctionsOpened:
			AddNewsItem(GetEncodedString(STR_INSOLVENCY_NEWS_AUCTIONS, name, static_cast<int64_t>(event.paid), event.amount, GetMonthsFromToday(event.date)), NewsType::Economy, NewsStyle::Normal, {});
			break;
		case InsolvencyEventKind::Sold:
			AddNewsItem(GetEncodedString(STR_INSOLVENCY_NEWS_SOLD, name, Company::IsValidID(event.other) ? GetInsolvencyNewsName(event.other) : std::string{}, event.amount, event.paid, event.lost),
					NewsType::Economy, NewsStyle::Normal, {});
			if (local) AddNewsItem(GetEncodedString(STR_INSOLVENCY_ADVICE_WOUND_UP, event.paid, event.residual, GetFounderFortune(event.company)), NewsType::Advice, NewsStyle::Normal, {});
			break;
		case InsolvencyEventKind::Dissolved:
			AddNewsItem(GetEncodedString(STR_INSOLVENCY_NEWS_DISSOLVED, name, event.amount, event.paid, event.lost, event.residual), NewsType::Economy, NewsStyle::Normal, {});
			if (local) AddNewsItem(GetEncodedString(STR_INSOLVENCY_ADVICE_WOUND_UP, event.paid, event.residual, GetFounderFortune(event.company)), NewsType::Advice, NewsStyle::Normal, {});
			break;
		case InsolvencyEventKind::ClawedBack:
			if (local) AddNewsItem(GetEncodedString(STR_INSOLVENCY_ADVICE_CLAWBACK, event.amount, INSOLVENCY_CLAWBACK_QUARTERS), NewsType::Advice, NewsStyle::Normal, {});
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
	AddNewsItem(GetEncodedString(text, status.arrears, CREDIT_DEFAULT_GRACE_MONTHS), NewsType::Advice, NewsStyle::Normal, {});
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
	AddNewsItem(GetEncodedString(text, status.arrears), NewsType::Advice, NewsStyle::Normal, {});
}
