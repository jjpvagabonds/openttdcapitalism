/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file takeover_gui.cpp The Takeovers window: every open tender offer (target, bidder, price, premium,
 * shares sought, condition, chance, close), how recent offers ended, and the waiting periods that apply to
 * the viewer. A click on an offer opens its target's shares window, where the viewer acts. Everything comes
 * from GetTenderOffers(), GetTenderResults() and GetTenderCooldowns(): public facts, the same for everyone.
 */

#include "../stdafx.h"
#include "corporate_gui.h"
#include "deal_gui.h"
#include "tender_balance.h"

#include "../company_base.h"
#include "../company_func.h"
#include "../core/geometry_func.hpp"
#include "../strings_func.h"
#include "../window_func.h"
#include "../window_gui.h"
#include "../zoom_func.h"

#include "../widgets/deal_widget.h"

#include "../table/strings.h"

#include "../safeguards.h"

/** Width the Takeovers window's paragraphs are laid out for, in pixels at 1x zoom. */
static constexpr int TAKEOVERS_TEXT_WIDTH = 520;

/** The list of tender offers; window number 0. */
struct TakeoversWindow : Window {
	CompanyID viewer = CompanyID::Invalid(); ///< The local company the data was queried for.
	CorporateTable offers{}; ///< The open offers.
	std::vector<CompanyID> targets{}; ///< The target of each row of #offers.
	CorporatePanel record{}; ///< Recent results and the viewer's waiting periods.
	std::string footer{}; ///< The rules in a few words.
	std::map<WidgetID, Dimension> laid_out{}; ///< The size each content widget asked for at the last layout.

	/**
	 * Create the window.
	 * @param desc The window description.
	 * @param number The window number, 0.
	 */
	TakeoversWindow(WindowDesc &desc, WindowNumber number) : Window(desc)
	{
		this->Refresh();
		this->InitNested(number);
	}

	/** Query everything the window shows. */
	void Refresh()
	{
		this->viewer = _local_company;
		this->BuildOffers();
		this->BuildRecord();
		/* The colours speak of the viewer's own company and holdings: a spectator gets no legend. */
		const StringID footer = Company::IsValidID(this->viewer) ? STR_TAKEOVERS_FOOTER : STR_TAKEOVERS_FOOTER_SPECTATOR;
		this->footer = AreTenderOffersEnabled() ? GetString(footer, GetStockStakeThreshold(TENDER_MIN_STAKE_LEVEL).base() / BASIS_POINTS_PER_PERCENT, TENDER_MIN_PREMIUM.base() / BASIS_POINTS_PER_PERCENT,
				TENDER_MIN_STEP.base() / BASIS_POINTS_PER_PERCENT) : GetString(STR_TAKEOVERS_OFF);
	}

	/** Build the table of open offers: those for and by the viewer stand out. */
	void BuildOffers()
	{
		this->offers = {};
		this->targets.clear();
		this->offers.headers = {GetString(STR_TAKEOVERS_COLUMN_TARGET), GetString(STR_TENDER_PANEL_COLUMN_BIDDER), GetString(STR_TENDER_PANEL_COLUMN_PRICE), GetString(STR_TENDER_PANEL_COLUMN_PREMIUM),
				GetString(STR_TENDER_PANEL_COLUMN_SOUGHT), GetString(STR_TENDER_PANEL_COLUMN_CONDITION), GetString(STR_TENDER_PANEL_COLUMN_CHANCE), GetString(STR_TAKEOVERS_COLUMN_CLOSES)};
		for (const TenderOfferInfo &info : GetTenderOffers(this->viewer)) {
			const TenderOffer &o = info.offer;
			TextColour colour = TC_GOLD;
			if (o.target == this->viewer) colour = TC_RED;
			if (o.bidder == this->viewer) colour = TC_WHITE;
			if (info.viewer_held > 0 && o.bidder != this->viewer) colour = TC_YELLOW;
			this->offers.AddRow({
				{GetCorporateCompanyName(o.target), colour},
				{GetCorporateCompanyName(o.bidder), colour},
				{GetStockPriceString(o.price), info.best ? TC_WHITE : TC_GREY},
				{GetCorporateChangeString(info.premium_market)},
				{GetCorporateSharesString(o.sought)},
				{o.condition > 0 ? GetCorporatePercentString(o.condition) : GetString(STR_TENDER_CONDITION_NONE)},
				{GetCorporatePercentString(info.success_chance)},
				{GetCorporateDateString(o.closes)},
			});
			this->targets.push_back(o.target);
		}
	}

	/** Build the record: how recent offers ended, newest first, and the viewer's waiting periods. */
	void BuildRecord()
	{
		this->record.blocks.clear();
		const std::span<const TenderResult> results = GetTenderResults();
		if (results.empty()) {
			this->record.AddText(GetString(STR_TAKEOVERS_NO_RESULTS));
		} else {
			CorporateTable table;
			table.headers = {GetString(STR_TAKEOVERS_COLUMN_ENDED), GetString(STR_TAKEOVERS_COLUMN_TARGET), GetString(STR_TENDER_PANEL_COLUMN_BIDDER), GetString(STR_TENDER_PANEL_COLUMN_PRICE),
					GetString(STR_TAKEOVERS_COLUMN_OUTCOME)};
			for (auto it = results.rbegin(); it != results.rend(); ++it) {
				const TenderResult &result = *it;
				const bool mine = Company::IsValidID(this->viewer) && (result.bidder == this->viewer || result.target == this->viewer);
				table.AddRow({
					{GetCorporateDateString(result.ended), TC_GOLD},
					{GetCorporateCompanyName(result.target), mine ? TC_WHITE : TC_GOLD},
					{GetCorporateCompanyName(result.bidder), mine ? TC_WHITE : TC_GOLD},
					{GetStockPriceString(result.price)},
					{GetTenderOutcomeText(result), result.kind == TenderEventKind::Succeeded ? TC_GREEN : TC_WHITE},
				});
			}
			this->record.AddText(GetString(STR_TAKEOVERS_RESULTS), TC_BLACK);
			this->record.AddTable(std::move(table));
		}
		if (!Company::IsValidID(this->viewer)) return;
		const std::vector<TenderCooldown> cooldowns = GetTenderCooldowns(this->viewer);
		if (cooldowns.empty()) return;
		CorporateFigures waits;
		for (const TenderCooldown &cooldown : cooldowns) waits.push_back({GetCorporateCompanyName(cooldown.target), GetString(STR_TAKEOVERS_WAIT_UNTIL, GetCorporateDateString(cooldown.until)), TC_ORANGE});
		this->record.AddText(GetString(STR_TAKEOVERS_WAITING, GetCorporateMonthsString(TENDER_COOLDOWN_MONTHS)), TC_BLACK);
		this->record.AddFigures(std::move(waits));
	}

	/**
	 * Get the size a content widget needs for the data shown.
	 * @param widget The widget.
	 * @return The size; zero for widgets without content of their own.
	 */
	Dimension GetContentSize(WidgetID widget) const
	{
		const int width = ScaleGUITrad(TAKEOVERS_TEXT_WIDTH);
		switch (widget) {
			case WID_TO_OFFERS:
				if (this->offers.rows.empty()) return {static_cast<uint>(width), static_cast<uint>(GetCharacterHeight(FS_NORMAL))};
				return GetCorporateTableSize(this->offers);
			case WID_TO_RECORD: return GetCorporatePanelSize(this->record, width);
			case WID_TO_FOOTER: return {static_cast<uint>(width), static_cast<uint>(GetStringHeight(this->footer, width))};
			default: return {0, 0};
		}
	}

	void OnInit() override
	{
		this->laid_out.clear();
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		const Dimension needed = this->GetContentSize(widget);
		if (needed.width == 0 && needed.height == 0) return;
		this->laid_out[widget] = needed;
		size = maxdim(size, needed);
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		switch (widget) {
			case WID_TO_OFFERS:
				if (this->offers.rows.empty()) {
					DrawString(r.left, r.right, r.top, AreTenderOffersEnabled() ? STR_TAKEOVERS_NONE : STR_TAKEOVERS_OFF_SHORT, TC_BLACK);
				} else {
					DrawCorporateTable(r, this->offers);
				}
				break;
			case WID_TO_RECORD: DrawCorporatePanel(r, this->record); break;
			case WID_TO_FOOTER: DrawStringMultiLine(r, this->footer, TC_BLACK); break;
		}
	}

	void OnClick(Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		if (widget != WID_TO_OFFERS) return;
		const int row = GetCorporateTableRowAt(this->GetWidget<NWidgetBase>(widget)->GetCurrentRect(), this->offers, pt.y);
		if (row >= 0 && Company::IsValidID(this->targets[row])) ShowCompanySharesWindow(this->targets[row]);
	}

	/**
	 * Check whether the data outgrew the layout, or shrank so the window should shrink.
	 * @return True when the window must be laid out again.
	 */
	bool NeedsLayout() const
	{
		for (const auto &[widget, size] : this->laid_out) {
			const Dimension needed = this->GetContentSize(widget);
			if (needed.width > size.width || needed.height != size.height) return true;
		}
		return false;
	}

	void OnPaint() override
	{
		if (this->viewer != _local_company) {
			this->Refresh();
			this->ReInit();
			return;
		}
		this->DrawWidgets();
	}

	/**
	 * Some data on this window has become invalid: an offer changed, closed or the prices moved.
	 * @param data Unused.
	 * @param gui_scope Whether the call is done from GUI scope.
	 */
	void OnInvalidateData([[maybe_unused]] int data = 0, bool gui_scope = true) override
	{
		if (!gui_scope) return;
		this->Refresh();
		if (this->NeedsLayout()) {
			this->ReInit();
			return;
		}
		this->SetDirty();
	}
};

/** The widgets of the Takeovers window. */
static constexpr std::initializer_list<NWidgetPart> _nested_takeovers_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, COLOUR_GREY),
		NWidget(WWT_CAPTION, COLOUR_GREY), SetStringTip(STR_TAKEOVERS_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_SHADEBOX, COLOUR_GREY),
		NWidget(WWT_STICKYBOX, COLOUR_GREY),
	EndContainer(),
	NWidget(WWT_PANEL, COLOUR_GREY),
		NWidget(NWID_VERTICAL), SetPadding(WidgetDimensions::unscaled.sparse), SetPIP(0, WidgetDimensions::unscaled.vsep_wide, 0),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_TO_OFFERS), SetFill(1, 0), SetToolTip(STR_TAKEOVERS_OFFERS_TOOLTIP),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_TO_RECORD), SetFill(1, 0), SetToolTip(STR_TAKEOVERS_RECORD_TOOLTIP),
		EndContainer(),
	EndContainer(),
	NWidget(WWT_PANEL, COLOUR_GREY),
		NWidget(WWT_EMPTY, INVALID_COLOUR, WID_TO_FOOTER), SetFill(1, 0), SetPadding(WidgetDimensions::unscaled.framerect),
	EndContainer(),
};

/** The description of the Takeovers window. */
static WindowDesc _takeovers_desc(
	WDP_AUTO, "corporate_takeovers", 0, 0,
	WC_TAKEOVERS, WC_NONE,
	{},
	_nested_takeovers_widgets
);

/** Open the Takeovers window, or bring it to the front. */
void ShowTakeoversWindow()
{
	AllocateWindowDescFront<TakeoversWindow>(_takeovers_desc, 0);
}
