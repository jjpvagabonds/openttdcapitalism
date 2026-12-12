/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file balance_sheet_gui.cpp The balance sheet of one company: its assets by class, every debt by kind
 * and creditor with what is overdue and its rate, the net assets, the trailing year's earnings and
 * interest, and the retained earnings with what of them may be paid out now.
 *
 * It shows the one balance sheet the rating, the banks and the stock exchange read
 * (GetCompanyBalanceSheet(), GetBalanceSheetSummary()), valued at the last valuation. It is reached
 * from the banking window and from upstream's finance window, whose "Loan" is only the Crown Savings
 * Bank's loan: here every debt is in one place.
 */

#include "../stdafx.h"
#include "bank_func.h"
#include "banking_gui.h"
#include "corporate_gui.h"
#include "credit_func.h"
#include "stock_func.h"

#include "../company_base.h"
#include "../company_func.h"
#include "../core/geometry_func.hpp"
#include "../strings_func.h"
#include "../window_func.h"
#include "../window_gui.h"
#include "../zoom_func.h"

#include "../widgets/banking_widget.h"

#include "../table/strings.h"

#include "../safeguards.h"

/** Width the balance sheet's paragraphs are laid out for, in pixels at 1x zoom. */
static constexpr int BALANCE_SHEET_TEXT_WIDTH = 380;

/**
 * Name a debt of a balance sheet.
 * @param debt The debt.
 * @return The name, e.g. "Union Commercial Bank" or "Bond #3".
 */
static std::string GetDebtPositionName(const DebtPosition &debt)
{
	switch (debt.kind) {
		case DebtKind::BankLoan:
			if (debt.lender == Lender::CrownSavings) return GetString(STR_BALANCE_SHEET_CROWN_LOAN, GetLenderNameString(debt.lender));
			return GetString(GetLenderNameString(debt.lender));
		case DebtKind::Bond: return GetString(STR_BALANCE_SHEET_BOND, debt.id);
		case DebtKind::CompanyLoan:
			if (!Company::IsValidID(debt.creditor)) return GetString(STR_BALANCE_SHEET_LOAN_FORMER, debt.id);
			return GetString(STR_BALANCE_SHEET_LOAN_FROM, debt.creditor, debt.id);
		case DebtKind::Restructured: return GetString(STR_BALANCE_SHEET_RESTRUCTURED, debt.id);
		default: return GetCorporateNotApplicableString();
	}
}

/**
 * Build a company's balance sheet as the window shows it to a viewer: in full for the company itself and
 * its insiders, with rounded figures and without the names and rates of its loans from companies for an
 * outsider (disclosure_func.h).
 * @param company The company.
 * @param viewer The viewing company.
 * @return The panel.
 */
static CorporatePanel BuildBalanceSheetPanel(CompanyID company, CompanyID viewer)
{
	CorporatePanel panel;
	const CompanyDisclosure d = GetCompanyDisclosure(viewer, company);
	const CompanyBalanceSheet sheet = GetCompanyBalanceSheet(company, StockQueryBasis::LastValuation);
	const BalanceSheetSummary sum = GetBalanceSheetSummary(sheet);
	const std::string na = GetCorporateNotApplicableString();
	auto money = [&d](Money m, bool red_if_negative = true) { return CorporateCell{GetCorporateFigureString(d, m), red_if_negative && m < 0 ? TC_RED : TC_WHITE}; };
	auto figure = [&d](Money m) { return GetCorporateFigureString(d, m); };

	CorporateTable assets;
	assets.headers = {GetString(STR_BALANCE_SHEET_ASSETS), GetString(STR_BALANCE_SHEET_COLUMN_VALUE)};
	assets.AddRow({{GetString(sheet.cash < 0 ? STR_BALANCE_SHEET_OVERDRAFT : STR_BALANCE_SHEET_CASH), TC_GOLD}, money(sheet.cash)});
	assets.AddRow({{GetString(STR_BALANCE_SHEET_VEHICLES), TC_GOLD}, money(sheet.vehicles)});
	assets.AddRow({{GetString(STR_BALANCE_SHEET_SHAREHOLDINGS), TC_GOLD}, money(sheet.shareholdings)});
	assets.AddRow({{GetString(STR_BALANCE_SHEET_RECEIVABLES), TC_GOLD}, money(sheet.receivables)});
	assets.AddRow({{GetString(STR_BALANCE_SHEET_TOTAL_ASSETS), TC_GOLD}, money(sum.total_assets)}, true);
	panel.AddTable(std::move(assets));

	CorporateTable debts;
	debts.headers = {GetString(STR_BALANCE_SHEET_DEBTS), GetString(STR_BALANCE_SHEET_COLUMN_RATE), GetString(STR_BALANCE_SHEET_COLUMN_OVERDUE), GetString(STR_BALANCE_SHEET_COLUMN_OWED)};
	for (const DebtPosition &debt : sheet.debts) {
		/* Every bank is listed, owed or not: the Crown's loan is the finance window's. */
		if (debt.principal == 0 && debt.kind != DebtKind::BankLoan) continue;
		/* A loan from a company is a private dealing: an outsider sees that there is one, not with whom or at what rate. */
		const bool hidden = !d.IsFull() && debt.kind == DebtKind::CompanyLoan;
		debts.AddRow({{hidden ? GetString(STR_BALANCE_SHEET_LOAN_UNDISCLOSED) : GetDebtPositionName(debt), TC_GOLD}, {debt.principal != 0 && !hidden ? GetCorporatePercentString(debt.rate) : na},
				{debt.arrears > 0 ? GetCorporateMoneyString(debt.arrears) : na, debt.arrears > 0 ? TC_RED : TC_WHITE}, money(debt.principal)});
	}
	debts.AddRow({{GetString(STR_BALANCE_SHEET_TOTAL_DEBT), TC_GOLD}, {}, {sum.arrears > 0 ? GetCorporateMoneyString(sum.arrears) : na, sum.arrears > 0 ? TC_RED : TC_WHITE}, money(sum.total_debt)}, true);
	panel.AddTable(std::move(debts));

	CorporateFigures net;
	net.push_back({GetString(STR_BALANCE_SHEET_NET_ASSETS), figure(sum.net_assets), sum.net_assets < 0 ? TC_RED : TC_WHITE});
	panel.AddFigures(std::move(net));

	CorporateFigures earnings;
	auto add = [&earnings](StringID label, std::string value, TextColour colour = TC_WHITE) { earnings.push_back({GetString(label), std::move(value), colour}); };
	add(STR_BALANCE_SHEET_EBIT, figure(sum.ebit), sum.ebit < 0 ? TC_RED : TC_WHITE);
	add(STR_BALANCE_SHEET_INTEREST_PAID, figure(sum.interest_paid));
	add(STR_BALANCE_SHEET_PROFIT, figure(sum.profit), sum.profit < 0 ? TC_RED : TC_WHITE);
	add(STR_BALANCE_SHEET_INTEREST_COST, figure(sum.annual_interest_cost));
	add(STR_BALANCE_SHEET_ASSET_VALUE, figure(sum.asset_value));
	add(STR_BALANCE_SHEET_LEVERAGE, GetCorporateShareFigureString(d, BasisPoints{static_cast<int32_t>(std::clamp<int64_t>(sum.leverage, 0, INT32_MAX))}));
	const StockDividendCoverage coverage = GetStockDividendCoverage(company);
	add(STR_BALANCE_SHEET_RETAINED, figure(sheet.retained_earnings), sheet.retained_earnings < 0 ? TC_RED : TC_WHITE);
	const InsolvencyStatus status = GetInsolvencyStatus(company);
	add(STR_BALANCE_SHEET_DISTRIBUTABLE, status.dividends_barred ? GetString(STR_BALANCE_SHEET_DISTRIBUTABLE_BARRED) : figure(coverage.distributable), status.dividends_barred ? TC_ORANGE : TC_WHITE);
	panel.AddFigures(std::move(earnings));

	panel.AddText(GetString(STR_BALANCE_SHEET_NOTE), TC_BLACK, FS_SMALL);
	if (!d.IsFull()) panel.AddText(GetString(STR_BALANCE_SHEET_OUTSIDER, company, GetStockStakeThreshold(StakeLevel::Insider).base() / BASIS_POINTS_PER_PERCENT), TC_ORANGE, FS_SMALL);
	return panel;
}

/** The balance sheet of one company; the window number is the company. */
struct BalanceSheetWindow : Window {
	CorporatePanel sheet{}; ///< What the window shows.
	CompanyID viewer = CompanyID::Invalid(); ///< The local company the sheet was built for.
	bool pending = false; ///< Whether the systems told of changes not yet queried.
	Dimension laid_out{}; ///< The size the sheet asked for at the last layout.

	/**
	 * Create the window.
	 * @param desc The window description.
	 * @param company The company.
	 */
	BalanceSheetWindow(WindowDesc &desc, WindowNumber company) : Window(desc)
	{
		this->window_number = company;
		this->viewer = _local_company;
		this->sheet = BuildBalanceSheetPanel(static_cast<CompanyID>(company), this->viewer);
		this->InitNested(company);
		this->owner = static_cast<Owner>(this->window_number);
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		if (widget == WID_BSH_CAPTION) return GetString(STR_BALANCE_SHEET_CAPTION, this->window_number, this->window_number);
		return this->Window::GetWidgetString(widget, stringid);
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		if (widget != WID_BSH_SHEET) return;
		this->laid_out = GetCorporatePanelSize(this->sheet, ScaleGUITrad(BALANCE_SHEET_TEXT_WIDTH));
		size = maxdim(size, this->laid_out);
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		if (widget == WID_BSH_SHEET) DrawCorporatePanel(r, this->sheet);
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		if (widget == WID_BSH_BANKING && !this->IsWidgetDisabled(widget)) ShowBankingWindow(static_cast<CompanyID>(this->window_number));
	}

	void OnPaint() override
	{
		if (this->pending || this->viewer != _local_company) {
			this->pending = false;
			this->viewer = _local_company;
			this->sheet = BuildBalanceSheetPanel(static_cast<CompanyID>(this->window_number), this->viewer);
			const Dimension needed = GetCorporatePanelSize(this->sheet, ScaleGUITrad(BALANCE_SHEET_TEXT_WIDTH));
			if (needed.width > this->laid_out.width || needed.height != this->laid_out.height) {
				this->ReInit();
				return;
			}
		}
		this->SetWidgetDisabledState(WID_BSH_BANKING, !IsBankingEnabled());
		this->DrawWidgets();
	}

	/**
	 * Some data on this window has become invalid: the company's credit changed, or a day passed.
	 * @param data Unused.
	 * @param gui_scope Whether the call is done from GUI scope.
	 */
	void OnInvalidateData([[maybe_unused]] int data = 0, bool gui_scope = true) override
	{
		if (!gui_scope) return;
		if (!Company::IsValidID(static_cast<CompanyID>(this->window_number))) {
			this->Close();
			return;
		}
		this->pending = true;
		this->SetDirty();
	}
};

/** The widgets of the balance sheet. */
static constexpr std::initializer_list<NWidgetPart> _nested_balance_sheet_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, COLOUR_GREY),
		NWidget(WWT_CAPTION, COLOUR_GREY, WID_BSH_CAPTION), SetToolTip(STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_SHADEBOX, COLOUR_GREY),
		NWidget(WWT_STICKYBOX, COLOUR_GREY),
	EndContainer(),
	NWidget(WWT_PANEL, COLOUR_GREY),
		NWidget(WWT_EMPTY, INVALID_COLOUR, WID_BSH_SHEET), SetPadding(WidgetDimensions::unscaled.sparse), SetFill(1, 1), SetToolTip(STR_BALANCE_SHEET_TOOLTIP),
	EndContainer(),
	NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_BSH_BANKING), SetStringTip(STR_BALANCE_SHEET_BANKING, STR_BALANCE_SHEET_BANKING_TOOLTIP), SetFill(1, 0),
};

/** The description of the balance sheet. */
static WindowDesc _balance_sheet_desc(
	WDP_AUTO, "corporate_balance_sheet", 0, 0,
	WC_BALANCE_SHEET, WC_NONE,
	{},
	_nested_balance_sheet_widgets
);

/**
 * Open the balance sheet of a company, or bring it to the front.
 * @param company The company.
 */
void ShowBalanceSheetWindow(CompanyID company)
{
	if (!Company::IsValidID(company) || !_settings_game.corporate.enabled) return;
	AllocateWindowDescFront<BalanceSheetWindow>(_balance_sheet_desc, company);
}
