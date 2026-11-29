/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file founders_league_gui.cpp The founders' league: the score of the game (plan §5.9). Every
 * founder by net worth, those of active companies and those whose companies ended, with how and
 * when they ended; the local player's founder is highlighted.
 */

#include "../stdafx.h"
#include "corporate_gui.h"
#include "corporate_gui_common.h"
#include "stock_func.h"

#include "../company_base.h"
#include "../company_func.h"
#include "../core/geometry_func.hpp"
#include "../gfx_func.h"
#include "../strings_func.h"
#include "../window_func.h"
#include "../window_gui.h"
#include "../zoom_func.h"

#include "../widgets/stock_widget.h"

#include "../table/strings.h"

#include "../safeguards.h"

/** Smallest width of the founder and company columns, in pixels at 1x zoom; longer names are cut off until the window is widened. */
static constexpr int LEAGUE_NAME_WIDTH = 120;
/** Rows the league shows without scrolling, at its default size. */
static constexpr int LEAGUE_DEFAULT_ROWS = 12;

/** One founder in the league. */
struct LeagueEntry {
	std::string founder{}; ///< The founder's name.
	std::string company{}; ///< The company's name.
	Colours colour = COLOUR_BEGIN; ///< The company's colour.
	Money net_worth = 0; ///< The founder's net worth (final net worth of a retired founder).
	std::string status{}; ///< Active, or how and when the company ended.
	bool local = false; ///< Whether this is the local player's founder.
};

/**
 * Get how and when a retired founder's company ended.
 * @param founder The retired founder.
 * @return The text, e.g. "Taken over in 1962".
 */
static std::string GetRetiredStatus(const RetiredFounder &founder)
{
	switch (founder.exit) {
		case FounderExit::Merger: return GetString(STR_FOUNDERS_LEAGUE_EXIT_MERGER, founder.year);
		case FounderExit::Acquisition: return GetString(STR_FOUNDERS_LEAGUE_EXIT_ACQUISITION, founder.year);
		case FounderExit::Bankruptcy: return GetString(STR_FOUNDERS_LEAGUE_EXIT_BANKRUPTCY, founder.year);
		default: return GetString(STR_FOUNDERS_LEAGUE_EXIT_CLOSURE, founder.year);
	}
}

/** The founders' league window. */
struct FoundersLeagueWindow : Window {
	std::vector<LeagueEntry> entries{}; ///< Every founder, richest first.
	Scrollbar *vscroll = nullptr; ///< Scrollbar of the list.
	uint row_height = 0; ///< Height of one row.
	int rank_width = 0; ///< Width of the rank column.
	int founder_width = 0; ///< Width of the founder column.
	int company_width = 0; ///< Width of the company column.
	int worth_width = 0; ///< Width of the net worth column.
	int status_width = 0; ///< Width of the status column.

	/**
	 * Create the window.
	 * @param desc The window description.
	 * @param number The window number; always 0.
	 */
	FoundersLeagueWindow(WindowDesc &desc, WindowNumber number) : Window(desc)
	{
		this->BuildEntries();
		this->CreateNestedTree();
		this->vscroll = this->GetScrollbar(WID_FL_SCROLLBAR);
		this->vscroll->SetCount(this->entries.size());
		this->FinishInitNested(number);
	}

	/** Collect every founder and rank them by net worth. */
	void BuildEntries()
	{
		this->entries.clear();
		for (const Company *c : Company::Iterate()) {
			LeagueEntry &entry = this->entries.emplace_back();
			entry.founder = GetString(STR_PRESIDENT_NAME, c->index);
			entry.company = GetString(STR_COMPANY_NAME, c->index);
			entry.colour = c->colour;
			entry.net_worth = GetFounderNetWorth(c->index);
			entry.status = GetString(STR_FOUNDERS_LEAGUE_ACTIVE);
			entry.local = c->index == _local_company;
		}
		for (const RetiredFounder &founder : GetRetiredFounders()) {
			LeagueEntry &entry = this->entries.emplace_back();
			entry.founder = GetRetiredFounderName(founder);
			entry.company = GetRetiredCompanyName(founder);
			entry.colour = founder.colour;
			entry.net_worth = founder.net_worth;
			entry.status = GetRetiredStatus(founder);
		}
		/* Stable, so equal net worths keep active founders first, then the order of retirement. */
		std::stable_sort(this->entries.begin(), this->entries.end(), [](const LeagueEntry &a, const LeagueEntry &b) { return a.net_worth > b.net_worth; });
	}

	/**
	 * Get the columns of a line: rank, icon, founder, company, net worth and status.
	 * @param line The line.
	 * @return The rectangles, in that order.
	 */
	std::array<Rect, 6> GetColumns(const Rect &line) const
	{
		const bool rtl = _current_text_dir == TD_RTL;
		const int gap = WidgetDimensions::scaled.hsep_wide;
		const int icon = GetCorporateIconSize().width;
		Rect rest = line.Shrink(WidgetDimensions::scaled.framerect.left, 0, WidgetDimensions::scaled.framerect.right, 0);
		std::array<Rect, 6> columns;
		columns[0] = rest.WithWidth(this->rank_width, rtl);
		rest = rest.Indent(this->rank_width + gap, rtl);
		columns[1] = rest.WithWidth(icon, rtl);
		rest = rest.Indent(icon + WidgetDimensions::scaled.hsep_normal, rtl);
		columns[5] = rest.WithWidth(this->status_width, !rtl);
		rest = rest.Indent(this->status_width + gap, !rtl);
		columns[4] = rest.WithWidth(this->worth_width, !rtl);
		rest = rest.Indent(this->worth_width + gap, !rtl);
		/* Founder and company share what is left besides the gap between them, in proportion to what they need. */
		const int founder = std::max(rest.Width() - gap, 0) * this->founder_width / std::max(this->founder_width + this->company_width, 1);
		columns[2] = rest.WithWidth(founder, rtl);
		columns[3] = rest.Indent(founder + gap, rtl);
		return columns;
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		switch (widget) {
			case WID_FL_LIST: {
				this->rank_width = GetStringBoundingBox(GetString(STR_FOUNDERS_LEAGUE_RANK, GetParamMaxValue(100))).width;
				this->founder_width = std::max<int>(ScaleGUITrad(LEAGUE_NAME_WIDTH), GetStringBoundingBox(STR_FOUNDERS_LEAGUE_COLUMN_FOUNDER).width);
				this->company_width = std::max<int>(ScaleGUITrad(LEAGUE_NAME_WIDTH), GetStringBoundingBox(STR_FOUNDERS_LEAGUE_COLUMN_COMPANY).width);
				this->worth_width = std::max<int>(GetStringBoundingBox(GetCorporateMoneyString(static_cast<int64_t>(GetParamMaxValue(10'000'000'000)))).width, GetStringBoundingBox(STR_FOUNDERS_LEAGUE_COLUMN_NET_WORTH).width);
				this->status_width = GetStringBoundingBox(STR_FOUNDERS_LEAGUE_COLUMN_STATUS).width;
				for (const LeagueEntry &entry : this->entries) {
					this->founder_width = std::max<int>(this->founder_width, GetStringBoundingBox(entry.founder).width);
					this->company_width = std::max<int>(this->company_width, GetStringBoundingBox(entry.company).width);
					this->status_width = std::max<int>(this->status_width, GetStringBoundingBox(entry.status).width);
				}
				for (StringID exit : {STR_FOUNDERS_LEAGUE_EXIT_MERGER, STR_FOUNDERS_LEAGUE_EXIT_ACQUISITION, STR_FOUNDERS_LEAGUE_EXIT_BANKRUPTCY, STR_FOUNDERS_LEAGUE_EXIT_CLOSURE}) {
					this->status_width = std::max<int>(this->status_width, GetStringBoundingBox(GetString(exit, GetParamMaxValue(9999))).width);
				}

				this->row_height = std::max<uint>(GetCorporateIconSize().height, GetCharacterHeight(FS_NORMAL)) + WidgetDimensions::scaled.matrix.Vertical();
				const int gap = WidgetDimensions::scaled.hsep_wide;
				size.width = std::max<uint>(size.width, WidgetDimensions::scaled.framerect.Horizontal() + this->rank_width + gap + GetCorporateIconSize().width + WidgetDimensions::scaled.hsep_normal +
						this->founder_width + gap + this->company_width + gap + this->worth_width + gap + this->status_width);
				fill.height = resize.height = this->row_height;
				size.height = std::max<uint>(size.height, this->row_height * LEAGUE_DEFAULT_ROWS);
				break;
			}

			case WID_FL_HEADER:
				size.height = std::max<uint>(size.height, GetCharacterHeight(FS_NORMAL) + WidgetDimensions::scaled.framerect.Vertical());
				break;

			case WID_FL_FOOTER:
				size.height = std::max<uint>(size.height, 2 * GetCharacterHeight(FS_NORMAL));
				break;
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		switch (widget) {
			case WID_FL_HEADER: {
				const Rect line = r.Shrink(0, WidgetDimensions::scaled.framerect.top, 0, WidgetDimensions::scaled.framerect.bottom);
				const std::array<Rect, 6> columns = this->GetColumns(line);
				DrawString(columns[2], STR_FOUNDERS_LEAGUE_COLUMN_FOUNDER, TC_WHITE);
				DrawString(columns[3], STR_FOUNDERS_LEAGUE_COLUMN_COMPANY, TC_WHITE);
				DrawString(columns[4], STR_FOUNDERS_LEAGUE_COLUMN_NET_WORTH, TC_WHITE, SA_RIGHT);
				DrawString(columns[5], STR_FOUNDERS_LEAGUE_COLUMN_STATUS, TC_WHITE);
				break;
			}

			case WID_FL_LIST:
				this->DrawEntries(r);
				break;

			case WID_FL_FOOTER:
				DrawStringMultiLine(r, STR_FOUNDERS_LEAGUE_FOOTER, TC_BLACK);
				break;
		}
	}

	/**
	 * Draw the visible founders.
	 * @param r The list.
	 */
	void DrawEntries(const Rect &r) const
	{
		const int text_offset = (static_cast<int>(this->row_height) - GetCharacterHeight(FS_NORMAL)) / 2;
		int y = r.top;
		const auto [first, last] = this->vscroll->GetVisibleRangeIterators(this->entries);
		for (auto it = first; it != last; ++it) {
			const LeagueEntry &entry = *it;
			const Rect line{r.left, y, r.right, y + static_cast<int>(this->row_height) - 1};
			if (entry.local) GfxFillRect(line.Shrink(WidgetDimensions::scaled.bevel), PC_DARK_GREY);
			const std::array<Rect, 6> columns = this->GetColumns(line);
			const TextColour colour = entry.local ? TC_WHITE : TC_BLACK;
			const int rank = static_cast<int>(it - this->entries.begin()) + 1;
			DrawString(columns[0].left, columns[0].right, y + text_offset, GetString(STR_FOUNDERS_LEAGUE_RANK, rank), TC_YELLOW, SA_RIGHT);
			DrawCorporateColourIcon(entry.colour, columns[1]);
			DrawString(columns[2].left, columns[2].right, y + text_offset, entry.founder, colour);
			DrawString(columns[3].left, columns[3].right, y + text_offset, entry.company, colour);
			DrawString(columns[4].left, columns[4].right, y + text_offset, GetCorporateMoneyString(entry.net_worth), colour, SA_RIGHT);
			DrawString(columns[5].left, columns[5].right, y + text_offset, entry.status, colour);
			y += this->row_height;
		}
	}

	void OnResize() override
	{
		this->vscroll->SetCapacityFromWidget(this, WID_FL_LIST);
	}

	/**
	 * Net worths changed (prices tick daily), or a founder retired.
	 * @param data Unused.
	 * @param gui_scope Whether the call is done from GUI scope.
	 */
	void OnInvalidateData([[maybe_unused]] int data = 0, [[maybe_unused]] bool gui_scope = true) override
	{
		if (!gui_scope) return;
		const size_t count = this->entries.size();
		this->BuildEntries();
		this->vscroll->SetCount(this->entries.size());
		/* A new founder may have a longer name than the columns were measured for. */
		if (this->entries.size() != count) {
			this->ReInit();
			return;
		}
		this->SetDirty();
	}
};

/** The widgets of the founders' league. */
static constexpr std::initializer_list<NWidgetPart> _nested_founders_league_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, COLOUR_BROWN),
		NWidget(WWT_CAPTION, COLOUR_BROWN), SetStringTip(STR_FOUNDERS_LEAGUE_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_SHADEBOX, COLOUR_BROWN),
		NWidget(WWT_DEFSIZEBOX, COLOUR_BROWN),
		NWidget(WWT_STICKYBOX, COLOUR_BROWN),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(NWID_VERTICAL),
			NWidget(WWT_PANEL, COLOUR_BROWN),
				NWidget(WWT_EMPTY, INVALID_COLOUR, WID_FL_HEADER), SetFill(1, 0), SetResize(1, 0),
			EndContainer(),
			NWidget(WWT_PANEL, COLOUR_BROWN, WID_FL_LIST), SetFill(1, 1), SetResize(1, 1), SetScrollbar(WID_FL_SCROLLBAR), SetToolTip(STR_FOUNDERS_LEAGUE_LIST_TOOLTIP), EndContainer(),
		EndContainer(),
		NWidget(NWID_VSCROLLBAR, COLOUR_BROWN, WID_FL_SCROLLBAR),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PANEL, COLOUR_BROWN), SetFill(1, 1), SetResize(1, 0),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_FL_FOOTER), SetFill(1, 0), SetResize(1, 0), SetPadding(WidgetDimensions::unscaled.framerect),
		EndContainer(),
		NWidget(WWT_RESIZEBOX, COLOUR_BROWN),
	EndContainer(),
};

/** The description of the founders' league. */
static WindowDesc _founders_league_desc(
	WDP_AUTO, "corporate_founders_league", 0, 0,
	WC_FOUNDERS_LEAGUE, WC_NONE,
	{},
	_nested_founders_league_widgets
);

/** Open the founders' league, or bring it to the front. */
void ShowFoundersLeagueWindow()
{
	AllocateWindowDescFront<FoundersLeagueWindow>(_founders_league_desc, 0);
}
