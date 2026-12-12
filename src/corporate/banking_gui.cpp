/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file banking_gui.cpp The banking window of one company: its position at a glance (rating, debt,
 * interest, cash, what the banks still lend, what falls due), the insolvency ladder in one sentence
 * when it is on it, and tabs: the credit rating and why, the three banks with their orders, the bonds
 * with theirs, the maturity ladder, and — while it matters — the distress panel.
 *
 * Everything shown is built by the panel builders (banking_gui.h) from the credit systems' queries,
 * once per invalidation; the systems invalidate the window after every operation and every day
 * (InvalidateCreditWindows()). Invalidations are coalesced: the window notes the most thorough one and
 * queries once when it is painted. A mere day does not ask the court for its restructuring preview,
 * which walks the vehicles. Orders open the order dialog (corporate_order_gui.h) for the local company's
 * own window only; another company's window shows what the queries tell anyone.
 */

#include "../stdafx.h"
#include "bank_func.h"
#include "banking_gui.h"
#include "corporate_gui.h"
#include "deal_gui.h"

#include "../company_base.h"
#include "../company_func.h"
#include "../core/geometry_func.hpp"
#include "../gfx_func.h"
#include "../strings_func.h"
#include "../window_func.h"
#include "../window_gui.h"
#include "../zoom_func.h"

#include "../widgets/banking_widget.h"

#include "../table/strings.h"

#include "../safeguards.h"

/** Width the banking window's paragraphs are laid out for, in pixels at 1x zoom. */
static constexpr int BANKING_TEXT_WIDTH = 460;
/** Lines of text the footer has room for. */
static constexpr uint BANKING_FOOTER_LINES = 2;
/** Rows the list of pledges has room for at least, so the tab does not jump at a pledge. */
static constexpr size_t BANKING_MIN_LIEN_ROWS = 2;

static_assert(WID_BK_TAB_DISTRESS - WID_BK_TAB_RATING + 1 == to_underlying(BankingTab::End));
static_assert(WID_BK_BANK_MERIDIAN - WID_BK_BANK_CROWN + 1 == LENDER_COUNT);
static_assert(WID_BK_REPAY_MERIDIAN - WID_BK_DRAW_CROWN + 1 == LENDER_COUNT * 2);
static_assert(WID_BK_ISSUE_LONG - WID_BK_ISSUE_SHORT + 1 == BOND_TERM_COUNT);

/** No invalidation waiting to be applied. */
static constexpr int BANKING_NOTHING_PENDING = -1;

/** The banking window of one company; the window number is the company. */
struct BankingWindow : Window {
	BankingTab tab = BankingTab::Rating; ///< The tab shown.
	BankingView view{}; ///< Everything shown.
	int pending = BANKING_NOTHING_PENDING; ///< The most thorough invalidation not yet applied (#CorporateInvalidation).
	int selected_bond = -1; ///< The bond selected in the list, or -1.
	int selected_lien = -1; ///< The pledge selected in the list, or -1.
	std::map<WidgetID, Dimension> laid_out{}; ///< The size each content widget asked for at the last layout.

	/**
	 * Create the window.
	 * @param desc The window description.
	 * @param company The company.
	 */
	BankingWindow(WindowDesc &desc, WindowNumber company) : Window(desc)
	{
		this->window_number = company;
		this->Refresh(CI_CHANGED);
		/* A company in trouble opens on its trouble. */
		if (this->view.distress) this->tab = BankingTab::Distress;
		this->CreateNestedTree();
		this->SetupPlanes();
		this->FinishInitNested(company);
		this->owner = static_cast<Owner>(this->window_number);
		this->UpdateButtons();
	}

	/**
	 * Get the company.
	 * @return The company the window shows.
	 */
	CompanyID GetCompany() const
	{
		return static_cast<CompanyID>(this->window_number);
	}

	/**
	 * Query everything the window shows.
	 * @param invalidation Why (#CorporateInvalidation): a mere day keeps the restructuring preview.
	 */
	void Refresh(int invalidation)
	{
		BankingView &v = this->view;
		v.company = this->GetCompany();
		v.viewer = _local_company;
		v.own = Company::IsValidID(v.viewer) && v.viewer == v.company;
		v.disclosure = GetCompanyDisclosure(v.viewer, v.company);
		BuildBankingSummary(v);
		BuildCreditRatingPanel(v);
		BuildBankPanel(v);
		BuildBondPanel(v);
		BuildMaturityPanel(v);
		BuildCollateralPanel(v);
		BuildDistressPanel(v, invalidation != CI_DAY);
		const uint insider = GetStockStakeThreshold(StakeLevel::Insider).base() / BASIS_POINTS_PER_PERCENT;
		if (!v.banking) {
			v.footer = GetString(STR_BANKING_FOOTER_OFF);
		} else if (v.own) {
			v.footer = GetString(STR_BANKING_FOOTER_OWN);
		} else if (v.disclosure.IsFull()) {
			v.footer = GetString(STR_BANKING_FOOTER_INSIDER, v.company, insider);
		} else if (Company::IsValidID(v.viewer)) {
			v.footer = GetString(STR_BANKING_FOOTER_OUTSIDER, v.company, insider);
		} else {
			v.footer = GetString(STR_BANKING_FOOTER_SPECTATOR_OUTSIDER, insider);
		}
		if (this->tab == BankingTab::Distress && !v.distress) this->tab = BankingTab::Rating;
		if (this->selected_bond >= static_cast<int>(v.bond_ids.size())) this->selected_bond = -1;
		if (this->selected_lien >= static_cast<int>(v.lien_ids.size())) this->selected_lien = -1;
	}

	/**
	 * Get the planes the selections should show now.
	 * @return The planes, in the order SetupPlanes() sets them.
	 */
	std::array<int, 9> GetPlanes() const
	{
		const int actions = this->view.own ? 0 : SZSP_NONE;
		return {to_underlying(this->tab), this->view.alert.empty() ? SZSP_NONE : 0, this->view.distress ? 0 : SZSP_NONE, actions, actions, actions, actions, actions, actions};
	}

	/** The selections in the order of GetPlanes(). */
	static constexpr std::array<WidgetID, 9> SELECTIONS{WID_BK_SEL_TAB, WID_BK_SEL_ALERT, WID_BK_SEL_DISTRESS_TAB, WID_BK_SEL_ACTIONS_CROWN, WID_BK_SEL_ACTIONS_UNION, WID_BK_SEL_ACTIONS_MERIDIAN,
			WID_BK_SEL_BOND_ACTIONS, WID_BK_SEL_DISTRESS_ACTIONS, WID_BK_SEL_COLLATERAL_ACTIONS};

	/** Show the tab, the alert, the distress tab and the order buttons as the view wants them. */
	void SetupPlanes()
	{
		const std::array<int, 9> planes = this->GetPlanes();
		for (size_t i = 0; i < SELECTIONS.size(); i++) this->GetWidget<NWidgetStacked>(SELECTIONS[i])->SetDisplayedPlane(planes[i]);
	}

	/**
	 * Check whether the selections show other planes than the view wants.
	 * @return True when SetupPlanes() would change anything.
	 */
	bool PlanesChanged() const
	{
		const std::array<int, 9> planes = this->GetPlanes();
		for (size_t i = 0; i < SELECTIONS.size(); i++) {
			if (this->GetWidget<NWidgetStacked>(SELECTIONS[i])->shown_plane != planes[i]) return true;
		}
		return false;
	}

	/** Enable the orders that are possible now and lower the tab shown. */
	void UpdateButtons()
	{
		const BankingView &v = this->view;
		for (int i = 0; i < to_underlying(BankingTab::End); i++) this->SetWidgetLoweredState(WID_BK_TAB_RATING + i, i == to_underlying(this->tab));
		for (size_t i = 0; i < v.bank_refusals.size(); i++) this->SetWidgetDisabledState(WID_BK_DRAW_CROWN + static_cast<WidgetID>(i), !v.own || !v.bank_refusals[i].empty());
		for (size_t i = 0; i < v.issue_refusals.size(); i++) this->SetWidgetDisabledState(WID_BK_ISSUE_SHORT + static_cast<WidgetID>(i), !v.own || !v.issue_refusals[i].empty());
		this->SetWidgetDisabledState(WID_BK_REDEEM, !v.own || this->selected_bond < 0 || !v.redeem_refusals[this->selected_bond].empty());
		this->SetWidgetDisabledState(WID_BK_FILE, !v.own || !v.file_refusal.empty());
		this->SetWidgetDisabledState(WID_BK_REPAY_RESTRUCTURED, !v.own || v.restructured_loan == 0 || !v.repay_refusal.empty());
		this->SetWidgetDisabledState(WID_BK_PLEDGE, !v.own || !v.pledge_refusal.empty());
		this->SetWidgetDisabledState(WID_BK_RELEASE, !v.own || this->selected_lien < 0 || !v.release_refusals[this->selected_lien].empty());
		this->SetWidgetDisabledState(WID_BK_BALANCE_SHEET, !_settings_game.corporate.enabled);
	}

	/**
	 * Get the tab a content widget belongs to.
	 * @param widget The widget.
	 * @return The tab; BankingTab::End for the widgets every tab shows.
	 */
	static BankingTab GetWidgetTab(WidgetID widget)
	{
		switch (widget) {
			case WID_BK_RATING: return BankingTab::Rating;
			case WID_BK_BANK_LABELS:
			case WID_BK_BANK_CROWN:
			case WID_BK_BANK_UNION:
			case WID_BK_BANK_MERIDIAN:
			case WID_BK_BANK_NOTES: return BankingTab::Banks;
			case WID_BK_BOND_OFFERS:
			case WID_BK_BONDS: return BankingTab::Bonds;
			case WID_BK_LADDER: return BankingTab::Maturities;
			case WID_BK_COLLATERAL:
			case WID_BK_LIENS: return BankingTab::Collateral;
			case WID_BK_DISTRESS: return BankingTab::Distress;
			default: return BankingTab::End;
		}
	}

	/**
	 * Get the size a content widget needs for the data shown. The panels of the other tabs ask for
	 * nothing, so the window fits the tab shown (it is laid out again when the tab changes).
	 * @param widget The widget.
	 * @return The size; zero for widgets without content of their own.
	 */
	Dimension GetContentSize(WidgetID widget) const
	{
		const BankingTab tab = GetWidgetTab(widget);
		if (tab != BankingTab::End && tab != this->tab) return {0, 0};
		if (widget == WID_BK_SUMMARY) {
			/* The summary spans the window: as wide as the widest tab, so the window keeps its width when the tab changes. */
			const BankingView &v = this->view;
			const Dimension left = GetCorporateFiguresSize(v.summary_left);
			const Dimension right = GetCorporateFiguresSize(v.summary_right);
			return {std::max<uint>(left.width + right.width + WidgetDimensions::scaled.hsep_wide * 4, this->GetWidestTab()), std::max(left.height, right.height)};
		}
		return this->GetNaturalSize(widget);
	}

	/**
	 * Get the width of the widest tab, whichever is shown.
	 * @return The width of its content.
	 */
	uint GetWidestTab() const
	{
		const int bank_gap = WidgetDimensions::scaled.hsep_wide * 2;
		uint banks = 0;
		for (WidgetID column = WID_BK_BANK_LABELS; column <= WID_BK_BANK_MERIDIAN; column++) banks += this->GetNaturalSize(column).width + (column > WID_BK_BANK_LABELS ? bank_gap : 0);
		uint widest = banks;
		for (WidgetID widget : {WID_BK_RATING, WID_BK_BANK_NOTES, WID_BK_BOND_OFFERS, WID_BK_BONDS, WID_BK_LADDER, WID_BK_COLLATERAL, WID_BK_LIENS, WID_BK_DISTRESS}) {
			widest = std::max(widest, this->GetNaturalSize(widget).width);
		}
		return widest;
	}

	/**
	 * Get the size a content widget needs for the data shown, whether or not its tab is shown.
	 * @param widget The widget.
	 * @return The size; zero for widgets without content of their own.
	 */
	Dimension GetNaturalSize(WidgetID widget) const
	{
		const BankingView &v = this->view;
		const int text_width = ScaleGUITrad(BANKING_TEXT_WIDTH);
		switch (widget) {
			case WID_BK_ALERT: return {static_cast<uint>(text_width), static_cast<uint>(GetStringHeight(v.alert, text_width))};
			case WID_BK_RATING: return GetCorporatePanelSize(v.rating, text_width);
			case WID_BK_BANK_LABELS:
			case WID_BK_BANK_CROWN:
			case WID_BK_BANK_UNION:
			case WID_BK_BANK_MERIDIAN: return GetCorporateTableColumnSize(v.banks, widget - WID_BK_BANK_LABELS);
			case WID_BK_BANK_NOTES: return v.bank_notes.blocks.empty() ? Dimension{0, 0} : GetCorporatePanelSize(v.bank_notes, text_width);
			case WID_BK_BOND_OFFERS: return GetCorporatePanelSize(v.bond_offers, text_width);
			case WID_BK_BONDS: {
				/* Room for every bond a company may have, so the window does not jump at an issue. */
				CorporateTable sample = v.bonds;
				while (sample.rows.size() < BOND_MAX_OUTSTANDING) sample.AddRow({});
				return GetCorporateTableSize(sample);
			}
			case WID_BK_LADDER: return GetCorporatePanelSize(v.ladder, text_width);
			case WID_BK_COLLATERAL: return GetCorporatePanelSize(v.collateral, text_width);
			case WID_BK_LIENS: {
				if (!v.disclosure.IsFull()) return {0, 0};
				CorporateTable sample = v.liens;
				while (sample.rows.size() < BANKING_MIN_LIEN_ROWS) sample.AddRow({});
				return GetCorporateTableSize(sample);
			}
			case WID_BK_DISTRESS: return GetCorporatePanelSize(v.distress_panel, text_width);
			case WID_BK_STATUS: return {static_cast<uint>(text_width), BANKING_FOOTER_LINES * GetCharacterHeight(FS_NORMAL)};
			default: return {0, 0};
		}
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

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		switch (widget) {
			case WID_BK_CAPTION: return GetString(STR_BANKING_CAPTION, this->GetCompany(), this->GetCompany());
			case WID_BK_ISSUE_SHORT:
			case WID_BK_ISSUE_MEDIUM:
			case WID_BK_ISSUE_LONG: return GetString(STR_BANKING_ISSUE_BUTTON, BOND_TERMS_YEARS[widget - WID_BK_ISSUE_SHORT]);
			default: return this->Window::GetWidgetString(widget, stringid);
		}
	}

	void OnInit() override
	{
		/* A layout starts: widgets in hidden selections are not measured, and must not be compared later. */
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
		const BankingView &v = this->view;
		switch (widget) {
			case WID_BK_SUMMARY: {
				const int gap = WidgetDimensions::scaled.hsep_wide * 4;
				const int half = (r.Width() - gap) / 2;
				const bool rtl = _current_text_dir == TD_RTL;
				DrawCorporateFigures(r.WithWidth(half, rtl), v.summary_left);
				DrawCorporateFigures(r.WithWidth(half, !rtl), v.summary_right);
				break;
			}
			case WID_BK_ALERT: DrawStringMultiLine(r, v.alert, v.alert_colour); break;
			case WID_BK_RATING: DrawCorporatePanel(r, v.rating); break;
			case WID_BK_BANK_LABELS:
			case WID_BK_BANK_CROWN:
			case WID_BK_BANK_UNION:
			case WID_BK_BANK_MERIDIAN: DrawCorporateTableColumn(r, v.banks, widget - WID_BK_BANK_LABELS); break;
			case WID_BK_BANK_NOTES: DrawCorporatePanel(r, v.bank_notes); break;
			case WID_BK_BOND_OFFERS: DrawCorporatePanel(r, v.bond_offers); break;
			case WID_BK_BONDS:
				if (v.bonds.rows.empty()) {
					DrawString(r.left, r.right, r.top, STR_BANKING_BONDS_NONE, TC_BLACK);
				} else {
					DrawCorporateTable(r, v.bonds, this->selected_bond);
				}
				break;
			case WID_BK_LADDER: DrawCorporatePanel(r, v.ladder); break;
			case WID_BK_COLLATERAL: DrawCorporatePanel(r, v.collateral); break;
			case WID_BK_LIENS:
				if (!v.disclosure.IsFull()) break;
				DrawCorporateTable(r, v.liens, this->selected_lien);
				if (v.liens.rows.empty()) DrawString(r.left, r.right, r.top + GetCorporateFigureLineHeight() + WidgetDimensions::scaled.vsep_normal, STR_BANKING_COLLATERAL_NO_PLEDGES, TC_BLACK);
				break;
			case WID_BK_DISTRESS: DrawCorporatePanel(r, v.distress_panel); break;
			case WID_BK_STATUS: DrawStringMultiLine(r, v.footer, TC_BLACK); break;
		}
	}

	/**
	 * Show a button's tooltip: what it does and, when it is disabled, why.
	 * @param description What the button does.
	 * @param refusal Why it is not possible now; empty when it is.
	 * @param close_cond When to close the tooltip.
	 */
	void ShowOrderTooltip(std::string description, const std::string &refusal, TooltipCloseCondition close_cond)
	{
		if (refusal.empty()) {
			GuiShowTooltips(this, GetEncodedString(STR_BANKING_TOOLTIP, std::move(description)), close_cond);
		} else {
			GuiShowTooltips(this, GetEncodedString(STR_BANKING_TOOLTIP_REFUSED, std::move(description), refusal), close_cond);
		}
	}

	bool OnTooltip([[maybe_unused]] Point pt, WidgetID widget, TooltipCloseCondition close_cond) override
	{
		const BankingView &v = this->view;
		if (IsInsideMM(widget, WID_BK_BANK_CROWN, WID_BK_BANK_MERIDIAN + 1)) {
			/* Each bank's character with its own rules filled in, where the column is. */
			GuiShowTooltips(this, GetEncodedString(STR_BANKING_BANK_COLUMN_TOOLTIP, v.bank_characters[widget - WID_BK_BANK_CROWN]), close_cond);
			return true;
		}
		if (IsInsideMM(widget, WID_BK_DRAW_CROWN, WID_BK_REPAY_MERIDIAN + 1)) {
			const int index = widget - WID_BK_DRAW_CROWN;
			const Lender lender = static_cast<Lender>(index / 2);
			this->ShowOrderTooltip(GetString(index % 2 == 0 ? STR_BANKING_DRAW_DESCRIPTION : STR_BANKING_REPAY_DESCRIPTION, GetLenderNameString(lender)), v.bank_refusals[index], close_cond);
			return true;
		}
		if (IsInsideMM(widget, WID_BK_ISSUE_SHORT, WID_BK_ISSUE_LONG + 1)) {
			const size_t index = widget - WID_BK_ISSUE_SHORT;
			this->ShowOrderTooltip(GetString(STR_BANKING_ISSUE_DESCRIPTION, BOND_TERMS_YEARS[index]), v.issue_refusals[index], close_cond);
			return true;
		}
		switch (widget) {
			case WID_BK_REDEEM: {
				std::string refusal = this->selected_bond < 0 ? GetString(STR_BANKING_REDEEM_SELECT) : v.redeem_refusals[this->selected_bond];
				this->ShowOrderTooltip(GetString(STR_BANKING_REDEEM_DESCRIPTION), refusal, close_cond);
				return true;
			}
			case WID_BK_FILE:
				this->ShowOrderTooltip(GetString(STR_BANKING_FILE_DESCRIPTION), v.file_refusal, close_cond);
				return true;
			case WID_BK_PLEDGE:
				this->ShowOrderTooltip(GetString(STR_BANKING_PLEDGE_DESCRIPTION), v.pledge_refusal, close_cond);
				return true;
			case WID_BK_RELEASE: {
				std::string refusal = this->selected_lien < 0 ? GetString(STR_BANKING_RELEASE_SELECT) : v.release_refusals[this->selected_lien];
				this->ShowOrderTooltip(GetString(STR_BANKING_RELEASE_DESCRIPTION), refusal, close_cond);
				return true;
			}
			case WID_BK_REPAY_RESTRUCTURED:
				this->ShowOrderTooltip(GetString(STR_BANKING_REPAY_RESTRUCTURED_DESCRIPTION), v.restructured_loan == 0 ? GetString(STR_BANKING_NO_RESTRUCTURED_LOAN) : v.repay_refusal, close_cond);
				return true;
			default:
				return false;
		}
	}

	void OnClick(Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		const CompanyID company = this->GetCompany();
		if (IsInsideMM(widget, WID_BK_TAB_RATING, WID_BK_TAB_DISTRESS + 1)) {
			if (widget == WID_BK_TAB_DISTRESS && !this->view.distress) return;
			this->tab = static_cast<BankingTab>(widget - WID_BK_TAB_RATING);
			this->SetupPlanes();
			this->UpdateButtons();
			this->ReInit();
			return;
		}
		if (this->IsWidgetDisabled(widget)) return;
		if (IsInsideMM(widget, WID_BK_DRAW_CROWN, WID_BK_REPAY_MERIDIAN + 1)) {
			const int index = widget - WID_BK_DRAW_CROWN;
			ShowBankOrderWindow(this, company, static_cast<Lender>(index / 2), index % 2 == 0 ? BankAction::Draw : BankAction::Repay);
			return;
		}
		if (IsInsideMM(widget, WID_BK_ISSUE_SHORT, WID_BK_ISSUE_LONG + 1)) {
			ShowBondOrderWindow(this, company, BondAction::Issue, BOND_TERMS_YEARS[widget - WID_BK_ISSUE_SHORT]);
			return;
		}
		switch (widget) {
			case WID_BK_REDEEM:
				if (this->selected_bond >= 0) ShowBondOrderWindow(this, company, BondAction::Redeem, this->view.bond_ids[this->selected_bond]);
				break;

			case WID_BK_BONDS: {
				const int row = GetCorporateTableRowAt(this->GetWidget<NWidgetBase>(widget)->GetCurrentRect(), this->view.bonds, pt.y);
				this->selected_bond = row == this->selected_bond ? -1 : row;
				this->UpdateButtons();
				this->SetDirty();
				break;
			}

			case WID_BK_LIENS: {
				const int row = GetCorporateTableRowAt(this->GetWidget<NWidgetBase>(widget)->GetCurrentRect(), this->view.liens, pt.y);
				this->selected_lien = row == this->selected_lien ? -1 : row;
				this->UpdateButtons();
				this->SetDirty();
				break;
			}

			case WID_BK_PLEDGE:
				ShowCollateralOrderWindow(this, CollateralAction::Pledge, 0, CompanyID::Invalid());
				break;

			case WID_BK_RELEASE:
				if (this->selected_lien >= 0) ShowCollateralOrderWindow(this, CollateralAction::Release, this->view.lien_ids[this->selected_lien], CompanyID::Invalid());
				break;

			case WID_BK_FILE:
				ShowInsolvencyOrderWindow(this, company, InsolvencyAction::File, 0);
				break;

			case WID_BK_REPAY_RESTRUCTURED:
				ShowInsolvencyOrderWindow(this, company, InsolvencyAction::RepayRestructured, this->view.restructured_loan);
				break;

			case WID_BK_BALANCE_SHEET:
				ShowBalanceSheetWindow(company);
				break;
		}
	}

	void OnPaint() override
	{
		/* The local company changed (a takeover, a cheat, a network client joining a company), or the systems told of changes: query once. */
		if (this->view.viewer != _local_company || this->pending != BANKING_NOTHING_PENDING) {
			this->Refresh(this->view.viewer != _local_company ? CI_CHANGED : this->pending);
			this->pending = BANKING_NOTHING_PENDING;
			if (this->PlanesChanged() || this->NeedsLayout()) {
				this->SetupPlanes();
				this->UpdateButtons();
				this->ReInit();
				return;
			}
		}
		this->UpdateButtons();
		this->DrawWidgets();
	}

	/**
	 * Some data on this window has become invalid: the systems changed the company's credit, or a day passed.
	 * @param data What changed (#CorporateInvalidation).
	 * @param gui_scope Whether the call is done from GUI scope.
	 */
	void OnInvalidateData(int data = 0, bool gui_scope = true) override
	{
		if (!gui_scope) return;
		if (!Company::IsValidID(this->GetCompany())) {
			this->Close();
			return;
		}
		/* CI_CHANGED (0) is more thorough than CI_DAY (1). */
		this->pending = this->pending == BANKING_NOTHING_PENDING ? data : std::min(this->pending, data);
		this->SetDirty();
	}
};

/** The widgets of the banking window. */
static constexpr std::initializer_list<NWidgetPart> _nested_banking_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, COLOUR_GREY),
		NWidget(WWT_CAPTION, COLOUR_GREY, WID_BK_CAPTION), SetToolTip(STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_SHADEBOX, COLOUR_GREY),
		NWidget(WWT_DEFSIZEBOX, COLOUR_GREY),
		NWidget(WWT_STICKYBOX, COLOUR_GREY),
	EndContainer(),
	NWidget(WWT_PANEL, COLOUR_GREY),
		NWidget(NWID_VERTICAL), SetPadding(WidgetDimensions::unscaled.sparse), SetPIP(0, WidgetDimensions::unscaled.vsep_wide, 0),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_BK_SUMMARY), SetFill(1, 0), SetResize(1, 0), SetToolTip(STR_BANKING_SUMMARY_TOOLTIP),
			NWidget(NWID_SELECTION, INVALID_COLOUR, WID_BK_SEL_ALERT),
				NWidget(WWT_EMPTY, INVALID_COLOUR, WID_BK_ALERT), SetFill(1, 0), SetResize(1, 0), SetToolTip(STR_BANKING_ALERT_TOOLTIP),
			EndContainer(),
		EndContainer(),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_TEXTBTN, COLOUR_GREY, WID_BK_TAB_RATING), SetStringTip(STR_BANKING_TAB_RATING, STR_BANKING_TAB_RATING_TOOLTIP), SetFill(1, 0), SetResize(1, 0),
		NWidget(WWT_TEXTBTN, COLOUR_GREY, WID_BK_TAB_BANKS), SetStringTip(STR_BANKING_TAB_BANKS, STR_BANKING_TAB_BANKS_TOOLTIP), SetFill(1, 0), SetResize(1, 0),
		NWidget(WWT_TEXTBTN, COLOUR_GREY, WID_BK_TAB_BONDS), SetStringTip(STR_BANKING_TAB_BONDS, STR_BANKING_TAB_BONDS_TOOLTIP), SetFill(1, 0), SetResize(1, 0),
		NWidget(WWT_TEXTBTN, COLOUR_GREY, WID_BK_TAB_MATURITIES), SetStringTip(STR_BANKING_TAB_MATURITIES, STR_BANKING_TAB_MATURITIES_TOOLTIP), SetFill(1, 0), SetResize(1, 0),
		NWidget(WWT_TEXTBTN, COLOUR_GREY, WID_BK_TAB_COLLATERAL), SetStringTip(STR_BANKING_TAB_COLLATERAL, STR_BANKING_TAB_COLLATERAL_TOOLTIP), SetFill(1, 0), SetResize(1, 0),
		NWidget(NWID_SELECTION, INVALID_COLOUR, WID_BK_SEL_DISTRESS_TAB),
			NWidget(WWT_TEXTBTN, COLOUR_RED, WID_BK_TAB_DISTRESS), SetStringTip(STR_BANKING_TAB_DISTRESS, STR_BANKING_TAB_DISTRESS_TOOLTIP), SetFill(1, 0), SetResize(1, 0),
		EndContainer(),
		NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_BK_BALANCE_SHEET), SetStringTip(STR_BANKING_BALANCE_SHEET, STR_BANKING_BALANCE_SHEET_TOOLTIP),
	EndContainer(),
	NWidget(NWID_SELECTION, INVALID_COLOUR, WID_BK_SEL_TAB),
		/* The credit rating. */
		NWidget(WWT_PANEL, COLOUR_GREY),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_BK_RATING), SetPadding(WidgetDimensions::unscaled.sparse), SetFill(1, 1), SetResize(1, 0), SetToolTip(STR_BANKING_RATING_TOOLTIP),
		EndContainer(),
		/* The banks: a column of labels, a column of figures and two buttons per bank. */
		NWidget(WWT_PANEL, COLOUR_GREY),
			NWidget(NWID_VERTICAL), SetPadding(WidgetDimensions::unscaled.sparse), SetPIP(0, WidgetDimensions::unscaled.vsep_wide, 0),
				NWidget(NWID_HORIZONTAL), SetPIP(0, WidgetDimensions::unscaled.hsep_wide * 2, 0),
					NWidget(WWT_EMPTY, INVALID_COLOUR, WID_BK_BANK_LABELS), SetFill(1, 1), SetResize(1, 0), SetToolTip(STR_BANKING_BANKS_TOOLTIP),
					NWidget(NWID_VERTICAL), SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0),
						NWidget(WWT_EMPTY, INVALID_COLOUR, WID_BK_BANK_CROWN), SetFill(1, 1), SetToolTip(STR_BANKING_BANKS_TOOLTIP),
						NWidget(NWID_SELECTION, INVALID_COLOUR, WID_BK_SEL_ACTIONS_CROWN),
							NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
								NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_BK_DRAW_CROWN), SetStringTip(STR_BANKING_DRAW), SetFill(1, 0),
								NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_BK_REPAY_CROWN), SetStringTip(STR_BANKING_REPAY), SetFill(1, 0),
							EndContainer(),
						EndContainer(),
					EndContainer(),
					NWidget(NWID_VERTICAL), SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0),
						NWidget(WWT_EMPTY, INVALID_COLOUR, WID_BK_BANK_UNION), SetFill(1, 1), SetToolTip(STR_BANKING_BANKS_TOOLTIP),
						NWidget(NWID_SELECTION, INVALID_COLOUR, WID_BK_SEL_ACTIONS_UNION),
							NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
								NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_BK_DRAW_UNION), SetStringTip(STR_BANKING_DRAW), SetFill(1, 0),
								NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_BK_REPAY_UNION), SetStringTip(STR_BANKING_REPAY), SetFill(1, 0),
							EndContainer(),
						EndContainer(),
					EndContainer(),
					NWidget(NWID_VERTICAL), SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0),
						NWidget(WWT_EMPTY, INVALID_COLOUR, WID_BK_BANK_MERIDIAN), SetFill(1, 1), SetToolTip(STR_BANKING_BANKS_TOOLTIP),
						NWidget(NWID_SELECTION, INVALID_COLOUR, WID_BK_SEL_ACTIONS_MERIDIAN),
							NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
								NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_BK_DRAW_MERIDIAN), SetStringTip(STR_BANKING_DRAW), SetFill(1, 0),
								NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_BK_REPAY_MERIDIAN), SetStringTip(STR_BANKING_REPAY), SetFill(1, 0),
							EndContainer(),
						EndContainer(),
					EndContainer(),
				EndContainer(),
				NWidget(WWT_EMPTY, INVALID_COLOUR, WID_BK_BANK_NOTES), SetFill(1, 0), SetResize(1, 0),
			EndContainer(),
		EndContainer(),
		/* The bonds: the terms on offer, the orders, the bonds outstanding. */
		NWidget(WWT_PANEL, COLOUR_GREY),
			NWidget(NWID_VERTICAL), SetPadding(WidgetDimensions::unscaled.sparse), SetPIP(0, WidgetDimensions::unscaled.vsep_wide, 0),
				NWidget(WWT_EMPTY, INVALID_COLOUR, WID_BK_BOND_OFFERS), SetFill(1, 0), SetResize(1, 0), SetToolTip(STR_BANKING_BOND_OFFERS_TOOLTIP),
				NWidget(WWT_EMPTY, INVALID_COLOUR, WID_BK_BONDS), SetFill(1, 1), SetResize(1, 0), SetToolTip(STR_BANKING_BONDS_TOOLTIP),
				NWidget(NWID_SELECTION, INVALID_COLOUR, WID_BK_SEL_BOND_ACTIONS),
					NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
						NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_BK_ISSUE_SHORT), SetFill(1, 0), SetResize(1, 0),
						NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_BK_ISSUE_MEDIUM), SetFill(1, 0), SetResize(1, 0),
						NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_BK_ISSUE_LONG), SetFill(1, 0), SetResize(1, 0),
						NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_BK_REDEEM), SetStringTip(STR_BANKING_REDEEM), SetFill(1, 0), SetResize(1, 0),
					EndContainer(),
				EndContainer(),
			EndContainer(),
		EndContainer(),
		/* The maturity ladder. */
		NWidget(WWT_PANEL, COLOUR_GREY),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_BK_LADDER), SetPadding(WidgetDimensions::unscaled.sparse), SetFill(1, 1), SetResize(1, 0), SetToolTip(STR_BANKING_LADDER_TOOLTIP),
		EndContainer(),
		/* The holdings and the pledges. */
		NWidget(WWT_PANEL, COLOUR_GREY),
			NWidget(NWID_VERTICAL), SetPadding(WidgetDimensions::unscaled.sparse), SetPIP(0, WidgetDimensions::unscaled.vsep_wide, 0),
				NWidget(WWT_EMPTY, INVALID_COLOUR, WID_BK_COLLATERAL), SetFill(1, 0), SetResize(1, 0), SetToolTip(STR_BANKING_COLLATERAL_TOOLTIP),
				NWidget(WWT_EMPTY, INVALID_COLOUR, WID_BK_LIENS), SetFill(1, 1), SetResize(1, 0), SetToolTip(STR_BANKING_LIENS_TOOLTIP),
				NWidget(NWID_SELECTION, INVALID_COLOUR, WID_BK_SEL_COLLATERAL_ACTIONS),
					NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
						NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_BK_PLEDGE), SetStringTip(STR_BANKING_PLEDGE), SetFill(1, 0), SetResize(1, 0),
						NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_BK_RELEASE), SetStringTip(STR_BANKING_RELEASE), SetFill(1, 0), SetResize(1, 0),
					EndContainer(),
				EndContainer(),
			EndContainer(),
		EndContainer(),
		/* The insolvency ladder. */
		NWidget(WWT_PANEL, COLOUR_GREY),
			NWidget(NWID_VERTICAL), SetPadding(WidgetDimensions::unscaled.sparse), SetPIP(0, WidgetDimensions::unscaled.vsep_wide, 0),
				NWidget(WWT_EMPTY, INVALID_COLOUR, WID_BK_DISTRESS), SetFill(1, 1), SetResize(1, 0),
				NWidget(NWID_SELECTION, INVALID_COLOUR, WID_BK_SEL_DISTRESS_ACTIONS),
					NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
						NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_BK_FILE), SetStringTip(STR_BANKING_FILE), SetFill(1, 0), SetResize(1, 0),
						NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_BK_REPAY_RESTRUCTURED), SetStringTip(STR_BANKING_REPAY_RESTRUCTURED), SetFill(1, 0), SetResize(1, 0),
					EndContainer(),
				EndContainer(),
			EndContainer(),
		EndContainer(),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PANEL, COLOUR_GREY), SetFill(1, 1), SetResize(1, 0),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_BK_STATUS), SetFill(1, 0), SetResize(1, 0), SetPadding(WidgetDimensions::unscaled.framerect),
		EndContainer(),
		NWidget(WWT_RESIZEBOX, COLOUR_GREY),
	EndContainer(),
};

/** The description of the banking window. */
static WindowDesc _banking_desc(
	WDP_AUTO, "corporate_banking", 0, 0,
	WC_BANKING, WC_NONE,
	{},
	_nested_banking_widgets
);

/**
 * Open the banking window of a company, or bring it to the front.
 * @param company The company.
 */
void ShowBankingWindow(CompanyID company)
{
	if (!Company::IsValidID(company)) return;
	AllocateWindowDescFront<BankingWindow>(_banking_desc, company);
}
