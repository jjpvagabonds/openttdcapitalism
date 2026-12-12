/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file corporate_news.cpp Newspaper items of the corporate layer that open a window when clicked (corporate_news.h). */

#include "../stdafx.h"
#include "corporate_news.h"

#include "../news_func.h"

#include "../safeguards.h"

/**
 * Put an item in the newspaper that opens a window of the corporate layer when it is clicked.
 * @param headline The text.
 * @param type NewsType::Economy for everyone's news, NewsType::Advice for the local company's.
 * @param window The window it opens.
 * @param company The company it is about (shares, banking).
 * @param subject The offer, loan or auction the window selects.
 */
void AddCorporateNewsItem(EncodedString &&headline, NewsType type, CorporateNewsWindow window, CompanyID company, uint32_t subject)
{
	AddNewsItem(std::move(headline), type, NewsStyle::Normal, {}, {}, {}, std::make_unique<CorporateNewsLink>(window, company, subject));
}
