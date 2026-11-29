/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file stock_widget.h Types related to the windows of the stock exchange (Magnate, corporate/). */

#ifndef WIDGETS_STOCK_WIDGET_H
#define WIDGETS_STOCK_WIDGET_H

/** Widgets of the #StockExchangeWindow class. */
enum StockExchangeWidgets : WidgetID {
	WID_SE_CLIMATE, ///< The economic climate at a glance; opens the economy window.
	WID_SE_COLUMN_NAME, ///< Column header: company name. The headers are sort buttons, in #StockExchangeColumn order.
	WID_SE_COLUMN_STATUS, ///< Column header: listed or private.
	WID_SE_COLUMN_PRICE, ///< Column header: share price.
	WID_SE_COLUMN_CHANGE, ///< Column header: change since the previous close.
	WID_SE_COLUMN_VALUE, ///< Column header: market value.
	WID_SE_COLUMN_PE, ///< Column header: price/earnings ratio.
	WID_SE_COLUMN_YIELD, ///< Column header: dividend yield.
	WID_SE_COLUMN_FOUNDER, ///< Column header: founder's share.
	WID_SE_COLUMN_STAKE, ///< Column header: the local company's stake.
	WID_SE_LIST, ///< The companies.
	WID_SE_SCROLLBAR, ///< Scrollbar of the list.
	WID_SE_FOOTER, ///< The local founder's net worth.
	WID_SE_LEAGUE, ///< Opens the founders' league.
};

/** Widgets of the #CompanySharesWindow class. */
enum CompanySharesWidgets : WidgetID {
	WID_CS_CAPTION, ///< Caption with the company's name.
	WID_CS_FIGURES, ///< Quote and key figures.
	WID_CS_CHART_DAILY, ///< Shows the daily price history.
	WID_CS_CHART_MONTHLY, ///< Shows the monthly price history.
	WID_CS_CHART_LEGEND, ///< Legend of the chart.
	WID_CS_CHART, ///< The price chart.
	WID_CS_HOLDERS, ///< Who holds the shares.
	WID_CS_SENTIMENT, ///< How the market feels about the company, and the news that moved it.
	WID_CS_SEL_ACTIONS, ///< Selection of the action buttons: own company, other company, none (spectator).
	WID_CS_IPO, ///< Own company: go public.
	WID_CS_ISSUE, ///< Own company: issue new shares.
	WID_CS_BUYBACK, ///< Own company: buy shares back.
	WID_CS_INJECT, ///< Own company: founder capital injection.
	WID_CS_DIVIDEND, ///< Own company: set the dividend.
	WID_CS_BUY, ///< Other company: buy its shares.
	WID_CS_SELL, ///< Other company: sell its shares.
	WID_CS_MERGE, ///< Other company: merge it into one's own.
	WID_CS_STATUS, ///< What the viewer's position means.
};

/** Widgets of the #StockOrderWindow class. */
enum StockOrderWidgets : WidgetID {
	WID_SO_CAPTION, ///< Caption: the order and the company.
	WID_SO_EXPLANATION, ///< What the order does.
	WID_SO_SEL_AMOUNT, ///< Selection of the amount controls; hidden for a merger.
	WID_SO_AMOUNT_LABEL, ///< What the amount is.
	WID_SO_AMOUNT, ///< The amount, as text.
	WID_SO_SLIDER, ///< The amount, as a slider over the accepted range.
	WID_SO_RANGE, ///< The amounts accepted now.
	WID_SO_TERMS, ///< The live quote and the consequences.
	WID_SO_VERDICT, ///< Why the order is refused, or a note on it.
	WID_SO_CANCEL, ///< Closes the dialog.
	WID_SO_CONFIRM, ///< Places the order.
};

/** Widgets of the #FoundersLeagueWindow class. */
enum FoundersLeagueWidgets : WidgetID {
	WID_FL_HEADER, ///< Column titles.
	WID_FL_LIST, ///< The founders.
	WID_FL_SCROLLBAR, ///< Scrollbar of the list.
	WID_FL_FOOTER, ///< What the score is.
};

#endif /* WIDGETS_STOCK_WIDGET_H */
