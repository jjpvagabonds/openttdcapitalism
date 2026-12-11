/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file climate_gui.cpp The economy window: the phase of the business cycle and what it means, the
 * base rate, the market's earnings multiple and demand, as the climate's queries give them. No
 * forecast: the length of a phase is deliberately not shown (leading indicators come with M4).
 */

#include "../stdafx.h"
#include "climate_func.h"
#include "corporate_gui.h"
#include "corporate_gui_common.h"

#include "../core/geometry_func.hpp"
#include "../gfx_func.h"
#include "../strings_func.h"
#include "../window_func.h"
#include "../window_gui.h"
#include "../zoom_func.h"

#include "../widgets/climate_widget.h"

#include "../table/strings.h"

#include "../safeguards.h"

/** Width of the economy window's text, in pixels at 1x zoom. */
static constexpr int CLIMATE_TEXT_WIDTH = 320;

/**
 * Get what a phase of the business cycle means for a player, in one sentence.
 * @param phase The phase.
 * @return The sentence.
 */
static StringID GetClimatePhaseMeaning(ClimatePhase phase)
{
	switch (phase) {
		case ClimatePhase::Recovery: return STR_CLIMATE_MEANING_RECOVERY;
		case ClimatePhase::Expansion: return STR_CLIMATE_MEANING_EXPANSION;
		case ClimatePhase::Boom: return STR_CLIMATE_MEANING_BOOM;
		case ClimatePhase::Recession: return STR_CLIMATE_MEANING_RECESSION;
		case ClimatePhase::Depression: return STR_CLIMATE_MEANING_DEPRESSION;
		default: NOT_REACHED();
	}
}

/**
 * Get the headline and explanation of the climate.
 * @return The text: the phase in large letters, then its meaning.
 */
static std::string GetClimatePhaseText()
{
	if (!IsBusinessCycleSimulated()) return GetString(STR_CLIMATE_WINDOW_CYCLE_OFF);
	const ClimatePhase phase = GetClimatePhase();
	return GetString(STR_CLIMATE_WINDOW_PHASE, GetClimatePhaseNameString(phase), GetClimatePhaseMeaning(phase));
}

/**
 * Get the figures of the climate.
 * @return Months in the phase, base rate, market multiple and demand.
 */
static CorporateFigures GetClimateFigures()
{
	CorporateFigures figures;
	if (IsBusinessCycleSimulated()) {
		/* GetMonthsInClimatePhase() counts whole months; the current one is the next. */
		figures.push_back({GetString(STR_CLIMATE_WINDOW_MONTHS), GetString(STR_CLIMATE_WINDOW_MONTHS_VALUE, GetMonthsInClimatePhase() + 1)});
	}
	figures.push_back({GetString(STR_CLIMATE_WINDOW_BASE_RATE), GetString(STR_CLIMATE_WINDOW_BASE_RATE_VALUE, GetCorporatePercentString(GetBaseInterestRate()))});
	figures.push_back({GetString(STR_CLIMATE_WINDOW_MULTIPLE), GetString(STR_CLIMATE_WINDOW_MULTIPLE_VALUE, GetCorporateMultipleString(GetMarketPriceEarningsMultiple()))});
	figures.push_back({GetString(STR_CLIMATE_WINDOW_DEMAND), GetString(STR_CLIMATE_WINDOW_DEMAND_VALUE, GetCorporatePercentString(GetDemandFactor()))});
	return figures;
}

/** The economy window. */
struct EconomicClimateWindow : Window {
	std::string phase_text{}; ///< The phase and what it means.
	CorporateFigures figures{}; ///< The indices.

	/**
	 * Create the window.
	 * @param desc The window description.
	 * @param number The window number; always 0.
	 */
	EconomicClimateWindow(WindowDesc &desc, WindowNumber number) : Window(desc)
	{
		this->Refresh();
		this->InitNested(number);
	}

	/** Read the climate again. */
	void Refresh()
	{
		this->phase_text = GetClimatePhaseText();
		this->figures = GetClimateFigures();
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		const int width = ScaleGUITrad(CLIMATE_TEXT_WIDTH);
		switch (widget) {
			case WID_EC_PHASE: {
				size.width = std::max<uint>(size.width, width);
				/* The tallest of all phases, so the window keeps its size as phases change. */
				int height = GetStringHeight(GetString(STR_CLIMATE_WINDOW_CYCLE_OFF), width);
				for (ClimatePhase phase = ClimatePhase::Recovery; phase < ClimatePhase::End; phase = static_cast<ClimatePhase>(to_underlying(phase) + 1)) {
					height = std::max(height, GetStringHeight(GetString(STR_CLIMATE_WINDOW_PHASE, GetClimatePhaseNameString(phase), GetClimatePhaseMeaning(phase)), width));
				}
				size.height = std::max<uint>(size.height, height);
				break;
			}

			case WID_EC_FIGURES:
				size = maxdim(size, GetCorporateFiguresSize(this->figures));
				/* Room for the months in the phase, also while the line is missing. */
				size.height = std::max<uint>(size.height, static_cast<uint>((this->figures.size() + (IsBusinessCycleSimulated() ? 0 : 1)) * GetCorporateFigureLineHeight()));
				break;
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		switch (widget) {
			case WID_EC_PHASE:
				DrawStringMultiLine(r, this->phase_text, TC_BLACK);
				break;

			case WID_EC_FIGURES:
				DrawCorporateFigures(r, this->figures);
				break;
		}
	}

	/**
	 * The climate changed (monthly).
	 * @param data Unused.
	 * @param gui_scope Whether the call is done from GUI scope.
	 */
	void OnInvalidateData([[maybe_unused]] int data = 0, [[maybe_unused]] bool gui_scope = true) override
	{
		if (!gui_scope) return;
		this->Refresh();
		this->SetDirty();
	}
};

/** The widgets of the economy window. */
static constexpr std::initializer_list<NWidgetPart> _nested_economic_climate_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, COLOUR_GREY),
		NWidget(WWT_CAPTION, COLOUR_GREY), SetStringTip(STR_CLIMATE_WINDOW_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_SHADEBOX, COLOUR_GREY),
		NWidget(WWT_STICKYBOX, COLOUR_GREY),
	EndContainer(),
	NWidget(WWT_PANEL, COLOUR_GREY),
		NWidget(NWID_VERTICAL), SetPadding(WidgetDimensions::unscaled.sparse), SetPIP(0, WidgetDimensions::unscaled.vsep_wide, 0),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_EC_PHASE), SetFill(1, 0),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_EC_FIGURES), SetFill(1, 0), SetToolTip(STR_CLIMATE_WINDOW_FIGURES_TOOLTIP),
		EndContainer(),
	EndContainer(),
};

/** The description of the economy window. */
static WindowDesc _economic_climate_desc(
	WDP_AUTO, "corporate_economy", 0, 0,
	WC_ECONOMIC_CLIMATE, WC_NONE,
	{},
	_nested_economic_climate_widgets
);

/** Open the economy window, or bring it to the front. */
void ShowEconomicClimateWindow()
{
	AllocateWindowDescFront<EconomicClimateWindow>(_economic_climate_desc, 0);
}
