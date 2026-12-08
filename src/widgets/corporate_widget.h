/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file corporate_widget.h Types related to the shared windows of the corporate layer (Magnate, corporate/). */

#ifndef WIDGETS_CORPORATE_WIDGET_H
#define WIDGETS_CORPORATE_WIDGET_H

/** Widgets of the #CorporateOrderWindow class, the order dialog of every system. */
enum CorporateOrderWidgets : WidgetID {
	WID_CO_CAPTION, ///< Caption: the order and its subject.
	WID_CO_EXPLANATION, ///< What the order does.
	WID_CO_SEL_AMOUNT, ///< Selection of the amount controls; hidden for an order without an amount.
	WID_CO_AMOUNT_LABEL, ///< What the amount is.
	WID_CO_AMOUNT, ///< The amount, as text.
	WID_CO_SLIDER, ///< The amount, as a slider over the accepted range.
	WID_CO_RANGE, ///< The amounts accepted now.
	WID_CO_SEL_OPTION_0, ///< Selection of the first option row; hidden when the order offers fewer options. The rows' selections are consecutive.
	WID_CO_SEL_OPTION_1, ///< Selection of the second option row.
	WID_CO_SEL_OPTION_2, ///< Selection of the third option row.
	WID_CO_SEL_OPTION_3, ///< Selection of the fourth option row.
	WID_CO_SEL_OPTION_4, ///< Selection of the fifth option row.
	WID_CO_SEL_OPTION_5, ///< Selection of the sixth option row.
	WID_CO_OPTION_LABEL_0, ///< What the first option chooses. The labels are consecutive.
	WID_CO_OPTION_LABEL_1, ///< What the second option chooses.
	WID_CO_OPTION_LABEL_2, ///< What the third option chooses.
	WID_CO_OPTION_LABEL_3, ///< What the fourth option chooses.
	WID_CO_OPTION_LABEL_4, ///< What the fifth option chooses.
	WID_CO_OPTION_LABEL_5, ///< What the sixth option chooses.
	WID_CO_OPTION_0, ///< The first option's dropdown. The dropdowns are consecutive.
	WID_CO_OPTION_1, ///< The second option's dropdown.
	WID_CO_OPTION_2, ///< The third option's dropdown.
	WID_CO_OPTION_3, ///< The fourth option's dropdown.
	WID_CO_OPTION_4, ///< The fifth option's dropdown.
	WID_CO_OPTION_5, ///< The sixth option's dropdown.
	WID_CO_TERMS, ///< The live quote and the consequences.
	WID_CO_VERDICT, ///< Why the order is refused, or a note on it.
	WID_CO_CANCEL, ///< Closes the dialog.
	WID_CO_CONFIRM, ///< Places the order.
};

#endif /* WIDGETS_CORPORATE_WIDGET_H */
