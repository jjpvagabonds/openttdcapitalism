/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file auction_gui.cpp The auctions window: the open auction lots with what a bidder may know (what is
 * sold and why, the reserve, the value, the close, how many bid and the viewer's own bid — sealed bids stay
 * sealed), the companies the court offers whole with their price and what a buyer takes over, and the
 * results of the auctions the viewer took part in. From GetAuctions(), GetCompaniesForSale(),
 * GetCompanySaleTerms() and GetAuctionResults(); every figure here is public.
 */

#include "../stdafx.h"
#include "bank_func.h"
#include "banking_gui.h"
#include "corporate_gui.h"
#include "deal_gui.h"
#include "insolvency_func.h"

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

/** Width the auctions window's paragraphs are laid out for, in pixels at 1x zoom. */
static constexpr int AUCTIONS_TEXT_WIDTH = 560;
/** No invalidation waiting to be applied. */
static constexpr int AUCTIONS_NOTHING_PENDING = -1;
/** Rows each list has room for at least, so the window does not jump when a lot opens. */
static constexpr size_t AUCTIONS_MIN_ROWS = 2;

/**
 * Describe what an auction sells.
 * @param asset The lot.
 * @return E.g. "1,000 shares of Bart Transport".
 */
static std::string GetLotText(const AssetRef &asset)
{
	return GetString(STR_BANKING_COLLATERAL_SHARES_OF, asset.quantity, GetCorporateCompanyName(asset.issuer));
}

/** Auctions and companies for sale; window number 0. */
struct AuctionsWindow : Window {
	CompanyID viewer = CompanyID::Invalid(); ///< The local company the data was queried for.
	std::vector<AuctionInfo> lots{}; ///< The open auctions.
	std::vector<CompanyForSale> sales{}; ///< The companies for sale.
	CorporateTable lot_table{}; ///< The table of #lots.
	CorporateTable sale_table{}; ///< The table of #sales.
	CorporatePanel lot_details{}; ///< What a bidder may know of the selected lot.
	CorporatePanel sale_details{}; ///< What a buyer of the selected company pays and takes over.
	CorporatePanel results{}; ///< Past auctions the viewer took part in.
	uint32_t selected_lot = 0; ///< The selected auction; zero for none.
	CompanyID selected_sale = CompanyID::Invalid(); ///< The selected company for sale.
	std::string bid_refusal{}; ///< Why the viewer may not bid for the selected lot now.
	std::string withdraw_refusal{}; ///< Why it may not withdraw a bid for it.
	std::string buy_refusal{}; ///< Why it may not buy the selected company.
	int pending = AUCTIONS_NOTHING_PENDING; ///< The most thorough invalidation not yet applied (#CorporateInvalidation).
	std::map<WidgetID, Dimension> laid_out{}; ///< The size each content widget asked for at the last layout.

	/**
	 * Create the window.
	 * @param desc The window description.
	 * @param number The window number, 0.
	 * @param select The auction to select first; zero for the first.
	 */
	AuctionsWindow(WindowDesc &desc, WindowNumber number, uint32_t select) : Window(desc)
	{
		this->selected_lot = select;
		this->Refresh();
		this->CreateNestedTree();
		this->SetupPlanes();
		this->FinishInitNested(number);
		this->UpdateButtons();
	}

	/**
	 * Select an auction from outside: a news item clicked.
	 * @param select The auction.
	 */
	void Select(uint32_t select)
	{
		this->selected_lot = select;
		this->InvalidateData();
	}

	/** Show the order buttons for a company, none for a spectator. */
	void SetupPlanes()
	{
		const int plane = Company::IsValidID(this->viewer) ? 0 : SZSP_NONE;
		this->GetWidget<NWidgetStacked>(WID_AU_SEL_LOT_ACTIONS)->SetDisplayedPlane(plane);
		this->GetWidget<NWidgetStacked>(WID_AU_SEL_SALE_ACTIONS)->SetDisplayedPlane(plane);
	}

	/**
	 * Find the selected auction.
	 * @return The auction, or nullptr.
	 */
	const AuctionInfo *GetSelectedLot() const
	{
		for (const AuctionInfo &info : this->lots) {
			if (info.id == this->selected_lot) return &info;
		}
		return nullptr;
	}

	/**
	 * Find the selected company for sale.
	 * @return The sale, or nullptr.
	 */
	const CompanyForSale *GetSelectedSale() const
	{
		for (const CompanyForSale &sale : this->sales) {
			if (sale.company == this->selected_sale) return &sale;
		}
		return nullptr;
	}

	/** Query everything the window shows. */
	void Refresh()
	{
		this->viewer = _local_company;
		this->lots = GetAuctions(this->viewer);
		this->sales = GetCompaniesForSale(this->viewer);
		if (this->GetSelectedLot() == nullptr) this->selected_lot = this->lots.empty() ? 0 : this->lots.front().id;
		if (this->GetSelectedSale() == nullptr) this->selected_sale = this->sales.empty() ? CompanyID::Invalid() : this->sales.front().company;
		this->BuildLots();
		this->BuildSales();
		this->BuildResults();
	}

	/** Build the table of lots and the selected lot's details. */
	void BuildLots()
	{
		this->lot_table = {};
		/* A spectator bids nothing: no column of its bids. */
		const bool bidder = Company::IsValidID(this->viewer);
		this->lot_table.headers = {GetString(STR_AUCTIONS_COLUMN_LOT), GetString(STR_AUCTIONS_COLUMN_SELLER), GetString(STR_AUCTIONS_COLUMN_RESERVE), GetString(STR_AUCTIONS_COLUMN_VALUE),
				GetString(STR_AUCTIONS_COLUMN_CLOSES), GetString(STR_AUCTIONS_COLUMN_BIDS)};
		if (bidder) this->lot_table.headers.push_back(GetString(STR_AUCTIONS_COLUMN_YOUR_BID));
		for (const AuctionInfo &info : this->lots) {
			std::vector<CorporateCell> row{
				{GetString(STR_AUCTIONS_LOT, GetLotText(info.asset), GetCorporatePercentString(info.stake)), TC_GOLD},
				{GetCorporateCompanyName(info.seller)},
				{GetCorporateMoneyString(info.reserve)},
				{GetCorporateMoneyString(info.value_now)},
				{GetCorporateDateString(info.closes)},
				{GetString(STR_JUST_INT, static_cast<uint>(info.bids))},
			};
			if (bidder) row.push_back({info.own_bid > 0 ? GetCorporateMoneyString(info.own_bid) : GetCorporateNotApplicableString(), info.own_bid > 0 ? TC_GREEN : TC_WHITE});
			this->lot_table.AddRow(std::move(row));
		}
		this->lot_details.blocks.clear();
		this->bid_refusal.clear();
		this->withdraw_refusal.clear();
		const AuctionInfo *lot = this->GetSelectedLot();
		if (lot == nullptr) {
			this->lot_details.AddText(GetString(IsBankingEnabled() ? STR_AUCTIONS_NO_LOTS : STR_AUCTIONS_BANKING_OFF));
			this->bid_refusal = this->withdraw_refusal = GetString(STR_AUCTIONS_SELECT_LOT);
			return;
		}
		const StringID why = lot->reason == AuctionReason::Liquidation ? STR_AUCTIONS_WHY_LIQUIDATION : STR_AUCTIONS_WHY_SEIZURE;
		this->lot_details.AddText(GetString(why, GetLotText(lot->asset), GetCorporatePercentString(lot->stake), GetCorporateCompanyName(lot->seller), GetCreditorName(lot->creditor, {})));
		this->lot_details.AddText(GetString(STR_AUCTIONS_RULES, lot->reserve, static_cast<uint>(lot->bids), GetCorporateDateString(lot->closes)));
		if (Company::IsValidID(this->viewer)) {
			this->lot_details.AddText(lot->own_bid > 0 ? GetString(STR_AUCTIONS_YOUR_BID, lot->own_bid) : GetString(STR_AUCTIONS_NO_BID), lot->own_bid > 0 ? TC_GREEN : TC_BLACK);
			if (lot->bid_refusal != DebtRefusal::None && lot->bid_refusal != DebtRefusal::NotEnoughCash) {
				this->bid_refusal = GetDebtRefusalReason(lot->bid_refusal);
				this->lot_details.AddText(GetString(STR_AUCTIONS_CANNOT_BID, this->bid_refusal), TC_ORANGE);
			}
			const DebtRefusal withdraw = QuoteCollateralAction(this->viewer, CollateralAction::WithdrawBid, lot->id, Lender::End, {}, 0, StockQueryBasis::LastValuation);
			if (withdraw != DebtRefusal::None) this->withdraw_refusal = GetDebtRefusalReason(withdraw);
		}
	}

	/** Build the table of companies for sale and the selected one's details. */
	void BuildSales()
	{
		this->sale_table = {};
		this->sale_table.headers = {GetString(STR_AUCTIONS_COLUMN_COMPANY), GetString(STR_AUCTIONS_COLUMN_PRICE), GetString(STR_AUCTIONS_COLUMN_UNTIL), GetString(STR_AUCTIONS_COLUMN_OFFERED)};
		for (const CompanyForSale &sale : this->sales) {
			this->sale_table.AddRow({
				{GetCorporateCompanyName(sale.company), TC_GOLD},
				{GetCorporateMoneyString(sale.price)},
				{GetCorporateDateString(sale.until)},
				{GetString(sale.asked ? STR_AUCTIONS_OFFERED_YOU : STR_AUCTIONS_OFFERED_IN_TURN), sale.asked ? TC_GREEN : TC_WHITE},
			});
		}
		this->sale_details.blocks.clear();
		this->buy_refusal.clear();
		const CompanyForSale *sale = this->GetSelectedSale();
		if (sale == nullptr) {
			this->sale_details.AddText(GetString(STR_AUCTIONS_NO_SALES));
			this->buy_refusal = GetString(STR_AUCTIONS_SELECT_SALE);
			return;
		}
		const CompanySaleTerms terms = GetCompanySaleTerms(sale->company);
		CorporateFigures figures;
		auto add = [&figures](StringID label, std::string value, TextColour colour = TC_WHITE) { figures.push_back({GetString(label), std::move(value), colour}); };
		add(STR_AUCTION_SALE_VEHICLES, GetString(STR_AUCTION_SALE_VEHICLES_VALUE, terms.vehicles, terms.value.vehicles));
		add(STR_AUCTION_SALE_HOLDINGS, GetCorporateMoneyString(terms.value.holdings));
		add(STR_AUCTION_SALE_RECEIVABLES, GetCorporateMoneyString(terms.value.receivables));
		add(STR_AUCTION_SALE_EARNINGS, GetString(STR_AUCTION_SALE_EARNINGS_VALUE, terms.value.annual_earnings, terms.value.earnings_value));
		add(STR_AUCTION_SALE_WORTH, GetString(STR_AUCTION_SALE_WORTH_VALUE, terms.value.GetTotal(), terms.price_now));
		add(STR_AUCTION_SALE_STAYS, GetString(STR_AUCTION_SALE_STAYS_VALUE, terms.cash, terms.debts));
		add(STR_AUCTION_SALE_GRADE, GetCorporateGradeString(terms.grade), GetCorporateGradeColour(terms.grade));
		this->sale_details.AddText(GetString(STR_AUCTIONS_SALE_INTRO, sale->company, sale->price, GetCorporateDateString(sale->until)));
		this->sale_details.AddFigures(std::move(figures));
		if (sale->refusal != INVALID_STRING_ID) {
			/* The liquidator offers the company to the rivals in turn (upstream's sale): say so in a sentence. */
			this->buy_refusal = sale->refusal == STR_ERROR_INSOLVENCY_NOT_ASKED ? GetString(STR_AUCTIONS_NOT_OFFERED_YET) : GetString(sale->refusal);
			if (Company::IsValidID(this->viewer)) this->sale_details.AddText(GetString(STR_AUCTIONS_CANNOT_BUY, this->buy_refusal), TC_ORANGE);
		}
	}

	/** Build the results of the auctions the viewer took part in, newest first. */
	void BuildResults()
	{
		this->results.blocks.clear();
		if (!Company::IsValidID(this->viewer)) return;
		const std::vector<AuctionResult> list = GetAuctionResults(this->viewer);
		if (list.empty()) {
			this->results.AddText(GetString(STR_AUCTIONS_NO_RESULTS), TC_BLACK, FS_SMALL);
			return;
		}
		CorporateTable table;
		table.headers = {GetString(STR_AUCTIONS_COLUMN_CLOSED), GetString(STR_AUCTIONS_COLUMN_LOT), GetString(STR_AUCTIONS_COLUMN_BUYER), GetString(STR_AUCTIONS_COLUMN_PRICE), GetString(STR_AUCTIONS_COLUMN_YOUR_BID)};
		for (auto it = list.rbegin(); it != list.rend(); ++it) {
			const AuctionResult &r = *it;
			Money own = 0;
			for (const AuctionBid &bid : r.bids) {
				if (bid.bidder == this->viewer) own = bid.amount;
			}
			std::string buyer;
			if (r.cancelled) {
				buyer = GetString(STR_AUCTIONS_RESULT_CANCELLED);
			} else if (r.winner == CompanyID::Invalid()) {
				buyer = GetString(STR_AUCTIONS_RESULT_PUBLIC);
			} else {
				buyer = GetCorporateCompanyName(r.winner);
			}
			table.AddRow({
				{GetCorporateDateString(r.closed), TC_GOLD},
				{GetLotText(r.asset)},
				{buyer, r.winner == this->viewer ? TC_GREEN : TC_WHITE},
				{r.cancelled ? GetCorporateNotApplicableString() : GetCorporateMoneyString(r.price)},
				{own > 0 ? GetCorporateMoneyString(own) : (r.seller == this->viewer ? GetString(STR_AUCTIONS_RESULT_YOU_SOLD) : GetCorporateNotApplicableString())},
			});
		}
		this->results.AddText(GetString(STR_AUCTIONS_RESULTS), TC_BLACK);
		this->results.AddTable(std::move(table));
	}

	/** Enable the orders that are possible now. */
	void UpdateButtons()
	{
		this->SetWidgetDisabledState(WID_AU_BID, !this->bid_refusal.empty());
		this->SetWidgetDisabledState(WID_AU_WITHDRAW_BID, !this->withdraw_refusal.empty());
		this->SetWidgetDisabledState(WID_AU_BUY, !this->buy_refusal.empty());
	}

	/**
	 * Get the size of a list: room for at least a few rows, so the window does not jump.
	 * @param table The table.
	 * @return The size.
	 */
	static Dimension GetListSize(const CorporateTable &table)
	{
		CorporateTable sample = table;
		while (sample.rows.size() < AUCTIONS_MIN_ROWS) sample.AddRow({});
		return GetCorporateTableSize(sample);
	}

	/**
	 * Get the size a content widget needs for the data shown.
	 * @param widget The widget.
	 * @return The size; zero for widgets without content of their own.
	 */
	Dimension GetContentSize(WidgetID widget) const
	{
		const int width = ScaleGUITrad(AUCTIONS_TEXT_WIDTH);
		switch (widget) {
			case WID_AU_LOTS: return GetListSize(this->lot_table);
			case WID_AU_LOT_DETAILS: return GetCorporatePanelSize(this->lot_details, width);
			case WID_AU_SALES: return GetListSize(this->sale_table);
			case WID_AU_SALE_DETAILS: return GetCorporatePanelSize(this->sale_details, width);
			case WID_AU_RESULTS: return GetCorporatePanelSize(this->results, width);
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

	/**
	 * Get the row of a table that is selected.
	 * @param lots True for the lots, false for the companies for sale.
	 * @return The row, or -1.
	 */
	int GetSelectedRow(bool lots) const
	{
		if (lots) {
			for (size_t i = 0; i < this->lots.size(); i++) {
				if (this->lots[i].id == this->selected_lot) return static_cast<int>(i);
			}
			return -1;
		}
		for (size_t i = 0; i < this->sales.size(); i++) {
			if (this->sales[i].company == this->selected_sale) return static_cast<int>(i);
		}
		return -1;
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		switch (widget) {
			case WID_AU_LOTS:
				DrawCorporateTable(r, this->lot_table, this->lots.size() > 1 ? this->GetSelectedRow(true) : -1);
				if (this->lots.empty()) DrawString(r.left, r.right, r.top + GetCorporateFigureLineHeight() + WidgetDimensions::scaled.vsep_normal, STR_AUCTIONS_NONE_OPEN, TC_BLACK);
				break;
			case WID_AU_LOT_DETAILS: DrawCorporatePanel(r, this->lot_details); break;
			case WID_AU_SALES:
				DrawCorporateTable(r, this->sale_table, this->sales.size() > 1 ? this->GetSelectedRow(false) : -1);
				if (this->sales.empty()) DrawString(r.left, r.right, r.top + GetCorporateFigureLineHeight() + WidgetDimensions::scaled.vsep_normal, STR_AUCTIONS_NONE_FOR_SALE, TC_BLACK);
				break;
			case WID_AU_SALE_DETAILS: DrawCorporatePanel(r, this->sale_details); break;
			case WID_AU_RESULTS: DrawCorporatePanel(r, this->results); break;
		}
	}

	/**
	 * Show a button's tooltip: what it does and, when it is disabled, why.
	 * @param description What the button does.
	 * @param refusal Why it is not possible now; empty when it is.
	 * @param close_cond When to close the tooltip.
	 */
	void ShowOrderTooltip(StringID description, const std::string &refusal, TooltipCloseCondition close_cond)
	{
		if (refusal.empty()) {
			GuiShowTooltips(this, GetEncodedString(STR_BANKING_TOOLTIP, GetString(description)), close_cond);
		} else {
			GuiShowTooltips(this, GetEncodedString(STR_BANKING_TOOLTIP_REFUSED, GetString(description), refusal), close_cond);
		}
	}

	bool OnTooltip([[maybe_unused]] Point pt, WidgetID widget, TooltipCloseCondition close_cond) override
	{
		switch (widget) {
			case WID_AU_BID: this->ShowOrderTooltip(STR_AUCTIONS_BID_TOOLTIP, this->bid_refusal, close_cond); return true;
			case WID_AU_WITHDRAW_BID: this->ShowOrderTooltip(STR_AUCTIONS_WITHDRAW_TOOLTIP, this->withdraw_refusal, close_cond); return true;
			case WID_AU_BUY: this->ShowOrderTooltip(STR_AUCTIONS_BUY_TOOLTIP, this->buy_refusal, close_cond); return true;
			default: return false;
		}
	}

	void OnClick(Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		switch (widget) {
			case WID_AU_LOTS: {
				const int row = GetCorporateTableRowAt(this->GetWidget<NWidgetBase>(widget)->GetCurrentRect(), this->lot_table, pt.y);
				if (row < 0) return;
				this->selected_lot = this->lots[row].id;
				this->InvalidateData();
				return;
			}
			case WID_AU_SALES: {
				const int row = GetCorporateTableRowAt(this->GetWidget<NWidgetBase>(widget)->GetCurrentRect(), this->sale_table, pt.y);
				if (row < 0) return;
				this->selected_sale = this->sales[row].company;
				this->InvalidateData();
				return;
			}
			default:
				break;
		}
		if (this->IsWidgetDisabled(widget)) return;
		switch (widget) {
			case WID_AU_BID: ShowAuctionBidWindow(this, CollateralAction::Bid, this->selected_lot); break;
			case WID_AU_WITHDRAW_BID: ShowAuctionBidWindow(this, CollateralAction::WithdrawBid, this->selected_lot); break;
			case WID_AU_BUY: ShowBuyCompanyOrderWindow(this, this->selected_sale); break;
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

	void OnPaint() override
	{
		/* The local company changed, or the systems told of changes: query once. */
		if (this->viewer != _local_company || this->pending != AUCTIONS_NOTHING_PENDING) {
			const bool viewer_changed = this->viewer != _local_company;
			this->pending = AUCTIONS_NOTHING_PENDING;
			this->Refresh();
			if (viewer_changed || this->NeedsLayout()) {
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
	 * Some data on this window has become invalid: an auction opened, a bid changed, a company was sold, a day passed.
	 * @param data What changed (#CorporateInvalidation).
	 * @param gui_scope Whether the call is done from GUI scope.
	 */
	void OnInvalidateData(int data = 0, bool gui_scope = true) override
	{
		if (!gui_scope) return;
		this->pending = this->pending == AUCTIONS_NOTHING_PENDING ? data : std::min(this->pending, data);
		this->SetDirty();
	}
};

/** The widgets of the auctions window. */
static constexpr std::initializer_list<NWidgetPart> _nested_auctions_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, COLOUR_GREY),
		NWidget(WWT_CAPTION, COLOUR_GREY), SetStringTip(STR_AUCTIONS_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_SHADEBOX, COLOUR_GREY),
		NWidget(WWT_STICKYBOX, COLOUR_GREY),
	EndContainer(),
	NWidget(WWT_PANEL, COLOUR_GREY),
		NWidget(NWID_VERTICAL), SetPadding(WidgetDimensions::unscaled.sparse), SetPIP(0, WidgetDimensions::unscaled.vsep_wide, 0),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_AU_LOTS), SetFill(1, 0), SetToolTip(STR_AUCTIONS_LOTS_TOOLTIP),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_AU_LOT_DETAILS), SetFill(1, 0),
		EndContainer(),
	EndContainer(),
	NWidget(NWID_SELECTION, INVALID_COLOUR, WID_AU_SEL_LOT_ACTIONS),
		NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
			NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_AU_BID), SetStringTip(STR_AUCTIONS_BID), SetFill(1, 0),
			NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_AU_WITHDRAW_BID), SetStringTip(STR_AUCTIONS_WITHDRAW), SetFill(1, 0),
		EndContainer(),
	EndContainer(),
	NWidget(WWT_PANEL, COLOUR_GREY),
		NWidget(NWID_VERTICAL), SetPadding(WidgetDimensions::unscaled.sparse), SetPIP(0, WidgetDimensions::unscaled.vsep_wide, 0),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_AU_SALES), SetFill(1, 0), SetToolTip(STR_AUCTIONS_SALES_TOOLTIP),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_AU_SALE_DETAILS), SetFill(1, 0),
		EndContainer(),
	EndContainer(),
	NWidget(NWID_SELECTION, INVALID_COLOUR, WID_AU_SEL_SALE_ACTIONS),
		NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_AU_BUY), SetStringTip(STR_AUCTIONS_BUY), SetFill(1, 0),
	EndContainer(),
	NWidget(WWT_PANEL, COLOUR_GREY),
		NWidget(WWT_EMPTY, INVALID_COLOUR, WID_AU_RESULTS), SetFill(1, 0), SetPadding(WidgetDimensions::unscaled.sparse), SetToolTip(STR_AUCTIONS_RESULTS_TOOLTIP),
	EndContainer(),
};

/** The description of the auctions window. */
static WindowDesc _auctions_desc(
	WDP_AUTO, "corporate_auctions", 0, 0,
	WC_AUCTIONS, WC_NONE,
	{},
	_nested_auctions_widgets
);

/**
 * Open the auctions window, or bring it to the front.
 * @param select An auction to select; zero for the first.
 */
void ShowAuctionsWindow(uint32_t select)
{
	AuctionsWindow *w = AllocateWindowDescFront<AuctionsWindow>(_auctions_desc, 0, select);
	if (w == nullptr && select != 0) {
		AuctionsWindow *open = dynamic_cast<AuctionsWindow *>(FindWindowById(WC_AUCTIONS, 0));
		if (open != nullptr) open->Select(select);
	}
}
