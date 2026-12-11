/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file stock_exchange_gui.cpp The stock exchange window: one row per company with its market data,
 * the economic climate at a glance and the local founder's net worth.
 *
 * The rows are queried once per invalidation (the exchange invalidates after every daily price
 * step and every change of holdings) and kept sorted; painting only draws them. The column headers
 * are sort buttons, and the rows take their columns' positions from them, as upstream's server list.
 */

#include "../stdafx.h"
#include "climate_func.h"
#include "corporate_gui.h"
#include "corporate_gui_common.h"
#include "stock_func.h"

#include "../company_base.h"
#include "../company_func.h"
#include "../core/geometry_func.hpp"
#include "../gfx_func.h"
#include "../sortlist_type.h"
#include "../string_func.h"
#include "../strings_func.h"
#include "../window_func.h"
#include "../window_gui.h"
#include "../zoom_func.h"

#include "../widgets/stock_widget.h"

#include "../table/strings.h"

#include "../safeguards.h"

/** The columns of the stock exchange, in the order of their header widgets (#WID_SE_COLUMN_NAME onwards). */
enum class StockExchangeColumn : uint8_t {
	Name, ///< Company colour and name.
	Status, ///< Listed or private.
	Price, ///< Share price.
	Change, ///< Change since the previous close.
	Value, ///< Market value.
	PriceEarnings, ///< Price/earnings ratio.
	Yield, ///< Dividend yield.
	Founder, ///< Founder's share.
	Stake, ///< The viewer's stake.

	End, ///< End marker.
};

/** Number of columns of the stock exchange. */
static constexpr size_t STOCK_EXCHANGE_COLUMNS = to_underlying(StockExchangeColumn::End);
static_assert(WID_SE_COLUMN_STAKE - WID_SE_COLUMN_NAME + 1 == STOCK_EXCHANGE_COLUMNS);

/** Smallest width of the name column, in pixels at 1x zoom. */
static constexpr int STOCK_EXCHANGE_NAME_MIN_WIDTH = 120;
/** Largest width the name column asks for, in pixels at 1x zoom: longer names end in an ellipsis until the window is widened, so the window fits small screens (1440 pixels at 200 % interface scale). */
static constexpr int STOCK_EXCHANGE_NAME_MAX_WIDTH = 125;
/** Rows the list shows without scrolling, at its default size. */
static constexpr int STOCK_EXCHANGE_DEFAULT_ROWS = 10;

/** One company on the stock exchange, as the window last queried it. */
struct StockExchangeRow {
	CompanyID company = CompanyID::Invalid(); ///< The company.
	std::string name{}; ///< Its name, kept for sorting.
	StockQuoteInfo quote{}; ///< Its market data.
	BasisPoints founder_stake{0}; ///< Its founder's share of its shares.
	BasisPoints viewer_stake{0}; ///< The viewer's stake in it; zero for the viewer's own company and for spectators.
};

/** The sorted rows of the stock exchange. */
using GUIStockExchangeList = GUIList<StockExchangeRow>;

/**
 * Get the text of a cell of the stock exchange; the name column is drawn with the company's icon instead.
 * @param row The row.
 * @param column The column; not StockExchangeColumn::Name.
 * @param viewer The local company.
 * @return The text.
 */
static std::string GetStockExchangeCell(const StockExchangeRow &row, StockExchangeColumn column, CompanyID viewer)
{
	const StockQuoteInfo &quote = row.quote;
	switch (column) {
		case StockExchangeColumn::Status: return GetString(quote.listed ? STR_STOCK_EXCHANGE_LISTED : STR_STOCK_EXCHANGE_PRIVATE);
		case StockExchangeColumn::Price: return GetStockPriceString(quote.price);
		case StockExchangeColumn::Change: return quote.listed ? GetCorporateChangeString(quote.day_change) : GetCorporateNotApplicableString();
		/* A listed company's market value is public; a private company's value is its accounts', which an outsider sees coarsely. */
		case StockExchangeColumn::Value: return quote.listed ? GetCorporateMoneyString(quote.market_cap) : GetCorporateFigureString(GetCompanyDisclosure(viewer, row.company), quote.market_cap);
		case StockExchangeColumn::PriceEarnings: return quote.listed && quote.price_earnings > 0 ? GetCorporateMultipleString(quote.price_earnings) : GetCorporateNotApplicableString();
		case StockExchangeColumn::Yield: return quote.dividend_per_share > 0 ? GetCorporatePercentString(quote.dividend_yield) : GetCorporateNotApplicableString();
		case StockExchangeColumn::Founder: return GetCorporatePercentString(row.founder_stake);
		case StockExchangeColumn::Stake: return row.company != viewer && row.viewer_stake > 0 ? GetCorporatePercentString(row.viewer_stake) : GetCorporateNotApplicableString();
		default: NOT_REACHED();
	}
}

/**
 * Get the colour of a cell of the stock exchange.
 * @param row The row.
 * @param column The column.
 * @param own Whether the row is the viewer's own company, which is drawn in white.
 * @return The colour.
 */
static TextColour GetStockExchangeCellColour(const StockExchangeRow &row, StockExchangeColumn column, bool own)
{
	if (column == StockExchangeColumn::Change && row.quote.listed && row.quote.day_change != 0) return GetCorporateChangeColour(row.quote.day_change);
	return own ? TC_WHITE : TC_BLACK;
}

/**
 * Get the widest text a column needs before the data needs more, so the window does not grow with
 * every price; when a value outgrows it, the window is laid out again (ColumnsTooNarrow()).
 * Small, so the window fits a small screen at a large interface scale.
 * @param column The column; not StockExchangeColumn::Name.
 * @return The sample text.
 */
static std::string GetStockExchangeSampleCell(StockExchangeColumn column)
{
	switch (column) {
		case StockExchangeColumn::Status: return GetString(STR_STOCK_EXCHANGE_PRIVATE);
		case StockExchangeColumn::Price: return GetStockPriceString(SharePrice{static_cast<int64_t>(GetParamMaxValue(1'000)) * SHARE_PRICE_SCALE});
		case StockExchangeColumn::Change: return GetCorporateChangeString(BasisPoints{-static_cast<int32_t>(GetParamMaxValue(1'000))});
		case StockExchangeColumn::Value: return GetCorporateMoneyString(static_cast<int64_t>(GetParamMaxValue(1'000'000)));
		case StockExchangeColumn::PriceEarnings: return GetCorporateMultipleString(BasisPoints{static_cast<int32_t>(GetParamMaxValue(10) * BASIS_POINTS_PER_UNIT)});
		case StockExchangeColumn::Yield:
		case StockExchangeColumn::Founder:
		case StockExchangeColumn::Stake: return GetCorporatePercentString(BASIS_POINTS_FULL);
		default: NOT_REACHED();
	}
}

/** Sorters of the stock exchange, one per column. Ties are broken by name, so the order is stable. */
struct StockExchangeSorters {
	/** Sort by name. @copydoc GUIList::SortFunction */
	static bool Name(const StockExchangeRow &a, const StockExchangeRow &b)
	{
		return StrNaturalCompare(a.name, b.name) < 0;
	}

	/**
	 * Sort by a value, then by name.
	 * @param a First row.
	 * @param b Second row.
	 * @param value Gets the value of a row.
	 * @return True when \a a comes before \a b.
	 */
	template <typename TValue>
	static bool By(const StockExchangeRow &a, const StockExchangeRow &b, TValue &&value)
	{
		const auto va = value(a);
		const auto vb = value(b);
		if (va != vb) return va < vb;
		return Name(a, b);
	}

	/** Sort listed before private. @copydoc GUIList::SortFunction */
	static bool Status(const StockExchangeRow &a, const StockExchangeRow &b) { return By(a, b, [](const StockExchangeRow &r) { return !r.quote.listed; }); }
	/** Sort by price. @copydoc GUIList::SortFunction */
	static bool Price(const StockExchangeRow &a, const StockExchangeRow &b) { return By(a, b, [](const StockExchangeRow &r) { return r.quote.price; }); }
	/** Sort by change; private companies have none. @copydoc GUIList::SortFunction */
	static bool Change(const StockExchangeRow &a, const StockExchangeRow &b) { return By(a, b, [](const StockExchangeRow &r) { return r.quote.listed ? r.quote.day_change : BasisPoints{0}; }); }
	/** Sort by market value. @copydoc GUIList::SortFunction */
	static bool Value(const StockExchangeRow &a, const StockExchangeRow &b) { return By(a, b, [](const StockExchangeRow &r) { return r.quote.market_cap; }); }
	/** Sort by price/earnings ratio; companies without earnings have none. @copydoc GUIList::SortFunction */
	static bool PriceEarnings(const StockExchangeRow &a, const StockExchangeRow &b) { return By(a, b, [](const StockExchangeRow &r) { return r.quote.listed ? r.quote.price_earnings : BasisPoints{0}; }); }
	/** Sort by dividend yield. @copydoc GUIList::SortFunction */
	static bool Yield(const StockExchangeRow &a, const StockExchangeRow &b) { return By(a, b, [](const StockExchangeRow &r) { return r.quote.dividend_yield; }); }
	/** Sort by founder's share. @copydoc GUIList::SortFunction */
	static bool Founder(const StockExchangeRow &a, const StockExchangeRow &b) { return By(a, b, [](const StockExchangeRow &r) { return r.founder_stake; }); }
	/** Sort by the viewer's stake. @copydoc GUIList::SortFunction */
	static bool Stake(const StockExchangeRow &a, const StockExchangeRow &b) { return By(a, b, [](const StockExchangeRow &r) { return r.viewer_stake; }); }
};

/** The sorters, in column order. */
static constexpr GUIStockExchangeList::SortFunction * const _stock_exchange_sorters[] = {
	&StockExchangeSorters::Name,
	&StockExchangeSorters::Status,
	&StockExchangeSorters::Price,
	&StockExchangeSorters::Change,
	&StockExchangeSorters::Value,
	&StockExchangeSorters::PriceEarnings,
	&StockExchangeSorters::Yield,
	&StockExchangeSorters::Founder,
	&StockExchangeSorters::Stake,
};
static_assert(std::size(_stock_exchange_sorters) == STOCK_EXCHANGE_COLUMNS);

/** The stock exchange window. */
struct StockExchangeWindow : Window {
	static inline Listing last_sorting{true, to_underlying(StockExchangeColumn::Value)}; ///< Sorting kept while the window is closed; the most valuable first.

	GUIStockExchangeList rows{}; ///< The companies, sorted.
	Scrollbar *vscroll = nullptr; ///< Scrollbar of the list.
	CompanyID viewer = CompanyID::Invalid(); ///< The local company the rows were queried for.
	std::array<uint, STOCK_EXCHANGE_COLUMNS> cell_widths{}; ///< Widest cell of each column in the current rows.
	uint row_height = 0; ///< Height of one row.

	/**
	 * Create the window.
	 * @param desc The window description.
	 * @param number The window number; always 0.
	 */
	StockExchangeWindow(WindowDesc &desc, WindowNumber number) : Window(desc)
	{
		this->CreateNestedTree();
		this->vscroll = this->GetScrollbar(WID_SE_SCROLLBAR);
		this->rows.SetListing(StockExchangeWindow::last_sorting);
		this->rows.SetSortFuncs(_stock_exchange_sorters);
		this->rows.ForceRebuild();
		this->BuildRows();
		this->ShowStakeColumn();
		this->FinishInitNested(number);
	}

	/**
	 * Check whether the stake column is shown: only a company holds stakes.
	 * @return True for a company, false for a spectator.
	 */
	bool HasStakeColumn() const
	{
		return Company::IsValidID(this->viewer);
	}

	/** Show the stake column, or hide it, for the viewer the rows were queried for. */
	void ShowStakeColumn()
	{
		this->GetWidget<NWidgetStacked>(WID_SE_STAKE_SELECTION)->SetDisplayedPlane(this->HasStakeColumn() ? 0 : SZSP_NONE);
	}

	/** Query every company again, if the data changed, and sort. */
	void BuildRows()
	{
		if (this->rows.NeedRebuild()) {
			this->viewer = _local_company;
			this->rows.clear();
			for (const Company *c : Company::Iterate()) {
				StockExchangeRow &row = this->rows.emplace_back();
				row.company = c->index;
				row.name = GetString(STR_COMPANY_NAME, c->index);
				row.quote = GetStockQuote(c->index);
				const StockShareholders holders = GetStockShareholders(c->index);
				row.founder_stake = GetStockStakeShare(holders.founder, holders.total);
				if (this->viewer < MAX_COMPANIES) row.viewer_stake = GetStockStakeShare(holders.companies[this->viewer.base()], holders.total);
			}
			this->rows.RebuildDone();
			this->vscroll->SetCount(this->rows.size());
			this->MeasureCells();
		}
		this->rows.Sort();
	}

	/** Measure the widest cell of every column in the current rows. */
	void MeasureCells()
	{
		this->cell_widths.fill(0);
		const uint icon = GetCorporateIconSize().width + WidgetDimensions::scaled.hsep_normal;
		for (const StockExchangeRow &row : this->rows) {
			this->cell_widths[0] = std::max(this->cell_widths[0], icon + GetStringBoundingBox(row.name).width);
			for (size_t c = 1; c < STOCK_EXCHANGE_COLUMNS; c++) {
				this->cell_widths[c] = std::max(this->cell_widths[c], GetStringBoundingBox(GetStockExchangeCell(row, static_cast<StockExchangeColumn>(c), this->viewer)).width);
			}
		}
	}

	/**
	 * Check whether a column is too narrow for the current rows, after values grew past the sample sizes.
	 * @return True when the window must be laid out again.
	 */
	bool ColumnsTooNarrow() const
	{
		for (size_t c = 1; c < STOCK_EXCHANGE_COLUMNS; c++) {
			if (static_cast<StockExchangeColumn>(c) == StockExchangeColumn::Stake && !this->HasStakeColumn()) continue;
			const NWidgetBase *header = this->GetWidget<NWidgetBase>(WID_SE_COLUMN_NAME + static_cast<WidgetID>(c));
			if (this->cell_widths[c] + WidgetDimensions::scaled.framerect.Horizontal() > header->current_x) return true;
		}
		return false;
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		if (widget == WID_SE_CLIMATE) {
			const std::string rate = GetCorporatePercentString(GetBaseInterestRate());
			const std::string multiple = GetCorporateMultipleString(GetMarketPriceEarningsMultiple());
			if (!IsBusinessCycleSimulated()) return GetString(STR_STOCK_EXCHANGE_CLIMATE_STEADY, rate, multiple);
			return GetString(STR_STOCK_EXCHANGE_CLIMATE, GetClimatePhaseNameString(GetClimatePhase()), rate, multiple);
		}
		return this->Window::GetWidgetString(widget, stringid);
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		if (widget == WID_SE_LIST) {
			this->row_height = std::max<uint>(GetCorporateIconSize().height, GetCharacterHeight(FS_NORMAL)) + WidgetDimensions::scaled.matrix.Vertical();
			fill.height = resize.height = this->row_height;
			size.height = std::max<uint>(size.height, this->row_height * STOCK_EXCHANGE_DEFAULT_ROWS);
			return;
		}
		if (widget == WID_SE_FOOTER) {
			/* A second line says the exchange is closed; the setting cannot change during a game. */
			size.height = std::max<uint>(size.height, (IsStockExchangeEnabled() ? 1 : 2) * GetCharacterHeight(FS_NORMAL));
			return;
		}
		if (!IsInsideMM(widget, WID_SE_COLUMN_NAME, WID_SE_COLUMN_STAKE + 1)) return;

		const size_t column = widget - WID_SE_COLUMN_NAME;
		/* Room for the sort arrow on both sides, as the title is centred. */
		size.width += 2 * Window::SortButtonWidth();
		uint cell = this->cell_widths[column];
		if (column == 0) {
			cell = std::clamp<uint>(cell, ScaleGUITrad(STOCK_EXCHANGE_NAME_MIN_WIDTH), ScaleGUITrad(STOCK_EXCHANGE_NAME_MAX_WIDTH));
		} else {
			cell = std::max(cell, GetStringBoundingBox(GetStockExchangeSampleCell(static_cast<StockExchangeColumn>(column))).width);
		}
		size.width = std::max<uint>(size.width, cell + WidgetDimensions::scaled.framerect.Horizontal());
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		if (IsInsideMM(widget, WID_SE_COLUMN_NAME, WID_SE_COLUMN_STAKE + 1)) {
			if (widget - WID_SE_COLUMN_NAME == this->rows.SortType()) this->DrawSortButtonState(widget, this->rows.IsDescSortOrder() ? SBS_DOWN : SBS_UP);
			return;
		}
		if (widget == WID_SE_LIST) {
			this->DrawRows(r);
			return;
		}
		if (widget == WID_SE_FOOTER) this->DrawFooter(r);
	}

	/**
	 * Draw the visible rows, each cell under its column header.
	 * @param r The list.
	 */
	void DrawRows(const Rect &r) const
	{
		if (this->rows.empty()) {
			DrawString(r.Shrink(WidgetDimensions::scaled.framerect), STR_STOCK_EXCHANGE_NO_COMPANIES);
			return;
		}
		const int text_offset = (static_cast<int>(this->row_height) - GetCharacterHeight(FS_NORMAL)) / 2;
		int y = r.top;
		auto [first, last] = this->vscroll->GetVisibleRangeIterators(this->rows);
		for (auto it = first; it != last; ++it) {
			const StockExchangeRow &row = *it;
			const bool own = row.company == this->viewer;
			const Rect line{r.left, y, r.right, y + static_cast<int>(this->row_height) - 1};

			const Rect name = this->GetColumnRect(StockExchangeColumn::Name, line);
			DrawCorporateColourIcon(Company::Get(row.company)->colour, name);
			const Rect name_text = name.Indent(GetCorporateIconSize().width + WidgetDimensions::scaled.hsep_normal, _current_text_dir == TD_RTL);
			DrawString(name_text.left, name_text.right, y + text_offset, row.name, own ? TC_WHITE : TC_BLACK);

			for (size_t c = 1; c < STOCK_EXCHANGE_COLUMNS; c++) {
				const StockExchangeColumn column = static_cast<StockExchangeColumn>(c);
				if (column == StockExchangeColumn::Stake && !this->HasStakeColumn()) continue;
				const Rect cell = this->GetColumnRect(column, line);
				const StringAlignment align = column == StockExchangeColumn::Status ? SA_LEFT : SA_RIGHT;
				DrawString(cell.left, cell.right, y + text_offset, GetStockExchangeCell(row, column, this->viewer), GetStockExchangeCellColour(row, column, own), align);
			}
			y += this->row_height;
		}
	}

	/**
	 * Get where a column's cells go on a line: under the column's header, inside its padding.
	 * @param column The column.
	 * @param line The line.
	 * @return The cell.
	 */
	Rect GetColumnRect(StockExchangeColumn column, const Rect &line) const
	{
		const Rect header = this->GetWidget<NWidgetBase>(WID_SE_COLUMN_NAME + to_underlying(column))->GetCurrentRect();
		return Rect{header.left, line.top, header.right, line.bottom}.Shrink(WidgetDimensions::scaled.framerect.left, 0, WidgetDimensions::scaled.framerect.right, 0);
	}

	/**
	 * Draw the footer: the local founder's net worth, split into the banked fortune and the founder's shares.
	 * @param r The footer.
	 */
	void DrawFooter(const Rect &r) const
	{
		std::string text;
		if (Company::IsValidID(_local_company)) {
			text = GetString(STR_STOCK_EXCHANGE_NET_WORTH, GetFounderNetWorth(_local_company), GetFounderFortune(_local_company), GetFounderStakeValue(_local_company));
		} else {
			text = GetString(STR_STOCK_EXCHANGE_NET_WORTH_SPECTATOR);
		}
		if (!IsStockExchangeEnabled()) text = GetString(STR_STOCK_EXCHANGE_CLOSED, text);
		DrawStringMultiLine(r, text, TC_BLACK);
	}

	void OnPaint() override
	{
		if (this->viewer != _local_company) {
			const bool had_stakes = this->HasStakeColumn();
			this->rows.ForceRebuild();
			this->BuildRows();
			if (this->HasStakeColumn() != had_stakes) {
				/* Became a spectator (a takeover) or a company: the stake column comes or goes. */
				this->ShowStakeColumn();
				this->ReInit();
				return;
			}
		}
		this->BuildRows();
		this->DrawWidgets();
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		if (IsInsideMM(widget, WID_SE_COLUMN_NAME, WID_SE_COLUMN_STAKE + 1)) {
			const uint8_t column = static_cast<uint8_t>(widget - WID_SE_COLUMN_NAME);
			if (this->rows.SortType() == column) {
				this->rows.ToggleSortOrder();
			} else {
				this->rows.SetSortType(column);
				this->rows.ForceResort();
			}
			StockExchangeWindow::last_sorting = this->rows.GetListing();
			this->SetDirty();
			return;
		}
		switch (widget) {
			case WID_SE_CLIMATE:
				ShowEconomicClimateWindow();
				break;

			case WID_SE_LEAGUE:
				ShowFoundersLeagueWindow();
				break;

			case WID_SE_LIST: {
				auto it = this->vscroll->GetScrolledItemFromWidget(this->rows, pt.y, this, WID_SE_LIST);
				if (it != this->rows.end()) ShowCompanySharesWindow(it->company);
				break;
			}
		}
	}

	void OnResize() override
	{
		this->vscroll->SetCapacityFromWidget(this, WID_SE_LIST);
	}

	/**
	 * Some data on this window has become invalid: prices ticked, holdings or companies changed.
	 * @param data Unused.
	 * @param gui_scope Whether the call is done from GUI scope.
	 */
	void OnInvalidateData([[maybe_unused]] int data = 0, [[maybe_unused]] bool gui_scope = true) override
	{
		if (!gui_scope) return;
		this->rows.ForceRebuild();
		this->BuildRows();
		if (this->ColumnsTooNarrow()) {
			this->ReInit();
			return;
		}
		this->SetDirty();
	}
};

/** The widgets of the stock exchange window. */
static constexpr std::initializer_list<NWidgetPart> _nested_stock_exchange_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, COLOUR_GREY),
		NWidget(WWT_CAPTION, COLOUR_GREY), SetStringTip(STR_STOCK_EXCHANGE_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_SHADEBOX, COLOUR_GREY),
		NWidget(WWT_DEFSIZEBOX, COLOUR_GREY),
		NWidget(WWT_STICKYBOX, COLOUR_GREY),
	EndContainer(),
	NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_SE_CLIMATE), SetFill(1, 0), SetResize(1, 0), SetToolTip(STR_STOCK_EXCHANGE_CLIMATE_TOOLTIP),
	NWidget(NWID_HORIZONTAL),
		NWidget(NWID_VERTICAL),
			NWidget(NWID_HORIZONTAL),
				NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_SE_COLUMN_NAME), SetStringTip(STR_STOCK_EXCHANGE_COLUMN_NAME, STR_STOCK_EXCHANGE_COLUMN_NAME_TOOLTIP), SetFill(1, 0), SetResize(1, 0),
				NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_SE_COLUMN_STATUS), SetStringTip(STR_STOCK_EXCHANGE_COLUMN_STATUS, STR_STOCK_EXCHANGE_COLUMN_STATUS_TOOLTIP),
				NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_SE_COLUMN_PRICE), SetStringTip(STR_STOCK_EXCHANGE_COLUMN_PRICE, STR_STOCK_EXCHANGE_COLUMN_PRICE_TOOLTIP),
				NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_SE_COLUMN_CHANGE), SetStringTip(STR_STOCK_EXCHANGE_COLUMN_CHANGE, STR_STOCK_EXCHANGE_COLUMN_CHANGE_TOOLTIP),
				NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_SE_COLUMN_VALUE), SetStringTip(STR_STOCK_EXCHANGE_COLUMN_VALUE, STR_STOCK_EXCHANGE_COLUMN_VALUE_TOOLTIP),
				NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_SE_COLUMN_PE), SetStringTip(STR_STOCK_EXCHANGE_COLUMN_PE, STR_STOCK_EXCHANGE_COLUMN_PE_TOOLTIP),
				NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_SE_COLUMN_YIELD), SetStringTip(STR_STOCK_EXCHANGE_COLUMN_YIELD, STR_STOCK_EXCHANGE_COLUMN_YIELD_TOOLTIP),
				NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_SE_COLUMN_FOUNDER), SetStringTip(STR_STOCK_EXCHANGE_COLUMN_FOUNDER, STR_STOCK_EXCHANGE_COLUMN_FOUNDER_TOOLTIP),
				NWidget(NWID_SELECTION, INVALID_COLOUR, WID_SE_STAKE_SELECTION),
					NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_SE_COLUMN_STAKE), SetStringTip(STR_STOCK_EXCHANGE_COLUMN_STAKE, STR_STOCK_EXCHANGE_COLUMN_STAKE_TOOLTIP),
				EndContainer(),
			EndContainer(),
			NWidget(WWT_PANEL, COLOUR_GREY, WID_SE_LIST), SetFill(1, 1), SetResize(1, 1), SetScrollbar(WID_SE_SCROLLBAR), SetToolTip(STR_STOCK_EXCHANGE_LIST_TOOLTIP), EndContainer(),
		EndContainer(),
		NWidget(NWID_VSCROLLBAR, COLOUR_GREY, WID_SE_SCROLLBAR),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PANEL, COLOUR_GREY), SetFill(1, 1), SetResize(1, 0),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_SE_FOOTER), SetFill(1, 0), SetResize(1, 0), SetPadding(WidgetDimensions::unscaled.framerect),
		EndContainer(),
		NWidget(NWID_VERTICAL),
			NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_SE_LEAGUE), SetStringTip(STR_STOCK_EXCHANGE_LEAGUE, STR_STOCK_EXCHANGE_LEAGUE_TOOLTIP), SetFill(0, 1),
			NWidget(WWT_RESIZEBOX, COLOUR_GREY), SetFill(1, 0),
		EndContainer(),
	EndContainer(),
};

/** The description of the stock exchange window. */
static WindowDesc _stock_exchange_desc(
	WDP_AUTO, "corporate_stock_exchange", 0, 0,
	WC_STOCK_EXCHANGE, WC_NONE,
	{},
	_nested_stock_exchange_widgets
);

/** Open the stock exchange window, or bring it to the front. */
void ShowStockExchangeWindow()
{
	AllocateWindowDescFront<StockExchangeWindow>(_stock_exchange_desc, 0);
}
