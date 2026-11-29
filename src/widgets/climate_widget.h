/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file climate_widget.h Types related to the economic climate window (Magnate, corporate/climate_gui.cpp). */

#ifndef WIDGETS_CLIMATE_WIDGET_H
#define WIDGETS_CLIMATE_WIDGET_H

/** Widgets of the #EconomicClimateWindow class. */
enum EconomicClimateWidgets : WidgetID {
	WID_EC_PHASE, ///< The phase of the business cycle and what it means.
	WID_EC_FIGURES, ///< Months in the phase, base rate, market multiple, demand.
};

#endif /* WIDGETS_CLIMATE_WIDGET_H */
