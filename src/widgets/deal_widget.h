/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file deal_widget.h Types related to the windows of deals between companies (Magnate, corporate/). */

#ifndef WIDGETS_DEAL_WIDGET_H
#define WIDGETS_DEAL_WIDGET_H

/** Widgets of the #TakeoversWindow class. */
enum TakeoverWidgets : WidgetID {
	WID_TO_OFFERS, ///< The open tender offers; a click opens the target's shares window.
	WID_TO_RECORD, ///< Recent results and the viewer's waiting periods.
	WID_TO_FOOTER, ///< The rules in a few words.
};

/** Widgets of the #CompanyLoansWindow class. */
enum CompanyLoanWidgets : WidgetID {
	WID_CL_ALERT, ///< Offers awaiting the viewer's answer, with their lapse dates.
	WID_CL_OFFERS, ///< Offers and requests made and received; a click selects one.
	WID_CL_LOANS, ///< Loans as lender and as borrower; a click selects one.
	WID_CL_DETAILS, ///< What the selected offer or loan means.
	WID_CL_SEL_ACTIONS, ///< Selection of the buttons: a company's, none for a spectator.
	WID_CL_OFFER, ///< Offer a loan to a company.
	WID_CL_REQUEST, ///< Ask a company for a loan.
	WID_CL_ACCEPT, ///< Accept the selected offer.
	WID_CL_DECLINE, ///< Decline the selected offer.
	WID_CL_WITHDRAW, ///< Withdraw the selected offer.
	WID_CL_REPAY, ///< Repay the selected loan early.
	WID_CL_FOOTER, ///< The rules in a few words.
};

/** Widgets of the #AuctionsWindow class. */
enum AuctionWidgets : WidgetID {
	WID_AU_LOTS, ///< The open auctions; a click selects one.
	WID_AU_LOT_DETAILS, ///< What a bidder may know of the selected lot.
	WID_AU_SEL_LOT_ACTIONS, ///< Selection of the lot buttons: a company's, none for a spectator.
	WID_AU_BID, ///< Bid for the selected lot, or change the bid.
	WID_AU_WITHDRAW_BID, ///< Withdraw the bid for the selected lot.
	WID_AU_SALES, ///< Companies the court offers for sale; a click selects one.
	WID_AU_SALE_DETAILS, ///< What a buyer of the selected company pays and inherits.
	WID_AU_SEL_SALE_ACTIONS, ///< Selection of the sale buttons: a company's, none for a spectator.
	WID_AU_BUY, ///< Buy the selected company.
	WID_AU_RESULTS, ///< Past auctions the viewer took part in.
};

#endif /* WIDGETS_DEAL_WIDGET_H */
