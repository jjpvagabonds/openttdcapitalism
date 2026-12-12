/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file corporate_gui_common.cpp Text and drawing helpers shared by the windows of the corporate layer. */

#include "../stdafx.h"
#include "corporate_gui_common.h"
#include "credit_calc.h"
#include "stock_calc.h"
#include "stock_func.h"

#include "../company_base.h"
#include "../core/geometry_func.hpp"
#include "../gfx_func.h"
#include "../palette_func.h"
#include "../settings_type.h"
#include "../sprite.h"
#include "../strings_func.h"
#include "../timer/timer_game_economy.h"
#include "../window_gui.h"
#include "../zoom_func.h"

#include "../table/sprites.h"
#include "../table/strings.h"

#include "../safeguards.h"

/** Decimals of a percentage: basis points are hundredths of a percent. */
static constexpr int PERCENT_DECIMALS = 2;
/** Basis points per tenth of a multiple: multiples are shown with one decimal (11.2x). */
static constexpr int32_t BASIS_POINTS_PER_MULTIPLE_TENTH = BASIS_POINTS_PER_UNIT / 10;

/** Smallest plot of a price chart, in pixels at 1x zoom. */
static constexpr Dimension PRICE_CHART_MIN_SIZE{240, 120};
/** Monthly charts span at least this many months, so a young listing does not fill the whole chart with a few points. */
static constexpr size_t PRICE_CHART_MIN_MONTHS = 24;
/** Smallest share of the price a chart's vertical range covers (10 %), so a flat price is not drawn as wild swings. */
static constexpr int64_t PRICE_CHART_MIN_RANGE_DIVISOR = 10;
/** Vertical space per horizontal grid line, in lines of small text. */
static constexpr int PRICE_CHART_GRID_TEXT_LINES = 3;
/** Most horizontal grid lines of a price chart. */
static constexpr int PRICE_CHART_MAX_GRID_LINES = 8;
/** Length of the dashes of the reference line, in pixels at 1x zoom. */
static constexpr int PRICE_CHART_DASH = 3;
/** Background of the plot, as upstream's graphs. */
static constexpr PixelColour PRICE_CHART_BACKGROUND = GREY_SCALE(2);
/** Grid lines of the plot, as upstream's graphs. */
static constexpr PixelColour PRICE_CHART_GRID = GREY_SCALE(3);
/** Lines between years (monthly chart) or months (daily chart), as upstream's graphs. */
static constexpr PixelColour PRICE_CHART_PERIOD_GRID = GREY_SCALE(5);
/** The dashed reference line (today's fair value). */
static constexpr PixelColour PRICE_CHART_REFERENCE = GREY_SCALE(12);

/* Numbers as text. */

/**
 * Format a ratio as a percentage with two decimals, e.g. "12.34%".
 * @param ratio The ratio.
 * @return The text.
 */
std::string GetCorporatePercentString(BasisPoints ratio)
{
	return GetString(STR_CORPORATE_PERCENT, ratio.base(), PERCENT_DECIMALS);
}

/**
 * Format a change as a signed percentage, e.g. "+1.23%" or "-0.50%".
 * @param change The change.
 * @return The text; draw it in GetCorporateChangeColour().
 */
std::string GetCorporateChangeString(BasisPoints change)
{
	if (change < 0) return GetString(STR_CORPORATE_CHANGE_DOWN, -static_cast<int64_t>(change.base()), PERCENT_DECIMALS);
	return GetString(STR_CORPORATE_CHANGE_UP, change.base(), PERCENT_DECIMALS);
}

/**
 * Get the colour of a change: green up, red down.
 * @param change The change.
 * @return The colour.
 */
TextColour GetCorporateChangeColour(BasisPoints change)
{
	if (change > 0) return TC_GREEN;
	if (change < 0) return TC_RED;
	return TC_BLACK;
}

/**
 * Format a multiple with one decimal, e.g. "11.2x".
 * @param multiple The multiple (110'000 = 11x).
 * @return The text.
 */
std::string GetCorporateMultipleString(BasisPoints multiple)
{
	return GetString(STR_CORPORATE_MULTIPLE, multiple.base() / BASIS_POINTS_PER_MULTIPLE_TENTH, 1);
}

/**
 * Format an amount of money in full, e.g. "£1,234,567".
 * @param amount The amount.
 * @return The text.
 */
std::string GetCorporateMoneyString(Money amount)
{
	return GetString(STR_JUST_CURRENCY_LONG, amount);
}

/**
 * Format an amount of money compactly for narrow columns, e.g. "£1,235k".
 * @param amount The amount.
 * @return The text.
 */
std::string GetCorporateShortMoneyString(Money amount)
{
	return GetString(STR_JUST_CURRENCY_SHORT, amount);
}

/**
 * Format a number of shares, e.g. "12,500".
 * @param shares The shares.
 * @return The text.
 */
std::string GetCorporateSharesString(ShareCount shares)
{
	return GetString(STR_JUST_COMMA, shares.base());
}

/**
 * Get the text of a figure that does not apply (no earnings, no listing).
 * @return The text.
 */
std::string GetCorporateNotApplicableString()
{
	return GetString(STR_CORPORATE_NOT_APPLICABLE);
}

/**
 * Get the name of a phase of the business cycle.
 * @param phase The phase.
 * @return The name.
 */
StringID GetClimatePhaseNameString(ClimatePhase phase)
{
	switch (phase) {
		case ClimatePhase::Recovery: return STR_CLIMATE_PHASE_RECOVERY;
		case ClimatePhase::Expansion: return STR_CLIMATE_PHASE_EXPANSION;
		case ClimatePhase::Boom: return STR_CLIMATE_PHASE_BOOM;
		case ClimatePhase::Recession: return STR_CLIMATE_PHASE_RECESSION;
		case ClimatePhase::Depression: return STR_CLIMATE_PHASE_DEPRESSION;
		default: NOT_REACHED();
	}
}

/**
 * Get the name of a stake level, as the windows show it next to a stake.
 * @param level The level.
 * @return The name; empty for StakeLevel::None.
 */
StringID GetStakeLevelName(StakeLevel level)
{
	switch (level) {
		case StakeLevel::Disclosure: return STR_STOCK_LEVEL_DISCLOSURE;
		case StakeLevel::Insider: return STR_STOCK_LEVEL_INSIDER;
		case StakeLevel::Tender: return STR_STOCK_LEVEL_TENDER;
		case StakeLevel::Control: return STR_STOCK_LEVEL_CONTROL;
		default: return STR_EMPTY;
	}
}

/**
 * Get the name of a level of market sentiment, as the windows show it.
 * @param level The level.
 * @return The name, e.g. "Cool".
 */
StringID GetSentimentLevelName(SentimentLevel level)
{
	switch (level) {
		case SentimentLevel::Gloomy: return STR_STOCK_SENTIMENT_GLOOMY;
		case SentimentLevel::Cool: return STR_STOCK_SENTIMENT_COOL;
		case SentimentLevel::Warm: return STR_STOCK_SENTIMENT_WARM;
		case SentimentLevel::Enthusiastic: return STR_STOCK_SENTIMENT_ENTHUSIASTIC;
		default: return STR_STOCK_SENTIMENT_NEUTRAL;
	}
}

/**
 * Get the description of an order, as its button's tooltip and the order dialog explain it.
 * @param order The order.
 * @return The description.
 */
StringID GetStockOrderDescription(StockOrder order)
{
	switch (order) {
		case StockOrder::Ipo: return STR_STOCK_ORDER_IPO_DESCRIPTION;
		case StockOrder::Issue: return STR_STOCK_ORDER_ISSUE_DESCRIPTION;
		case StockOrder::Buyback: return STR_STOCK_ORDER_BUYBACK_DESCRIPTION;
		case StockOrder::Inject: return STR_STOCK_ORDER_INJECT_DESCRIPTION;
		case StockOrder::Dividend: return STR_STOCK_ORDER_DIVIDEND_DESCRIPTION;
		case StockOrder::Buy: return STR_STOCK_ORDER_BUY_DESCRIPTION;
		case StockOrder::Sell: return STR_STOCK_ORDER_SELL_DESCRIPTION;
		case StockOrder::Merge: return STR_STOCK_ORDER_MERGE_DESCRIPTION;
		default: NOT_REACHED();
	}
}

/** Smallest outlook the shares window mentions (0.5 %): below it the fading of the news moves the price less than a day of the market's mood. */
static constexpr BasisPoints SENTIMENT_OUTLOOK_SHOWN{50};

/**
 * Get the name of the other company of a piece of sentiment news, which may have ceased to exist.
 * @param company The company.
 * @return Its name, or a phrase for a company that is gone.
 */
static std::string GetSentimentNewsCompanyName(CompanyID company)
{
	if (!Company::IsValidID(company)) return GetString(STR_STOCK_SENTIMENT_NEWS_FORMER_COMPANY);
	return GetString(STR_COMPANY_NAME, company);
}

/**
 * Get what a piece of sentiment news was about, in words.
 * @param news The news.
 * @return The text, e.g. "dividend cut".
 */
static std::string GetSentimentNewsName(const SentimentNews &news)
{
	switch (news.kind) {
		case SentimentNewsKind::DividendRaised: return GetString(STR_STOCK_SENTIMENT_NEWS_DIVIDEND_RAISED);
		case SentimentNewsKind::DividendCut: return GetString(STR_STOCK_SENTIMENT_NEWS_DIVIDEND_CUT);
		case SentimentNewsKind::DividendMissed: return GetString(STR_STOCK_SENTIMENT_NEWS_DIVIDEND_MISSED);
		case SentimentNewsKind::EarningsAboveTrend: return GetString(STR_STOCK_SENTIMENT_NEWS_EARNINGS_ABOVE);
		case SentimentNewsKind::EarningsBelowTrend: return GetString(STR_STOCK_SENTIMENT_NEWS_EARNINGS_BELOW);
		case SentimentNewsKind::TakeoverSpeculation: return GetString(STR_STOCK_SENTIMENT_NEWS_SPECULATION, GetSentimentNewsCompanyName(news.other));
		case SentimentNewsKind::SpeculationFades: return GetString(STR_STOCK_SENTIMENT_NEWS_SPECULATION_FADES, GetSentimentNewsCompanyName(news.other));
		case SentimentNewsKind::Takeover: return GetString(STR_STOCK_SENTIMENT_NEWS_TAKEOVER);
		default: return {};
	}
}

/**
 * Get the shares window's text on the market sentiment: how the market feels about a listed
 * company, how far that puts its price from the fair value, the news that moved it lately, and
 * where the fading of that news leaves the price in a year if nothing else changes.
 * @param company The company.
 * @return The text.
 */
std::string GetSentimentText(CompanyID company)
{
	const StockQuoteInfo quote = GetStockQuote(company);
	if (!quote.listed) return GetString(STR_COMPANY_SHARES_SENTIMENT_PRIVATE);

	const BasisPoints gap = GetPriceGap(quote.price, quote.fair_value);
	StringID level_text;
	switch (quote.sentiment_level) {
		case SentimentLevel::Gloomy: level_text = STR_COMPANY_SHARES_SENTIMENT_TEXT_GLOOMY; break;
		case SentimentLevel::Cool: level_text = STR_COMPANY_SHARES_SENTIMENT_TEXT_COOL; break;
		case SentimentLevel::Warm: level_text = STR_COMPANY_SHARES_SENTIMENT_TEXT_WARM; break;
		case SentimentLevel::Enthusiastic: level_text = STR_COMPANY_SHARES_SENTIMENT_TEXT_ENTHUSIASTIC; break;
		default: level_text = STR_COMPANY_SHARES_SENTIMENT_TEXT_NEUTRAL; break;
	}
	std::string text = GetString(level_text, GetCorporatePercentString(BasisPoints{std::abs(gap.base())}));

	std::string items;
	for (const SentimentNews &news : GetStockSentimentNews(company)) {
		const std::string age = news.age_months == 0 ? GetString(STR_STOCK_SENTIMENT_NEWS_THIS_MONTH) : GetString(STR_STOCK_SENTIMENT_NEWS_MONTHS_AGO, news.age_months);
		const std::string item = GetString(STR_STOCK_SENTIMENT_NEWS_ITEM, GetSentimentNewsName(news), GetCorporateChangeString(news.impact), age);
		items = items.empty() ? item : GetString(STR_STOCK_SENTIMENT_NEWS_LIST, items, item);
	}
	text = GetString(STR_COMPANY_SHARES_SENTIMENT_JOIN, text, items.empty() ? GetString(STR_COMPANY_SHARES_SENTIMENT_NO_NEWS) : GetString(STR_COMPANY_SHARES_SENTIMENT_NEWS, items));
	if (std::abs(quote.outlook.base()) >= SENTIMENT_OUTLOOK_SHOWN.base()) {
		text = GetString(STR_COMPANY_SHARES_SENTIMENT_JOIN, text, GetString(STR_COMPANY_SHARES_SENTIMENT_OUTLOOK, GetCorporateChangeString(quote.outlook)));
	}
	return text;
}

/**
 * Count the economy months from today's month to a day's month.
 * @param date The day.
 * @return The months; negative for a day in an earlier month.
 */
static int GetEconomyMonthsFromToday(TimerGameEconomy::Date date)
{
	const TimerGameEconomy::YearMonthDay today = TimerGameEconomy::ConvertDateToYMD(TimerGameEconomy::date);
	const TimerGameEconomy::YearMonthDay then = TimerGameEconomy::ConvertDateToYMD(date);
	return (then.year.base() - today.year.base()) * 12 + then.month - today.month;
}

/**
 * Format a day of the economy as the windows and the newspaper show dues, as upstream shows such days. In
 * calendar timekeeping the economy's date is the calendar's: month and year, e.g. "Mar 1955" (dues fall on
 * the first of a month). In wallclock timekeeping an economy month is a minute of play and the calendar may
 * stand still, so a due is so many minutes from now ("in 3 minutes", "2 minutes ago"), as upstream counts
 * subsidies and services.
 * @param date The date.
 * @return The text.
 */
std::string GetCorporateDateString(TimerGameEconomy::Date date)
{
	if (!TimerGameEconomy::UsingWallclockUnits()) return GetString(STR_JUST_DATE_SHORT, date.base());
	const int months = GetEconomyMonthsFromToday(date);
	if (months > 0) return GetString(STR_CORPORATE_DATE_IN, months);
	if (months < 0) return GetString(STR_CORPORATE_DATE_AGO, -months);
	return GetString(STR_CORPORATE_DATE_THIS_MONTH);
}

/**
 * Format a number of economy months: "3 months", or "3 minutes" in wallclock timekeeping.
 * @param months The months.
 * @return The text.
 */
std::string GetCorporateMonthsString(int months)
{
	return GetString(STR_CORPORATE_MONTHS, months);
}

/**
 * Get a company's name, also for a company that no longer exists (a record of past deals).
 * @param company The company; invalid for one that ceased to exist.
 * @return Its name, or "a former company".
 */
std::string GetCorporateCompanyName(CompanyID company)
{
	if (!Company::IsValidID(company)) return GetString(STR_CORPORATE_FORMER_COMPANY);
	return GetString(STR_COMPANY_NAME, company);
}

/**
 * Format a figure of a company as a viewer may see it (disclosure_func.h): exactly for the company itself
 * and insiders, rounded and marked "~" for outsiders.
 * @param disclosure What the viewer may see.
 * @param amount The exact figure.
 * @return The text.
 */
std::string GetCorporateFigureString(const CompanyDisclosure &disclosure, Money amount)
{
	if (!disclosure.IsRounded(amount)) return GetCorporateMoneyString(amount);
	return GetString(STR_CORPORATE_COARSE_MONEY, disclosure.Figure(amount));
}

/**
 * Format a change of a figure, e.g. "£8,400 → £9,100".
 * @param before The figure now.
 * @param after The figure afterwards.
 * @return The text.
 */
std::string GetChangeText(std::string before, std::string after)
{
	return GetString(STR_BANKING_CHANGE, std::move(before), std::move(after));
}

/**
 * Format a share of a company (a leverage, an undisclosed stake) as a viewer may see it.
 * @param disclosure What the viewer may see.
 * @param share The exact share.
 * @return The text.
 */
std::string GetCorporateShareFigureString(const CompanyDisclosure &disclosure, BasisPoints share)
{
	if (disclosure.IsFull()) return GetCorporatePercentString(share);
	return GetString(STR_CORPORATE_COARSE_PERCENT, disclosure.Share(share).base() / BASIS_POINTS_PER_PERCENT);
}

/**
 * Get the name of a credit grade, e.g. "BBB".
 * @param grade The grade.
 * @return The name.
 */
std::string GetCorporateGradeString(CreditGrade grade)
{
	return std::string{GetCreditGradeName(grade)};
}

/**
 * Get the colour a credit grade is drawn in: investment grades white, speculative ones yellow, the
 * vulnerable ones orange, arrears and default red.
 * @param grade The grade.
 * @return The colour.
 */
TextColour GetCorporateGradeColour(CreditGrade grade)
{
	if (IsCreditGradeAtLeast(grade, CreditGrade::BBB)) return TC_WHITE;
	if (IsCreditGradeAtLeast(grade, CreditGrade::B)) return TC_YELLOW;
	if (IsCreditGradeAtLeast(grade, CreditGrade::CC)) return TC_ORANGE;
	return TC_RED;
}

/* Tables of figures. */

/**
 * Get the height of one line of a table of figures: a line of text and the normal space between
 * lines, as upstream spaces lines of figures (vehicle details, airport and station information).
 * @return The height, at the current interface scale and font size.
 */
int GetCorporateFigureLineHeight()
{
	return GetCharacterHeight(FS_NORMAL) + WidgetDimensions::scaled.vsep_normal;
}

/**
 * Get the size a table of figures needs: the widest label, a gap and the widest value, one line per figure.
 * @param figures The figures.
 * @return The size, without padding.
 */
Dimension GetCorporateFiguresSize(const CorporateFigures &figures)
{
	uint label_width = 0;
	uint value_width = 0;
	for (const CorporateFigure &figure : figures) {
		label_width = std::max(label_width, GetStringBoundingBox(figure.label).width);
		value_width = std::max(value_width, GetStringBoundingBox(figure.value).width);
	}
	const uint gap = figures.empty() ? 0 : WidgetDimensions::scaled.hsep_wide * 2;
	return {label_width + gap + value_width, static_cast<uint>(figures.size() * GetCorporateFigureLineHeight())};
}

/**
 * Draw a table of figures: labels in gold at the start of the line, values right-aligned at its end.
 * @param r Where to draw; the lines start at the top.
 * @param figures The figures.
 */
void DrawCorporateFigures(const Rect &r, const CorporateFigures &figures)
{
	int y = r.top;
	for (const CorporateFigure &figure : figures) {
		DrawString(r.left, r.right, y, figure.label, TC_GOLD);
		DrawString(r.left, r.right, y, figure.value, figure.value_colour, SA_RIGHT);
		y += GetCorporateFigureLineHeight();
	}
}

/* Tables. */

/**
 * Get the width of every column of a table: its widest cell or title.
 * @param table The table.
 * @return The widths, without the gaps.
 */
static std::vector<int> GetCorporateTableColumnWidths(const CorporateTable &table)
{
	std::vector<int> widths(table.headers.size(), 0);
	for (size_t i = 0; i < table.headers.size(); i++) widths[i] = GetStringBoundingBox(table.headers[i]).width;
	for (const CorporateTableRow &row : table.rows) {
		for (size_t i = 0; i < row.cells.size() && i < widths.size(); i++) widths[i] = std::max<int>(widths[i], GetStringBoundingBox(row.cells[i].text).width);
	}
	return widths;
}

/**
 * Get the gap between two columns of a table.
 * @return The gap, scaled.
 */
static int GetCorporateTableGap()
{
	return WidgetDimensions::scaled.hsep_wide * 2;
}

/**
 * Get the height of a table's header: a line of titles and the space of its rule.
 * @param table The table.
 * @return The height; zero without titles.
 */
static int GetCorporateTableHeaderHeight(const CorporateTable &table)
{
	return table.headers.empty() ? 0 : GetCorporateFigureLineHeight() + WidgetDimensions::scaled.vsep_normal;
}

/**
 * Get the size a table needs: its columns side by side and a line per row, the header and its rule included.
 * @param table The table.
 * @return The size, without padding.
 */
Dimension GetCorporateTableSize(const CorporateTable &table)
{
	const std::vector<int> widths = GetCorporateTableColumnWidths(table);
	int width = 0;
	for (int w : widths) width += w;
	if (!widths.empty()) width += GetCorporateTableGap() * static_cast<int>(widths.size() - 1);
	return {static_cast<uint>(width), static_cast<uint>(GetCorporateTableHeaderHeight(table) + table.rows.size() * GetCorporateFigureLineHeight())};
}

/**
 * Draw a table: the titles in black with a rule below, then the rows; the first column at the start
 * of the line takes the space the others leave, every other column is right-aligned to its widest cell.
 * @param r Where to draw; the table starts at its top.
 * @param table The table.
 * @param highlighted A row drawn on a highlight (a selection), or -1 for none.
 */
void DrawCorporateTable(const Rect &r, const CorporateTable &table, int highlighted)
{
	const std::vector<int> widths = GetCorporateTableColumnWidths(table);
	if (widths.empty()) return;
	const bool rtl = _current_text_dir == TD_RTL;
	const int gap = GetCorporateTableGap();
	/* Columns from the end of the line backwards; the first column takes what is left. */
	std::vector<Rect> columns(widths.size());
	Rect rest = r;
	for (size_t i = widths.size() - 1; i > 0; i--) {
		columns[i] = rest.WithWidth(widths[i], !rtl);
		rest = rest.Indent(widths[i] + gap, !rtl);
	}
	columns[0] = rest;

	const int line = GetCorporateFigureLineHeight();
	int y = r.top;
	if (!table.headers.empty()) {
		for (size_t i = 0; i < widths.size(); i++) DrawString(columns[i].left, columns[i].right, y, table.headers[i], TC_BLACK, i == 0 ? SA_LEFT : SA_RIGHT);
		y += line;
		GfxFillRect(r.left, y - WidgetDimensions::scaled.vsep_normal / 2, r.right, y - WidgetDimensions::scaled.vsep_normal / 2 + WidgetDimensions::scaled.bevel.top - 1, PC_DARK_GREY);
		y += WidgetDimensions::scaled.vsep_normal;
	}
	for (size_t row = 0; row < table.rows.size(); row++) {
		const CorporateTableRow &cells = table.rows[row];
		if (static_cast<int>(row) == highlighted) GfxFillRect(r.left, y, r.right, y + line - 1, PC_DARK_GREY);
		if (cells.rule) GfxFillRect(r.left, y - 1, r.right, y - 2 + WidgetDimensions::scaled.bevel.top, PC_BLACK);
		for (size_t i = 0; i < cells.cells.size() && i < widths.size(); i++) {
			DrawString(columns[i].left, columns[i].right, y, cells.cells[i].text, cells.cells[i].colour, i == 0 ? SA_LEFT : SA_RIGHT);
		}
		y += line;
	}
}

/**
 * Get the row of a table at a position, for clicks.
 * @param r Where the table is drawn.
 * @param table The table.
 * @param y The position.
 * @return The row, or -1 for the header or outside the rows.
 */
int GetCorporateTableRowAt(const Rect &r, const CorporateTable &table, int y)
{
	const int first = r.top + GetCorporateTableHeaderHeight(table);
	if (y < first) return -1;
	const int row = (y - first) / GetCorporateFigureLineHeight();
	return row < static_cast<int>(table.rows.size()) ? row : -1;
}

/**
 * Get the size one column of a table needs, the title included; for tables whose columns are widgets of
 * their own (a column of figures with buttons under it).
 * @param table The table.
 * @param column The column.
 * @return The size, without padding.
 */
Dimension GetCorporateTableColumnSize(const CorporateTable &table, size_t column)
{
	const std::vector<int> widths = GetCorporateTableColumnWidths(table);
	const int width = column < widths.size() ? widths[column] : 0;
	return {static_cast<uint>(width), static_cast<uint>(GetCorporateTableHeaderHeight(table) + table.rows.size() * GetCorporateFigureLineHeight())};
}

/**
 * Draw one column of a table, the title included: the first column left-aligned, the others right-aligned.
 * Its rules span the column only.
 * @param r Where to draw the column.
 * @param table The table.
 * @param column The column.
 */
void DrawCorporateTableColumn(const Rect &r, const CorporateTable &table, size_t column)
{
	const StringAlignment align = column == 0 ? SA_LEFT : SA_RIGHT;
	const int line = GetCorporateFigureLineHeight();
	int y = r.top;
	if (!table.headers.empty()) {
		if (column < table.headers.size()) DrawString(r.left, r.right, y, table.headers[column], TC_BLACK, align);
		y += line;
		GfxFillRect(r.left, y - WidgetDimensions::scaled.vsep_normal / 2, r.right, y - WidgetDimensions::scaled.vsep_normal / 2 + WidgetDimensions::scaled.bevel.top - 1, PC_DARK_GREY);
		y += WidgetDimensions::scaled.vsep_normal;
	}
	for (const CorporateTableRow &row : table.rows) {
		if (row.rule) GfxFillRect(r.left, y - 1, r.right, y - 2 + WidgetDimensions::scaled.bevel.top, PC_BLACK);
		if (column < row.cells.size()) DrawString(r.left, r.right, y, row.cells[column].text, row.cells[column].colour, align);
		y += line;
	}
}

/* Panels. */

/**
 * Get the space between two blocks of a panel.
 * @return The space, scaled.
 */
static int GetCorporatePanelGap()
{
	return WidgetDimensions::scaled.vsep_wide;
}

/**
 * Get the height of a block of a panel at a width.
 * @param block The block.
 * @param width The width of the panel.
 * @return The height.
 */
static int GetCorporatePanelBlockHeight(const CorporatePanelBlock &block, int width)
{
	switch (block.kind) {
		case CorporatePanelBlock::Kind::Text: return GetStringHeight(block.text, width, block.font);
		case CorporatePanelBlock::Kind::Figures: return GetCorporateFiguresSize(block.figures).height;
		default: return GetCorporateTableSize(block.table).height;
	}
}

/**
 * Get the size a panel needs: as wide as its widest table and at least a given width for its text,
 * as high as its blocks wrapped to that width.
 * @param panel The panel.
 * @param text_width The width its paragraphs are laid out for, scaled.
 * @return The size, without padding.
 */
Dimension GetCorporatePanelSize(const CorporatePanel &panel, int text_width)
{
	int width = text_width;
	for (const CorporatePanelBlock &block : panel.blocks) {
		if (block.kind == CorporatePanelBlock::Kind::Figures) width = std::max<int>(width, GetCorporateFiguresSize(block.figures).width);
		if (block.kind == CorporatePanelBlock::Kind::Table) width = std::max<int>(width, GetCorporateTableSize(block.table).width);
	}
	int height = 0;
	for (const CorporatePanelBlock &block : panel.blocks) {
		if (height > 0) height += GetCorporatePanelGap();
		height += GetCorporatePanelBlockHeight(block, width);
	}
	return {static_cast<uint>(width), static_cast<uint>(height)};
}

/**
 * Draw a panel: its blocks one below the other, paragraphs wrapped to its width.
 * @param r Where to draw.
 * @param panel The panel.
 */
void DrawCorporatePanel(const Rect &r, const CorporatePanel &panel)
{
	int y = r.top;
	for (const CorporatePanelBlock &block : panel.blocks) {
		if (y > r.top) y += GetCorporatePanelGap();
		const int height = GetCorporatePanelBlockHeight(block, r.Width());
		const Rect area{r.left, y, r.right, y + height - 1};
		switch (block.kind) {
			case CorporatePanelBlock::Kind::Text: DrawStringMultiLine(area, block.text, block.colour, SA_LEFT, false, block.font); break;
			case CorporatePanelBlock::Kind::Figures: DrawCorporateFigures(area, block.figures); break;
			default: DrawCorporateTable(area, block.table); break;
		}
		y += height;
	}
}

/* Company colours. */

/**
 * Get the size of a company colour icon.
 * @return The size of the company icon sprite.
 */
Dimension GetCorporateIconSize()
{
	return GetSpriteSize(SPR_COMPANY_ICON);
}

/**
 * Draw a company icon in a colour, also for companies that no longer exist (retired founders).
 * @param colour The colour.
 * @param r The space for the icon; it is drawn at the start of it, centred vertically.
 */
void DrawCorporateColourIcon(Colours colour, const Rect &r)
{
	const Dimension icon = GetCorporateIconSize();
	const bool rtl = _current_text_dir == TD_RTL;
	DrawSprite(SPR_COMPANY_ICON, GetColourPalette(colour), rtl ? r.right - icon.width + 1 : r.left, CentreBounds(r.top, r.bottom, icon.height));
}

/**
 * Get the colour a company is drawn in on charts and bars, as upstream's graphs draw it.
 * @param colour The company colour.
 * @return The pixel colour.
 */
PixelColour GetCorporateLineColour(Colours colour)
{
	return GetColourGradient(colour, SHADE_LIGHTER);
}

/**
 * Get the colour of the public's shares in a shareholder bar.
 * @return A neutral grey.
 */
PixelColour GetPublicShareholderColour()
{
	return PC_GREY;
}

/* Price charts. */

/**
 * Get the smallest size of a price chart.
 * @return The size, scaled.
 */
Dimension GetStockPriceChartMinimalSize()
{
	return {static_cast<uint>(ScaleGUITrad(PRICE_CHART_MIN_SIZE.width)), static_cast<uint>(ScaleGUITrad(PRICE_CHART_MIN_SIZE.height))};
}

/** The vertical axis of a price chart, in hundredths of the local currency. */
struct PriceChartAxis {
	int64_t low; ///< Value at the bottom.
	int64_t high; ///< Value at the top; above #low.
	int64_t step; ///< Distance between two grid lines.
};

/**
 * Divide, rounding up.
 * @param dividend The dividend; not negative.
 * @param divisor The divisor; positive.
 * @return The quotient, rounded up.
 */
static int64_t DivideRoundingUp(int64_t dividend, int64_t divisor)
{
	return (dividend + divisor - 1) / divisor;
}

/**
 * Get a round distance between grid lines: 1, 2 or 5 times a power of ten.
 * @param range The range to divide.
 * @param lines The number of lines wanted; positive.
 * @return The step; at least 1.
 */
static int64_t GetRoundGridStep(int64_t range, int lines)
{
	const int64_t raw = std::max<int64_t>(1, DivideRoundingUp(range, lines));
	int64_t magnitude = 1;
	while (magnitude <= raw / 10) magnitude *= 10;
	for (const int64_t factor : {1, 2, 5}) {
		if (factor * magnitude >= raw) return factor * magnitude;
	}
	return 10 * magnitude;
}

/**
 * Choose the vertical axis of a price chart: a range covering every close and the reference,
 * at least a tenth of the price wide, from grid line to grid line.
 * @param closes The closes.
 * @param reference The reference price, or zero for none.
 * @param marks Further prices drawn as lines (offers).
 * @param lines The number of grid lines wanted.
 * @return The axis.
 */
static PriceChartAxis GetPriceChartAxis(std::span<const SharePrice> closes, SharePrice reference, std::span<const PriceChartLine> marks, int lines)
{
	int64_t low = std::numeric_limits<int64_t>::max();
	int64_t high = std::numeric_limits<int64_t>::min();
	auto include = [&](SharePrice price) {
		const int64_t value = GetSharePriceInLocalHundredths(price);
		low = std::min(low, value);
		high = std::max(high, value);
	};
	for (SharePrice close : closes) include(close);
	if (reference > 0) include(reference);
	for (const PriceChartLine &mark : marks) include(mark.price);

	const int64_t min_range = std::max<int64_t>(high / PRICE_CHART_MIN_RANGE_DIVISOR, 1);
	if (high - low < min_range) {
		const int64_t middle = low + (high - low) / 2;
		low = std::max<int64_t>(middle - min_range / 2, 0);
		high = low + min_range;
	}

	PriceChartAxis axis;
	axis.step = GetRoundGridStep(high - low, lines);
	axis.low = low / axis.step * axis.step;
	axis.high = DivideRoundingUp(high, axis.step) * axis.step;
	if (axis.high <= axis.low) axis.high = axis.low + axis.step;
	return axis;
}

/**
 * Get the label of a grid line of a price chart.
 * @param value The value in hundredths of the local currency.
 * @return The label.
 */
static std::string GetPriceChartLabel(int64_t value)
{
	return GetStockPriceString(GetSharePriceFromLocalHundredths(value));
}

/**
 * Draw the time grid and labels of a price chart: a line and the month's name at the first day of
 * every month (daily chart), a line and the year at every January (monthly chart). Labels that
 * would overlap the previous one are left out.
 * @param plot The plot area.
 * @param closes The number of closes.
 * @param x_of Gets the x position of a close.
 * @param period Which series.
 */
template <typename TXOf>
static void DrawPriceChartTimeAxis(const Rect &plot, size_t closes, TXOf &&x_of, StockHistoryPeriod period)
{
	const int label_y = plot.bottom + WidgetDimensions::scaled.vsep_normal;
	int free_from = std::numeric_limits<int>::min(); // Labels must start at or right of this.
	const int month_now = TimerGameEconomy::year.base() * 12 + TimerGameEconomy::month;
	for (size_t i = 0; i < closes; i++) {
		const int age = static_cast<int>(closes - i); // A close is that many days (months) old.
		std::string label;
		if (period == StockHistoryPeriod::Daily) {
			const auto ymd = TimerGameEconomy::ConvertDateToYMD(TimerGameEconomy::Date{TimerGameEconomy::date.base() - age});
			if (ymd.day != 1) continue;
			label = GetString(STR_MONTH_ABBREV_JAN + ymd.month);
		} else {
			const int month = month_now - age;
			if (month % 12 != 0) continue;
			label = GetString(STR_JUST_INT, month / 12);
		}

		const int x = x_of(i);
		GfxFillRect(x, plot.top, x, plot.bottom, PRICE_CHART_PERIOD_GRID);
		const int width = GetStringBoundingBox(label, FS_SMALL).width;
		const int left = x - width / 2;
		if (left < free_from || left < plot.left || left + width > plot.right) continue;
		DrawString(left, left + width, label_y, label, TC_BLACK, SA_LEFT, false, FS_SMALL);
		free_from = left + width + WidgetDimensions::scaled.hsep_wide;
	}
}

/**
 * Draw a chart of share prices, in the style of upstream's graphs: the closes as a line in the
 * company's colour, price labels on the left, months (daily chart) or years (monthly chart) below,
 * a dashed line at a reference price, and solid lines at further prices (offers for the shares) in their
 * companies' colours. A young listing fills the right part of the chart only.
 * @param r Where to draw.
 * @param closes The closes, oldest first.
 * @param period Which series they are.
 * @param reference The reference price (today's fair value), or zero for none.
 * @param colour The company's colour.
 * @param lines Further prices to mark with a line across the chart.
 */
void DrawStockPriceChart(const Rect &r, std::span<const SharePrice> closes, StockHistoryPeriod period, SharePrice reference, Colours colour, std::span<const PriceChartLine> lines)
{
	if (closes.empty()) {
		DrawStringMultiLine(r, STR_STOCK_CHART_NO_HISTORY, TC_BLACK, SA_CENTER);
		return;
	}

	const int text_height = GetCharacterHeight(FS_SMALL);
	Rect plot = r;
	plot.top += text_height / 2;
	plot.bottom -= text_height + WidgetDimensions::scaled.vsep_normal * 2;
	if (plot.bottom <= plot.top) return;

	const std::span<const PriceChartLine> lines_of_offers = lines;
	const int grid_lines = std::clamp<int>(plot.Height() / (text_height * PRICE_CHART_GRID_TEXT_LINES), 1, PRICE_CHART_MAX_GRID_LINES);
	const PriceChartAxis axis = GetPriceChartAxis(closes, reference, lines_of_offers, grid_lines);

	int label_width = 0;
	for (int64_t value = axis.low; value <= axis.high; value += axis.step) {
		label_width = std::max<int>(label_width, GetStringBoundingBox(GetPriceChartLabel(value), FS_SMALL).width);
	}
	const bool rtl = _current_text_dir == TD_RTL;
	plot = plot.Indent(label_width + WidgetDimensions::scaled.hsep_wide, rtl).Indent(WidgetDimensions::scaled.hsep_normal, !rtl);
	if (plot.right <= plot.left) return;

	auto y_of = [&](int64_t value) {
		return plot.bottom - static_cast<int>(MulDivSaturating(value - axis.low, plot.Height() - 1, axis.high - axis.low, Rounding::Nearest));
	};
	const size_t slots = std::max<size_t>(closes.size(), period == StockHistoryPeriod::Daily ? GetStockPriceHistoryCapacity(period) : PRICE_CHART_MIN_MONTHS);
	auto x_of = [&](size_t i) {
		const int64_t slot = static_cast<int64_t>(slots - closes.size() + i);
		const int offset = slots <= 1 ? plot.Width() - 1 : static_cast<int>(MulDivSaturating(slot, plot.Width() - 1, static_cast<int64_t>(slots) - 1, Rounding::Nearest));
		return rtl ? plot.right - offset : plot.left + offset;
	};

	GfxFillRect(plot, PRICE_CHART_BACKGROUND);
	for (int64_t value = axis.low; value <= axis.high; value += axis.step) {
		const int y = y_of(value);
		GfxFillRect(plot.left, y, plot.right, y, PRICE_CHART_GRID);
		const int label_left = rtl ? plot.right + WidgetDimensions::scaled.hsep_wide : r.left;
		DrawString(label_left, label_left + label_width, y - text_height / 2, GetPriceChartLabel(value), TC_BLACK, SA_RIGHT, false, FS_SMALL);
	}
	DrawPriceChartTimeAxis(plot, closes.size(), x_of, period);

	if (reference > 0) {
		const int y = y_of(GetSharePriceInLocalHundredths(reference));
		GfxDrawLine(plot.left, y, plot.right, y, PRICE_CHART_REFERENCE, 1, ScaleGUITrad(PRICE_CHART_DASH));
	}

	const int thickness = ScaleGUITrad(_settings_client.gui.graph_line_thickness);
	for (const PriceChartLine &mark : lines_of_offers) {
		const int y = y_of(GetSharePriceInLocalHundredths(mark.price));
		GfxDrawLine(plot.left, y, plot.right, y, GetCorporateLineColour(mark.colour), std::max(thickness / 2, 1));
	}

	const PixelColour line = GetCorporateLineColour(colour);
	int prev_x = x_of(0);
	int prev_y = y_of(GetSharePriceInLocalHundredths(closes[0]));
	GfxFillRect(prev_x - thickness / 2, prev_y - thickness / 2, prev_x + thickness / 2, prev_y + thickness / 2, line);
	for (size_t i = 1; i < closes.size(); i++) {
		const int x = x_of(i);
		const int y = y_of(GetSharePriceInLocalHundredths(closes[i]));
		GfxDrawLine(prev_x, prev_y, x, y, line, thickness);
		prev_x = x;
		prev_y = y;
	}
}

/* Shareholder bars. */

/**
 * Draw a bar split into the shareholders' parts, each in its colour, with a black frame.
 * @param r Where to draw.
 * @param segments The parts, in drawing order.
 * @param total The total shares; the parts add up to it.
 */
void DrawShareholderBar(const Rect &r, std::span<const ShareholderSegment> segments, ShareCount total)
{
	GfxFillRect(r, PC_BLACK);
	if (total <= 0) return;
	const Rect inner = r.Shrink(WidgetDimensions::scaled.bevel);
	const bool rtl = _current_text_dir == TD_RTL;
	ShareCount drawn{0};
	int start = 0;
	for (const ShareholderSegment &segment : segments) {
		drawn += segment.shares;
		/* Cumulative boundaries, so the parts fill the bar without gaps. */
		const int end = static_cast<int>(MulDivSaturating(drawn.base(), inner.Width(), total.base(), Rounding::Nearest));
		if (end > start) {
			const Rect part = rtl ? Rect{inner.right - end + 1, inner.top, inner.right - start, inner.bottom} : Rect{inner.left + start, inner.top, inner.left + end - 1, inner.bottom};
			GfxFillRect(part, segment.colour);
		}
		start = std::max(start, end);
	}
}
