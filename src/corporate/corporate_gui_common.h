/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_gui_common.h Text and drawing helpers shared by the windows of the corporate layer.
 *
 * Numbers are formatted here, once, so every window writes a percentage, a multiple or a share
 * price the same way: money in whole units ({CURRENCY_LONG}), share prices with two decimals
 * (GetStockPriceString()), percentages with two decimals, multiples with one.
 */

#ifndef CORPORATE_GUI_COMMON_H
#define CORPORATE_GUI_COMMON_H

#include "../core/geometry_type.hpp"
#include "../gfx_type.h"
#include "../strings_type.h"
#include "climate_type.h"
#include "corporate_gui.h"
#include "stock_type.h"

/* Numbers as text. */

std::string GetCorporatePercentString(BasisPoints ratio);
std::string GetCorporateChangeString(BasisPoints change);
TextColour GetCorporateChangeColour(BasisPoints change);
std::string GetCorporateMultipleString(BasisPoints multiple);
std::string GetCorporateMoneyString(Money amount);
std::string GetCorporateShortMoneyString(Money amount);
std::string GetCorporateSharesString(ShareCount shares);
std::string GetCorporateNotApplicableString();
StringID GetClimatePhaseName(ClimatePhase phase);
StringID GetStakeLevelName(StakeLevel level);
StringID GetSentimentLevelName(SentimentLevel level);
StringID GetStockOrderDescription(StockOrder order);
std::string GetSentimentText(CompanyID company);

/* Tables of figures: a label on the left, its value right-aligned on the same line. */

/** One line of a table of figures. */
struct CorporateFigure {
	std::string label; ///< What the figure is.
	std::string value; ///< The figure, formatted.
	TextColour value_colour = TC_WHITE; ///< Colour of the value.
};

/** A table of figures. */
using CorporateFigures = std::vector<CorporateFigure>;

int GetCorporateFigureLineHeight();
Dimension GetCorporateFiguresSize(const CorporateFigures &figures);
void DrawCorporateFigures(const Rect &r, const CorporateFigures &figures);

/* Company colours. */

Dimension GetCorporateIconSize();
void DrawCorporateColourIcon(Colours colour, const Rect &r);
PixelColour GetCorporateLineColour(Colours colour);
PixelColour GetPublicShareholderColour();

/* Price charts. */

Dimension GetStockPriceChartMinimalSize();
void DrawStockPriceChart(const Rect &r, std::span<const SharePrice> closes, StockHistoryPeriod period, SharePrice reference, Colours colour);

/* Shareholder bars. */

/** One part of a shareholder bar. */
struct ShareholderSegment {
	ShareCount shares; ///< Shares of the holder.
	PixelColour colour; ///< Colour of the holder.
};

void DrawShareholderBar(const Rect &r, std::span<const ShareholderSegment> segments, ShareCount total);

#endif /* CORPORATE_GUI_COMMON_H */
