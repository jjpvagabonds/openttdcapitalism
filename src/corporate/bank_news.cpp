/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file bank_news.cpp What the banks tell the players: the whole newspaper policy of credit.
 *
 * What concerns the local company is advice (NewsType::Advice) with the deadline and the options: it
 * falls into arrears (the court's deadline, insolvency_news.cpp), pays them, a bank calls its loan,
 * cuts its line, or changes its rating. Other companies' credit is public news (NewsType::Economy)
 * only where a rival would care: a company falls into arrears (an opportunity), settles them, or has
 * its loan called. A default is not news of its own while the insolvency ladder runs: the court opens
 * proceedings the same day, and its news says so (insolvency_news.cpp). Drawing and repaying, interest,
 * line reviews that keep a line, missed payments after the first are no news. Everything here is
 * display: triggers are credit events of the game state, so every client reports the same, each worded
 * for its own local company.
 */

#include "../stdafx.h"
#include "bank_base.h"
#include "corporate_gui_common.h"
#include "corporate_news.h"
#include "insolvency_func.h"

#include "../company_base.h"
#include "../company_func.h"
#include "../news_func.h"
#include "../openttd.h"
#include "../strings_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Get a company's name for a newspaper item.
 * @param company The company; must exist.
 * @return The name in the local language.
 */
static std::string GetCreditNewsCompanyName(CompanyID company)
{
	return GetString(STR_COMPANY_NAME, company);
}

/**
 * Format a rate for a newspaper text.
 * @param rate The rate.
 * @return E.g. "4.00%".
 */
static std::string GetCreditNewsPercent(BasisPoints rate)
{
	return GetString(STR_CORPORATE_PERCENT, rate.base(), 2);
}

/**
 * Tell the local company that a bank cut its line below what it has drawn, and by when it must repay the excess.
 * @param event The line cut.
 */
static void AdviseLineCut(const CreditEvent &event)
{
	if (!_credit_market.HasCompany(event.company)) return;
	const BankFacility &facility = _credit_market.Get(event.company).facilities[to_underlying(event.lender)];
	if (facility.due <= 0) return;
	AddCorporateNewsItem(GetEncodedString(STR_BANK_ADVICE_LINE_CUT, GetLenderNameString(event.lender), event.amount, facility.due, facility.due_months), NewsType::Advice, CorporateNewsWindow::Banking, event.company);
}

/**
 * Tell the local company that its credit rating changed.
 * @param event The rating change.
 */
static void AdviseRatingChanged(const CreditEvent &event)
{
	const bool better = to_underlying(event.after) < to_underlying(event.before);
	const StringID text = better ? STR_BANK_ADVICE_RATING_UP : STR_BANK_ADVICE_RATING_DOWN;
	AddCorporateNewsItem(GetEncodedString(text, std::string{GetCreditGradeName(event.after)}, std::string{GetCreditGradeName(event.before)}, GetCreditNewsPercent(GetCreditSpread(event.after))),
			NewsType::Advice, CorporateNewsWindow::Banking, event.company);
}

/**
 * Tell the local company that a bank called its loan: what is due, by when, and what it can do.
 * @param event The call.
 */
static void AdviseLoanCalled(const CreditEvent &event)
{
	const BankFacilityTerms terms = GetBankFacilityTerms(event.company, event.lender, StockQueryBasis::LastValuation);
	AddCorporateNewsItem(GetEncodedString(STR_BANK_ADVICE_CALL, GetLenderNameString(event.lender), event.amount, GetCorporateDateString(terms.due_date)), NewsType::Advice, CorporateNewsWindow::Banking, event.company);
}

/**
 * Put a credit event in the newspaper, if it is news.
 * @param event The event.
 */
void AnnounceCreditEvent(const CreditEvent &event)
{
	if (_game_mode == GM_MENU || !Company::IsValidID(event.company)) return;
	const bool local = event.company == _local_company;
	switch (event.kind) {
		case CreditEventKind::ArrearsStarted:
			/* The court's deadline and what the company can still do. */
			if (local) {
				AdviseInsolvencyArrears(event.company);
				break;
			}
			/* What is overdue to every creditor (banks, bondholders, companies), not only the banks. */
			AddCorporateNewsItem(GetEncodedString(STR_BANK_NEWS_ARREARS, GetCreditNewsCompanyName(event.company), GetCompanyArrears(event.company)), NewsType::Economy, CorporateNewsWindow::Banking, event.company);
			break;
		case CreditEventKind::Default:
			/* The court opens proceedings (or a liquidation) at once, and that is the news. */
			if (local || IsInsolvencyLadderActive()) break;
			AddCorporateNewsItem(GetEncodedString(STR_BANK_NEWS_DEFAULT, GetCreditNewsCompanyName(event.company), GetCompanyArrears(event.company), CREDIT_DEFAULT_GRACE_MONTHS), NewsType::Economy, CorporateNewsWindow::Banking, event.company);
			break;
		case CreditEventKind::ArrearsCured:
			if (local) {
				AddCorporateNewsItem(GetEncodedString(STR_BANK_ADVICE_ARREARS_CURED), NewsType::Advice, CorporateNewsWindow::Banking, event.company);
				break;
			}
			AddCorporateNewsItem(GetEncodedString(STR_BANK_NEWS_ARREARS_CURED, GetCreditNewsCompanyName(event.company)), NewsType::Economy, CorporateNewsWindow::Banking, event.company);
			break;
		case CreditEventKind::Call:
			if (local) {
				AdviseLoanCalled(event);
				break;
			}
			AddCorporateNewsItem(GetEncodedString(STR_BANK_NEWS_CALL, GetLenderNameString(event.lender), GetCreditNewsCompanyName(event.company), event.amount, GetLenderProfile(event.lender).call_notice_months),
					NewsType::Economy, CorporateNewsWindow::Banking, event.company);
			break;
		case CreditEventKind::LineCut:
			if (local) AdviseLineCut(event);
			break;
		case CreditEventKind::RatingChanged:
			if (local) AdviseRatingChanged(event);
			break;
		default:
			break;
	}
}

/**
 * Post a sample of the advice of credit, for layout checks (the screenshot tour). Display only.
 * @param sample Which item, from 0 to #CREDIT_NEWS_SAMPLES - 1.
 */
void PostCreditNewsSample(uint sample)
{
	const TimerGameEconomy::Date soon = GetBankMonthStart(3);
	switch (sample) {
		case 0: AddCorporateNewsItem(GetEncodedString(STR_BANK_ADVICE_CALL, GetLenderNameString(Lender::MeridianCapital), Money{1'234'567}, GetCorporateDateString(soon)), NewsType::Advice, CorporateNewsWindow::Banking, _local_company); break;
		case 1: AddNewsItem(GetEncodedString(STR_BANK_ADVICE_ARREARS_CURED), NewsType::Advice, NewsStyle::Normal, {}); break;
		case 2: AddCorporateNewsItem(GetEncodedString(STR_DEBT_ADVICE_BOND_MATURES, GetCorporateMonthsString(12), Money{2'500'000}, 7, GetCorporateDateString(GetBankMonthStart(12)), Money{480'000}), NewsType::Advice, CorporateNewsWindow::Banking, _local_company); break;
		case 3: AddNewsItem(GetEncodedString(STR_INSOLVENCY_ADVICE_DISTRESS, Money{845'000}, INSOLVENCY_DISTRESS_HORIZON_MONTHS), NewsType::Advice, NewsStyle::Normal, {}); break;
		default: AddNewsItem(GetEncodedString(STR_INSOLVENCY_ADVICE_DISTRESS_PROBATION, Money{845'000}, INSOLVENCY_DISTRESS_HORIZON_MONTHS), NewsType::Advice, NewsStyle::Normal, {}); break;
	}
}
