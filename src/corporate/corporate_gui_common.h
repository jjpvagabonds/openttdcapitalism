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
#include "credit_type.h"
#include "corporate_gui.h"
#include "disclosure_func.h"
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
StringID GetClimatePhaseNameString(ClimatePhase phase);
StringID GetStakeLevelName(StakeLevel level);
StringID GetSentimentLevelName(SentimentLevel level);
StringID GetStockOrderDescription(StockOrder order);
std::string GetSentimentText(CompanyID company);
std::string GetCorporateDateString(TimerGameEconomy::Date date);
std::string GetCorporateMonthsString(int months);
std::string GetCorporateCompanyName(CompanyID company);
std::string GetCorporateFigureString(const CompanyDisclosure &disclosure, Money amount);
std::string GetCorporateShareFigureString(const CompanyDisclosure &disclosure, BasisPoints share);
std::string GetChangeText(std::string before, std::string after);
std::string GetCorporateGradeString(CreditGrade grade);
TextColour GetCorporateGradeColour(CreditGrade grade);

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

/* Tables: a header row and rows of cells; the first column (labels) is left-aligned, the others (figures) right-aligned. */

/** One cell of a table. */
struct CorporateCell {
	std::string text{}; ///< The text.
	TextColour colour = TC_WHITE; ///< Its colour: TC_GOLD for labels, TC_WHITE for figures, as the company window draws them.
};

/** One row of a table. */
struct CorporateTableRow {
	std::vector<CorporateCell> cells{}; ///< One per column; missing cells are empty.
	bool rule = false; ///< Whether a line is drawn above it: a total.
};

/** A table of figures with a header row. */
struct CorporateTable {
	std::vector<std::string> headers{}; ///< Column titles; their number is the number of columns.
	std::vector<CorporateTableRow> rows{}; ///< The rows.

	/**
	 * Add a row.
	 * @param cells Its cells, one per column.
	 * @param rule Whether a line is drawn above it.
	 */
	void AddRow(std::vector<CorporateCell> cells, bool rule = false) { this->rows.push_back({std::move(cells), rule}); }
};

Dimension GetCorporateTableSize(const CorporateTable &table);
void DrawCorporateTable(const Rect &r, const CorporateTable &table, int highlighted = -1);
int GetCorporateTableRowAt(const Rect &r, const CorporateTable &table, int y);
Dimension GetCorporateTableColumnSize(const CorporateTable &table, size_t column);
void DrawCorporateTableColumn(const Rect &r, const CorporateTable &table, size_t column);

/* Panels: text, tables of figures and tables, one after another (the content of a tab, a report). */

/** One block of a panel. */
struct CorporatePanelBlock {
	/** What the block is. */
	enum class Kind : uint8_t {
		Text, ///< A paragraph, wrapped to the panel's width.
		Figures, ///< A table of figures.
		Table, ///< A table with a header row.
	};
	Kind kind = Kind::Text; ///< What the block is.
	std::string text{}; ///< Kind::Text: the paragraph.
	TextColour colour = TC_BLACK; ///< Kind::Text: its colour.
	FontSize font = FS_NORMAL; ///< Kind::Text: its font.
	CorporateFigures figures{}; ///< Kind::Figures: the figures.
	CorporateTable table{}; ///< Kind::Table: the table.
};

/** A panel: blocks drawn one below the other, with a little space between them. */
struct CorporatePanel {
	std::vector<CorporatePanelBlock> blocks{}; ///< The blocks, top to bottom.

	/**
	 * Add a paragraph.
	 * @param text The text.
	 * @param colour Its colour.
	 * @param font Its font.
	 */
	void AddText(std::string text, TextColour colour = TC_BLACK, FontSize font = FS_NORMAL)
	{
		CorporatePanelBlock &block = this->blocks.emplace_back();
		block.text = std::move(text);
		block.colour = colour;
		block.font = font;
	}

	/**
	 * Add a table of figures.
	 * @param figures The figures.
	 */
	void AddFigures(CorporateFigures figures)
	{
		CorporatePanelBlock &block = this->blocks.emplace_back();
		block.kind = CorporatePanelBlock::Kind::Figures;
		block.figures = std::move(figures);
	}

	/**
	 * Add a table.
	 * @param table The table.
	 */
	void AddTable(CorporateTable table)
	{
		CorporatePanelBlock &block = this->blocks.emplace_back();
		block.kind = CorporatePanelBlock::Kind::Table;
		block.table = std::move(table);
	}
};

Dimension GetCorporatePanelSize(const CorporatePanel &panel, int text_width);
void DrawCorporatePanel(const Rect &r, const CorporatePanel &panel);

/* Company colours. */

Dimension GetCorporateIconSize();
void DrawCorporateColourIcon(Colours colour, const Rect &r);
PixelColour GetCorporateLineColour(Colours colour);
PixelColour GetPublicShareholderColour();

/* Price charts. */

/** A horizontal line across a price chart at a price: an offer for the shares, in its bidder's colour. */
struct PriceChartLine {
	SharePrice price; ///< The price.
	Colours colour; ///< The colour of its company.
};

Dimension GetStockPriceChartMinimalSize();
void DrawStockPriceChart(const Rect &r, std::span<const SharePrice> closes, StockHistoryPeriod period, SharePrice reference, Colours colour, std::span<const PriceChartLine> lines = {});

/* Shareholder bars. */

/** One part of a shareholder bar. */
struct ShareholderSegment {
	ShareCount shares; ///< Shares of the holder.
	PixelColour colour; ///< Colour of the holder.
};

void DrawShareholderBar(const Rect &r, std::span<const ShareholderSegment> segments, ShareCount total);

#endif /* CORPORATE_GUI_COMMON_H */
