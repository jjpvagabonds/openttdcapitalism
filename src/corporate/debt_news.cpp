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
 * Public news (NewsType::Economy), for every player: an auction of seized shares opens (a rival's
 * default is everybody's opportunity), is won, or sells to the public. Advice (NewsType::Advice), only
 * for the local company: another company offers it a loan, or asks it for one. Everything here is
 * display: triggers are events of the game state, so every client reports the same.
 */

#include "../stdafx.h"
#include "debt_base.h"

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
 * @return The name in the local language; empty for a company that does not exist.
 */
static std::string GetDebtNewsCompanyName(CompanyID company)
{
	return Company::IsValidID(company) ? GetString(STR_COMPANY_NAME, company) : std::string{};
}

/**
 * Put an event of the debt instruments in the newspaper, if it is news.
 * @param event The event.
 */
void AnnounceDebtEvent(const DebtEvent &event)
{
	if (_game_mode == GM_MENU) return;
	switch (event.kind) {
		case DebtEventKind::AuctionOpened:
			if (event.asset.kind != AssetKind::Shares) break;
			AddNewsItem(GetEncodedString(STR_DEBT_NEWS_AUCTION_OPENED, event.asset.quantity, GetDebtNewsCompanyName(event.asset.issuer), GetDebtNewsCompanyName(event.company), event.amount),
					NewsType::Economy, NewsStyle::Normal, {});
			break;
		case DebtEventKind::AuctionAwarded:
			if (event.asset.kind != AssetKind::Shares) break;
			AddNewsItem(GetEncodedString(STR_DEBT_NEWS_AUCTION_AWARDED, GetDebtNewsCompanyName(event.other), event.amount, event.asset.quantity, GetDebtNewsCompanyName(event.asset.issuer)),
					NewsType::Economy, NewsStyle::Normal, {});
			break;
		case DebtEventKind::SoldToPublic:
			if (event.asset.kind != AssetKind::Shares) break;
			AddNewsItem(GetEncodedString(STR_DEBT_NEWS_SOLD_TO_PUBLIC, event.asset.quantity, GetDebtNewsCompanyName(event.asset.issuer), event.amount), NewsType::Economy, NewsStyle::Normal, {});
			break;
		case DebtEventKind::LoanOffered:
			if (event.other != _local_company) break;
			AddNewsItem(GetEncodedString(STR_DEBT_ADVICE_LOAN_OFFERED, GetDebtNewsCompanyName(event.company), event.amount), NewsType::Advice, NewsStyle::Normal, {});
			break;
		case DebtEventKind::LoanRequested:
			if (event.other != _local_company) break;
			AddNewsItem(GetEncodedString(STR_DEBT_ADVICE_LOAN_REQUESTED, GetDebtNewsCompanyName(event.company), event.amount), NewsType::Advice, NewsStyle::Normal, {});
			break;
		default:
			break;
	}
}
