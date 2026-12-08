/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file corporate_news_gui.cpp Clicking a newspaper item of the corporate layer opens the window it is about (corporate_news.h). */

#include "../stdafx.h"
#include "corporate_gui.h"
#include "corporate_news.h"

#include "../company_base.h"

#include "../safeguards.h"

/**
 * Open the window a newspaper item is about, when it is an item of the corporate layer. Called by the news
 * window when its item is clicked (a tagged hook in news_gui.cpp).
 * @param data The item's allocated data; may be anything, or nothing.
 * @return True when the item was the corporate layer's: the click is handled.
 */
bool OpenCorporateNewsLink(const NewsAllocatedData *data)
{
	const CorporateNewsLink *link = dynamic_cast<const CorporateNewsLink *>(data);
	if (link == nullptr) return false;
	switch (link->window) {
		case CorporateNewsWindow::CompanyShares:
			if (Company::IsValidID(link->company)) ShowCompanySharesWindow(link->company);
			break;
		case CorporateNewsWindow::Banking:
			if (Company::IsValidID(link->company)) ShowBankingWindow(link->company);
			break;
		case CorporateNewsWindow::Takeovers:
			ShowTakeoversWindow();
			break;
		case CorporateNewsWindow::CompanyLoans:
			ShowCompanyLoansWindow(link->subject);
			break;
		case CorporateNewsWindow::Auctions:
			ShowAuctionsWindow(link->subject);
			break;
	}
	return true;
}
