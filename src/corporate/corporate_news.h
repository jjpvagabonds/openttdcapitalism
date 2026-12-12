/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_news.h Newspaper items of the corporate layer that open the window they are about
 * when clicked: an offer for the player's company opens its shares window, a loan offer the loans window
 * with the offer selected, an auction the auctions window.
 *
 * Upstream's news items carry references to map objects (vehicles, stations, towns) and a block of
 * allocated data; the corporate layer's items carry a #CorporateNewsLink there, which the news window
 * hands to OpenCorporateNewsLink() (corporate_gui.h) when the player clicks the item. Display only: news
 * items are not saved and nothing in game state depends on them.
 */

#ifndef CORPORATE_NEWS_H
#define CORPORATE_NEWS_H

#include "../company_type.h"
#include "../news_type.h"
#include "../strings_type.h"

/** The window a newspaper item of the corporate layer opens when clicked. */
enum class CorporateNewsWindow : uint8_t {
	CompanyShares, ///< The shares window of a company (an offer for it, its stakes).
	Banking, ///< The banking window of a company (its arrears, a call, a bond falling due, the court).
	Takeovers, ///< The list of tender offers.
	CompanyLoans, ///< The local company's loans between companies; the subject is an offer or a loan to select.
	Auctions, ///< Auctions and companies for sale; the subject is an auction to select.
};

/** What a newspaper item of the corporate layer opens when clicked. */
struct CorporateNewsLink : NewsAllocatedData {
	CorporateNewsWindow window = CorporateNewsWindow::Takeovers; ///< The window.
	CompanyID company = CompanyID::Invalid(); ///< The company it is about (shares, banking); invalid for the lists.
	uint32_t subject = 0; ///< The offer, loan or auction to select; zero for none.

	/**
	 * Make a link.
	 * @param window The window.
	 * @param company The company it is about.
	 * @param subject The offer, loan or auction to select.
	 */
	CorporateNewsLink(CorporateNewsWindow window, CompanyID company, uint32_t subject) : window(window), company(company), subject(subject) {}
};

void AddCorporateNewsItem(EncodedString &&headline, NewsType type, CorporateNewsWindow window, CompanyID company = CompanyID::Invalid(), uint32_t subject = 0);

#endif /* CORPORATE_NEWS_H */
