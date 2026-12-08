/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file banking_widget.h Types related to the banking windows (Magnate, corporate/). */

#ifndef WIDGETS_BANKING_WIDGET_H
#define WIDGETS_BANKING_WIDGET_H

/** Widgets of the #BankingWindow class. */
enum BankingWidgets : WidgetID {
	WID_BK_CAPTION, ///< Caption with the company's name.
	WID_BK_SUMMARY, ///< The position at a glance: grade, debt, interest, cash, room to borrow.
	WID_BK_SEL_ALERT, ///< Selection of the alert: shown only while there is one.
	WID_BK_ALERT, ///< The insolvency ladder in one sentence, when the company is on it or in distress.
	WID_BK_TAB_RATING, ///< Shows the credit rating. The tabs are consecutive, in #BankingTab order.
	WID_BK_TAB_BANKS, ///< Shows the banks.
	WID_BK_TAB_BONDS, ///< Shows the bonds.
	WID_BK_TAB_MATURITIES, ///< Shows the maturity ladder.
	WID_BK_TAB_COLLATERAL, ///< Shows the holdings and what is pledged.
	WID_BK_TAB_DISTRESS, ///< Shows the insolvency panel.
	WID_BK_SEL_DISTRESS_TAB, ///< Selection of the distress tab: shown only while the company is on the ladder, in distress or restructured.
	WID_BK_BALANCE_SHEET, ///< Opens the balance sheet.
	WID_BK_SEL_TAB, ///< Selection of the panel of the chosen tab.
	WID_BK_RATING, ///< The rating, its components and what earns the next grade.
	WID_BK_BANK_LABELS, ///< The labels of the banks' figures.
	WID_BK_BANK_CROWN, ///< The Crown Savings Bank's figures. The banks' columns are consecutive, in #Lender order.
	WID_BK_BANK_UNION, ///< The Union Commercial Bank's figures.
	WID_BK_BANK_MERIDIAN, ///< Meridian Capital's figures.
	WID_BK_SEL_ACTIONS_CROWN, ///< Selection of the Crown's buttons: own company only. Consecutive, in #Lender order.
	WID_BK_SEL_ACTIONS_UNION, ///< Selection of the Union Commercial Bank's buttons.
	WID_BK_SEL_ACTIONS_MERIDIAN, ///< Selection of Meridian Capital's buttons.
	WID_BK_DRAW_CROWN, ///< Draw on the Crown Savings Bank. Draw and repay buttons alternate, in #Lender order.
	WID_BK_REPAY_CROWN, ///< Repay the Crown Savings Bank.
	WID_BK_DRAW_UNION, ///< Draw on the Union Commercial Bank.
	WID_BK_REPAY_UNION, ///< Repay the Union Commercial Bank.
	WID_BK_DRAW_MERIDIAN, ///< Draw on Meridian Capital.
	WID_BK_REPAY_MERIDIAN, ///< Repay Meridian Capital.
	WID_BK_BANK_NOTES, ///< Each bank's character in a line.
	WID_BK_BOND_OFFERS, ///< The terms on offer for each maturity.
	WID_BK_SEL_BOND_ACTIONS, ///< Selection of the bond buttons: own company only.
	WID_BK_ISSUE_SHORT, ///< Issue a bond of the shortest term. The issue buttons are consecutive, in #BOND_TERMS_YEARS order.
	WID_BK_ISSUE_MEDIUM, ///< Issue a bond of the middle term.
	WID_BK_ISSUE_LONG, ///< Issue a bond of the longest term.
	WID_BK_REDEEM, ///< Redeem the selected bond early.
	WID_BK_BONDS, ///< The bonds outstanding; a click selects one.
	WID_BK_LADDER, ///< What falls due when.
	WID_BK_DISTRESS, ///< Where the company stands on the insolvency ladder and what happens next.
	WID_BK_SEL_DISTRESS_ACTIONS, ///< Selection of the distress buttons: own company only.
	WID_BK_FILE, ///< File for restructuring.
	WID_BK_REPAY_RESTRUCTURED, ///< Repay the restructured loan early.
	WID_BK_STATUS, ///< What the viewer may do here.
	WID_BK_COLLATERAL, ///< The holdings: pledged, free, and the liens on them.
	WID_BK_LIENS, ///< The pledges; a click selects one.
	WID_BK_SEL_COLLATERAL_ACTIONS, ///< Selection of the collateral buttons: own company only.
	WID_BK_PLEDGE, ///< Pledge shares to a bank.
	WID_BK_RELEASE, ///< Release the selected pledge.
};

/** Widgets of the #BalanceSheetWindow class. */
enum BalanceSheetWidgets : WidgetID {
	WID_BSH_CAPTION, ///< Caption with the company's name.
	WID_BSH_SHEET, ///< Assets, debts, net assets, earnings.
	WID_BSH_BANKING, ///< Opens the banking window.
};

#endif /* WIDGETS_BANKING_WIDGET_H */
