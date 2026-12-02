/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file company_shares_gui.cpp The shares window of one company: its quote and key figures, a price
 * chart, who holds its shares, how the market feels about it and why, and the orders the viewer may
 * place (capital actions for one's own company; buying, selling and merging for another).
 *
 * Everything shown is queried once per invalidation and kept; painting only draws. Whether an order
 * is possible, and why not, comes from the stock exchange's ranges and quotes (stock_func.h), priced
 * on the company's last valuation (StockQueryBasis::LastValuation), so the daily refresh walks no
 * vehicles: a button is disabled when the exchange refuses every amount, and its tooltip says why.
 */

#include "../stdafx.h"
#include "bank_func.h"
#include "corporate_gui.h"
#include "corporate_gui_common.h"
#include "stock_func.h"

#include "../company_base.h"
#include "../company_func.h"
#include "../core/geometry_func.hpp"
#include "../gfx_func.h"
#include "../strings_func.h"
#include "../window_func.h"
#include "../window_gui.h"

#include "../widgets/stock_widget.h"

#include "../table/strings.h"

#include "../safeguards.h"

/** Number of orders an order button stands for, from #WID_CS_IPO to #WID_CS_MERGE. */
static constexpr size_t SHARES_ORDER_COUNT = to_underlying(StockOrder::End);
static_assert(WID_CS_MERGE - WID_CS_IPO + 1 == SHARES_ORDER_COUNT);

/** Planes of #WID_CS_SEL_ACTIONS. */
enum CompanySharesActionPlane : int {
	CSAP_OWN, ///< Capital actions on one's own company.
	CSAP_OTHER, ///< Trades in another company.
};

/** One shareholder, as the window lists it. */
struct ShareholderRow {
	std::string name{}; ///< Who holds the shares.
	std::optional<Colours> colour{}; ///< The holder's company colour; none for the public.
	ShareCount shares{0}; ///< Shares held.
	BasisPoints stake{0}; ///< Share of the total.
	StakeLevel level = StakeLevel::None; ///< Threshold level of a company's stake.
	bool viewer = false; ///< Whether this is the viewer's company.
};

/** Lines of text the sentiment panel has room for. */
static constexpr uint SENTIMENT_TEXT_LINES = 4;

/** The shares window of one company; the window number is the company. */
struct CompanySharesWindow : Window {
	StockHistoryPeriod period = StockHistoryPeriod::Daily; ///< Which price history the chart shows.
	CompanyID viewer = CompanyID::Invalid(); ///< The local company the data was queried for.

	StockQuoteInfo quote{}; ///< The company's market data.
	std::vector<SharePrice> closes{}; ///< The price history the chart shows.
	CorporateFigures figures{}; ///< The key figures.
	std::vector<ShareholderRow> holders{}; ///< Who holds the shares, founder and public first.
	ShareCount total_shares{0}; ///< Shares outstanding.
	std::array<StockRefusal, SHARES_ORDER_COUNT> refusals{}; ///< Why each order is not possible now; StockRefusal::None when it is.
	std::string status{}; ///< What the viewer's position means.
	std::string sentiment{}; ///< How the market feels about the company and why.
	size_t laid_out_holders = 0; ///< Number of shareholders the window was laid out for.

	/**
	 * Create the window.
	 * @param desc The window description.
	 * @param company The company.
	 */
	CompanySharesWindow(WindowDesc &desc, WindowNumber company) : Window(desc)
	{
		this->window_number = company;
		this->Refresh();
		this->CreateNestedTree();
		this->SetupActionPlane();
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
	 * Check whether the viewer owns the company.
	 * @return True for the local company's own shares window.
	 */
	bool IsOwnCompany() const
	{
		return this->viewer == this->GetCompany();
	}

	/** Show the action buttons that fit the viewer: capital actions, trades, or none for spectators. */
	void SetupActionPlane()
	{
		int plane = SZSP_NONE;
		if (Company::IsValidID(this->viewer)) plane = this->IsOwnCompany() ? CSAP_OWN : CSAP_OTHER;
		this->GetWidget<NWidgetStacked>(WID_CS_SEL_ACTIONS)->SetDisplayedPlane(plane);
	}

	/** Query everything the window shows. Capital action ranges and the merger quote walk the vehicles, so this runs on invalidation only. */
	void Refresh()
	{
		const CompanyID company = this->GetCompany();
		this->viewer = _local_company;
		this->quote = GetStockQuote(company);
		const std::span<const SharePrice> history = GetStockPriceHistory(company, this->period);
		this->closes.assign(history.begin(), history.end());
		this->BuildFigures();
		this->BuildHolders();
		this->BuildRefusals();
		this->BuildStatus();
		this->sentiment = GetSentimentText(company);
	}

	/**
	 * Get the dividend record as the key figures show it: its length and payout, and what it adds
	 * to the multiple.
	 * @return The text.
	 */
	std::string GetDividendRecordText() const
	{
		const DividendRecord &record = this->quote.dividend_record;
		if (record.streak == 0) return GetString(STR_COMPANY_SHARES_DIVIDEND_RECORD_NONE);
		return GetString(STR_COMPANY_SHARES_DIVIDEND_RECORD_STREAK, record.streak, GetCorporatePercentString(record.payout), GetCorporateChangeString(this->quote.dividend_record_bonus));
	}

	/** Build the key figures. */
	void BuildFigures()
	{
		const StockQuoteInfo &q = this->quote;
		const CompanyID company = this->GetCompany();
		CorporateFigures &f = this->figures;
		f.clear();
		auto add = [&f](StringID label, std::string value, TextColour colour = TC_WHITE) {
			f.push_back({GetString(label), std::move(value), colour});
		};
		const std::string na = GetCorporateNotApplicableString();

		add(q.listed ? STR_COMPANY_SHARES_PRICE : STR_COMPANY_SHARES_PRICE_PRIVATE, GetStockPriceString(q.price));
		if (q.listed) add(STR_COMPANY_SHARES_CHANGE, GetCorporateChangeString(q.day_change), q.day_change == 0 ? TC_WHITE : GetCorporateChangeColour(q.day_change));
		add(STR_COMPANY_SHARES_FAIR_VALUE, GetStockPriceString(q.fair_value));
		if (q.listed) {
			add(STR_COMPANY_SHARES_SENTIMENT, GetString(STR_COMPANY_SHARES_SENTIMENT_VALUE, GetSentimentLevelName(q.sentiment_level), GetCorporateChangeString(q.sentiment)),
					q.sentiment == 0 ? TC_WHITE : GetCorporateChangeColour(q.sentiment));
		}
		/* A private company has no market: its shares count at the fair value less the private discount on the earnings part. */
		add(q.listed ? STR_COMPANY_SHARES_MARKET_VALUE : STR_COMPANY_SHARES_PRIVATE_VALUE, GetCorporateMoneyString(q.market_cap));
		add(STR_COMPANY_SHARES_SHARES, GetCorporateSharesString(q.total_shares));
		add(STR_COMPANY_SHARES_BOOK_VALUE, GetCorporateMoneyString(q.book_value), q.book_value < 0 ? TC_RED : TC_WHITE);
		add(STR_COMPANY_SHARES_BOOK_VALUE_PER_SHARE, GetStockPriceString(q.book_value_per_share));
		add(STR_COMPANY_SHARES_EARNINGS, GetCorporateMoneyString(q.annual_earnings), q.annual_earnings < 0 ? TC_RED : TC_WHITE);
		add(STR_COMPANY_SHARES_EARNINGS_PER_SHARE, GetStockPriceString(q.earnings_per_share), q.earnings_per_share < 0 ? TC_RED : TC_WHITE);
		add(STR_COMPANY_SHARES_PRICE_EARNINGS, q.listed && q.price_earnings > 0 ? GetCorporateMultipleString(q.price_earnings) : na);
		add(STR_COMPANY_SHARES_EARNINGS_MULTIPLE, GetCorporateMultipleString(q.earnings_multiple));
		add(STR_COMPANY_SHARES_DIVIDEND, q.dividend_per_share > 0 ? GetString(STR_COMPANY_SHARES_DIVIDEND_VALUE, GetStockPriceString(q.dividend_per_share)) : GetString(STR_COMPANY_SHARES_NO_DIVIDEND));
		add(STR_COMPANY_SHARES_DIVIDEND_YIELD, q.dividend_per_share > 0 ? GetCorporatePercentString(q.dividend_yield) : na);
		add(STR_COMPANY_SHARES_DIVIDEND_RECORD, this->GetDividendRecordText());
		add(STR_COMPANY_SHARES_RETAINED, GetCorporateMoneyString(q.retained_earnings), q.retained_earnings < 0 ? TC_RED : TC_WHITE);
		add(STR_COMPANY_SHARES_FORTUNE, GetCorporateMoneyString(GetFounderFortune(company)));
	}

	/** Build the list of shareholders: the founder, the public, then every company that holds shares. */
	void BuildHolders()
	{
		const CompanyID company = this->GetCompany();
		const StockShareholders shareholders = GetStockShareholders(company);
		this->total_shares = shareholders.total;
		this->holders.clear();

		ShareholderRow &founder = this->holders.emplace_back();
		founder.name = GetString(STR_COMPANY_SHARES_HOLDER_FOUNDER, company);
		founder.colour = Company::Get(company)->colour;
		founder.shares = shareholders.founder;
		founder.stake = GetStockStakeShare(shareholders.founder, shareholders.total);

		if (shareholders.public_float > 0) {
			ShareholderRow &pub = this->holders.emplace_back();
			pub.name = GetString(STR_COMPANY_SHARES_HOLDER_PUBLIC);
			pub.shares = shareholders.public_float;
			pub.stake = GetStockStakeShare(shareholders.public_float, shareholders.total);
		}

		for (const Company *c : Company::Iterate()) {
			const ShareCount shares = shareholders.companies[c->index.base()];
			if (shares <= 0) continue;
			ShareholderRow &row = this->holders.emplace_back();
			row.name = GetString(STR_COMPANY_NAME, c->index);
			row.colour = c->colour;
			row.shares = shares;
			row.stake = GetStockStakeShare(shares, shareholders.total);
			row.level = GetStockStakeLevel(c->index, company);
			row.viewer = c->index == this->viewer;
		}
	}

	/** Find out which orders are possible now, and why not. */
	void BuildRefusals()
	{
		this->refusals.fill(StockRefusal::None);
		const CompanyID company = this->GetCompany();
		if (!Company::IsValidID(this->viewer)) return;

		if (this->IsOwnCompany()) {
			static constexpr std::array<StockCapitalAction, 5> ACTIONS{StockCapitalAction::Ipo, StockCapitalAction::Issue, StockCapitalAction::Buyback, StockCapitalAction::InjectFortune, StockCapitalAction::SetDividend};
			for (size_t i = 0; i < ACTIONS.size(); i++) {
				const StockRange range = GetStockCapitalActionRange(company, ACTIONS[i], StockQueryBasis::LastValuation);
				if (range.IsEmpty()) this->refusals[i] = range.refusal;
			}
			return;
		}

		const StockRange buy = GetStockTradeRange(this->viewer, StockTradeAction::Buy, company);
		if (buy.IsEmpty()) this->refusals[to_underlying(StockOrder::Buy)] = buy.refusal;
		const StockRange sell = GetStockTradeRange(this->viewer, StockTradeAction::Sell, company);
		if (sell.IsEmpty()) this->refusals[to_underlying(StockOrder::Sell)] = sell.refusal;
		/* A merger the viewer cannot pay for still opens the dialog, which shows what it would cost. */
		const StockRefusal merge = QuoteStockMerger(this->viewer, company, StockQueryBasis::LastValuation).refusal;
		if (merge != StockRefusal::NotEnoughCash) this->refusals[to_underlying(StockOrder::Merge)] = merge;
	}

	/** Build the line that says what the viewer's position means. */
	void BuildStatus()
	{
		const CompanyID company = this->GetCompany();
		const int64_t control = GetStockStakeThreshold(StakeLevel::Control).base() / BASIS_POINTS_PER_PERCENT;
		if (!Company::IsValidID(this->viewer)) {
			this->status = GetString(STR_COMPANY_SHARES_STATUS_SPECTATOR);
			return;
		}

		if (this->IsOwnCompany()) {
			if (!this->quote.listed) {
				const StockRefusal ipo = this->refusals[to_underlying(StockOrder::Ipo)];
				this->status = ipo == StockRefusal::None ? GetString(STR_COMPANY_SHARES_STATUS_MAY_LIST) : GetString(STR_COMPANY_SHARES_STATUS_CANNOT_LIST, GetStockRefusalReason(ipo));
				return;
			}
			for (const ShareholderRow &row : this->holders) {
				if (row.level == StakeLevel::Control) {
					this->status = GetString(STR_COMPANY_SHARES_STATUS_CONTROLLED, row.name, control);
					return;
				}
			}
			const BasisPoints founder = this->holders.front().stake;
			const bool safe = founder > GetStockStakeThreshold(StakeLevel::Control);
			this->status = GetString(safe ? STR_COMPANY_SHARES_STATUS_FOUNDER_SAFE : STR_COMPANY_SHARES_STATUS_FOUNDER_EXPOSED, GetCorporatePercentString(founder), control);
			return;
		}

		if (!this->quote.listed) {
			this->status = GetString(STR_COMPANY_SHARES_STATUS_PRIVATE, company);
			return;
		}
		const StockShareholders shareholders = GetStockShareholders(company);
		const BasisPoints stake = GetStockStakeShare(shareholders.companies[this->viewer.base()], shareholders.total);
		if (GetStockStakeLevel(this->viewer, company) == StakeLevel::Control) {
			this->status = GetString(STR_COMPANY_SHARES_STATUS_YOU_CONTROL, GetCorporatePercentString(stake), company);
		} else {
			this->status = GetString(STR_COMPANY_SHARES_STATUS_YOUR_STAKE, GetCorporatePercentString(stake), company, control);
		}
	}

	/** Enable the order buttons that are possible now and lower the chart period shown. */
	void UpdateButtons()
	{
		for (size_t i = 0; i < SHARES_ORDER_COUNT; i++) {
			this->SetWidgetDisabledState(WID_CS_IPO + static_cast<WidgetID>(i), this->refusals[i] != StockRefusal::None);
		}
		this->SetWidgetLoweredState(WID_CS_CHART_DAILY, this->period == StockHistoryPeriod::Daily);
		this->SetWidgetLoweredState(WID_CS_CHART_MONTHLY, this->period == StockHistoryPeriod::Monthly);
		this->SetWidgetDisabledState(WID_CS_BANKING, !IsBankingEnabled());
	}

	/**
	 * Get the height of a line of the shareholder panel.
	 * @return The height: a line of text or a company icon, with a little space.
	 */
	static int GetHolderLineHeight()
	{
		return std::max<int>(GetCharacterHeight(FS_NORMAL), GetCorporateIconSize().height) + WidgetDimensions::scaled.vsep_normal;
	}

	/**
	 * Get the height of the shareholder panel for a number of shareholders: the bar and one line each.
	 * @param count The number of shareholders.
	 * @return The height.
	 */
	static uint GetHoldersHeight(size_t count)
	{
		return (static_cast<uint>(count) + 1) * GetHolderLineHeight() + WidgetDimensions::scaled.vsep_wide;
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		if (widget == WID_CS_CAPTION) return GetString(STR_COMPANY_SHARES_CAPTION, this->GetCompany(), this->GetCompany());
		return this->Window::GetWidgetString(widget, stringid);
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		switch (widget) {
			case WID_CS_FIGURES:
				size = maxdim(size, GetCorporateFiguresSize(this->figures));
				break;

			case WID_CS_CHART:
				size = maxdim(size, GetStockPriceChartMinimalSize());
				break;

			case WID_CS_HOLDERS:
				this->laid_out_holders = this->holders.size();
				size.height = std::max(size.height, GetHoldersHeight(this->holders.size()));
				break;

			case WID_CS_STATUS:
				size.height = std::max<uint>(size.height, 2 * GetCharacterHeight(FS_NORMAL));
				break;

			case WID_CS_SENTIMENT:
				size.height = std::max<uint>(size.height, SENTIMENT_TEXT_LINES * GetCharacterHeight(FS_NORMAL));
				break;
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		switch (widget) {
			case WID_CS_FIGURES:
				DrawCorporateFigures(r, this->figures);
				break;

			case WID_CS_CHART:
				if (!this->quote.listed) {
					DrawStringMultiLine(r, STR_COMPANY_SHARES_CHART_NOT_LISTED, TC_BLACK, SA_CENTER);
					break;
				}
				DrawStockPriceChart(r, this->closes, this->period, this->quote.fair_value, Company::Get(this->GetCompany())->colour);
				break;

			case WID_CS_HOLDERS:
				this->DrawHolders(r);
				break;

			case WID_CS_STATUS:
				DrawStringMultiLine(r, this->status, TC_BLACK);
				break;

			case WID_CS_SENTIMENT:
				DrawStringMultiLine(r, this->sentiment, TC_BLACK);
				break;
		}
	}

	/**
	 * Draw the shareholders: a bar of their parts, then one line each with shares, stake and level.
	 * @param r The panel.
	 */
	void DrawHolders(const Rect &r) const
	{
		const int line = GetHolderLineHeight();
		const int text_offset = (line - GetCharacterHeight(FS_NORMAL)) / 2;
		std::vector<ShareholderSegment> segments;
		for (const ShareholderRow &row : this->holders) {
			segments.push_back({row.shares, row.colour.has_value() ? GetCorporateLineColour(*row.colour) : GetPublicShareholderColour()});
		}
		DrawShareholderBar(r.WithHeight(GetCharacterHeight(FS_NORMAL)), segments, this->total_shares);

		const bool rtl = _current_text_dir == TD_RTL;
		const uint icon = GetCorporateIconSize().width + WidgetDimensions::scaled.hsep_normal;
		int level_width = 0;
		for (StakeLevel level : {StakeLevel::Disclosure, StakeLevel::Insider, StakeLevel::Tender, StakeLevel::Control}) {
			level_width = std::max<int>(level_width, GetStringBoundingBox(GetStakeLevelName(level)).width);
		}
		level_width += WidgetDimensions::scaled.hsep_wide;
		const int stake_width = GetStringBoundingBox(GetCorporatePercentString(BASIS_POINTS_FULL)).width + WidgetDimensions::scaled.hsep_wide;
		const int shares_width = GetStringBoundingBox(GetCorporateSharesString(ShareCount{static_cast<int64_t>(GetParamMaxValue(this->total_shares.base()))})).width + WidgetDimensions::scaled.hsep_wide;

		int y = r.top + line + WidgetDimensions::scaled.vsep_wide;
		for (const ShareholderRow &row : this->holders) {
			Rect text{r.left, y, r.right, y + line - 1};
			const TextColour colour = row.viewer ? TC_WHITE : TC_BLACK;
			if (row.colour.has_value()) {
				DrawCorporateColourIcon(*row.colour, text);
			} else {
				GfxFillRect(text.WithWidth(GetCorporateIconSize().width, rtl).Shrink(WidgetDimensions::scaled.bevel), GetPublicShareholderColour());
			}
			text = text.Indent(icon, rtl);
			const Rect level = text.WithWidth(level_width, !rtl);
			text = text.Indent(level_width, !rtl);
			const Rect stake = text.WithWidth(stake_width, !rtl);
			text = text.Indent(stake_width, !rtl);
			const Rect shares = text.WithWidth(shares_width, !rtl);
			text = text.Indent(shares_width, !rtl);

			const int text_y = y + text_offset;
			DrawString(text.left, text.right, text_y, row.name, colour);
			DrawString(shares.left, shares.right, text_y, GetCorporateSharesString(row.shares), colour, SA_RIGHT);
			DrawString(stake.left, stake.right, text_y, GetCorporatePercentString(row.stake), colour, SA_RIGHT);
			DrawString(level.left + WidgetDimensions::scaled.hsep_wide, level.right, text_y, row.level == StakeLevel::None ? std::string{} : GetString(GetStakeLevelName(row.level)), colour);
			y += line;
		}
	}

	bool OnTooltip([[maybe_unused]] Point pt, WidgetID widget, TooltipCloseCondition close_cond) override
	{
		if (!IsInsideMM(widget, WID_CS_IPO, WID_CS_MERGE + 1)) return false;
		const size_t index = widget - WID_CS_IPO;
		const StockOrder order = static_cast<StockOrder>(index);
		if (this->refusals[index] == StockRefusal::None) {
			GuiShowTooltips(this, GetEncodedString(STR_COMPANY_SHARES_ORDER_TOOLTIP, GetStockOrderDescription(order)), close_cond);
		} else {
			GuiShowTooltips(this, GetEncodedString(STR_COMPANY_SHARES_ORDER_TOOLTIP_REFUSED, GetStockOrderDescription(order), GetStockRefusalReason(this->refusals[index])), close_cond);
		}
		return true;
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		switch (widget) {
			case WID_CS_CHART_DAILY:
			case WID_CS_CHART_MONTHLY:
				this->period = widget == WID_CS_CHART_DAILY ? StockHistoryPeriod::Daily : StockHistoryPeriod::Monthly;
				this->InvalidateData();
				break;

			case WID_CS_BANKING:
				if (!this->IsWidgetDisabled(widget)) ShowBankingWindow(this->GetCompany());
				break;

			default:
				if (!IsInsideMM(widget, WID_CS_IPO, WID_CS_MERGE + 1) || this->IsWidgetDisabled(widget)) break;
				ShowStockOrderWindow(this, this->GetCompany(), static_cast<StockOrder>(widget - WID_CS_IPO));
				break;
		}
	}

	void OnPaint() override
	{
		/* The local company changed (a takeover, a cheat, a network client joining a company): show its view. */
		if (this->viewer != _local_company) {
			this->Refresh();
			this->SetupActionPlane();
			this->ReInit();
			return;
		}
		this->UpdateButtons();
		this->DrawWidgets();
	}

	/**
	 * Some data on this window has become invalid: prices ticked, holdings or the company changed.
	 * @param data Unused.
	 * @param gui_scope Whether the call is done from GUI scope.
	 */
	void OnInvalidateData([[maybe_unused]] int data = 0, [[maybe_unused]] bool gui_scope = true) override
	{
		if (!gui_scope) return;
		if (!Company::IsValidID(this->GetCompany())) {
			this->Close();
			return;
		}
		this->Refresh();
		this->UpdateButtons();
		const bool figures_grew = GetCorporateFiguresSize(this->figures).width > this->GetWidget<NWidgetBase>(WID_CS_FIGURES)->current_x;
		if (this->holders.size() != this->laid_out_holders || figures_grew) {
			this->ReInit();
			return;
		}
		this->SetDirty();
	}
};

/** The widgets of the shares window. */
static constexpr std::initializer_list<NWidgetPart> _nested_company_shares_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, COLOUR_GREY),
		NWidget(WWT_CAPTION, COLOUR_GREY, WID_CS_CAPTION), SetToolTip(STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_SHADEBOX, COLOUR_GREY),
		NWidget(WWT_DEFSIZEBOX, COLOUR_GREY),
		NWidget(WWT_STICKYBOX, COLOUR_GREY),
	EndContainer(),
	NWidget(WWT_PANEL, COLOUR_GREY),
		NWidget(NWID_VERTICAL), SetPadding(WidgetDimensions::unscaled.sparse), SetPIP(0, WidgetDimensions::unscaled.vsep_wide, 0),
			NWidget(NWID_HORIZONTAL), SetPIP(0, WidgetDimensions::unscaled.hsep_wide * 2, 0),
				NWidget(WWT_EMPTY, INVALID_COLOUR, WID_CS_FIGURES), SetFill(0, 1), SetToolTip(STR_COMPANY_SHARES_FIGURES_TOOLTIP),
				NWidget(NWID_VERTICAL), SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0),
					NWidget(NWID_HORIZONTAL), SetPIP(0, WidgetDimensions::unscaled.hsep_normal, 0),
						NWidget(WWT_TEXTBTN, COLOUR_GREY, WID_CS_CHART_DAILY), SetStringTip(STR_COMPANY_SHARES_CHART_DAILY, STR_COMPANY_SHARES_CHART_DAILY_TOOLTIP),
						NWidget(WWT_TEXTBTN, COLOUR_GREY, WID_CS_CHART_MONTHLY), SetStringTip(STR_COMPANY_SHARES_CHART_MONTHLY, STR_COMPANY_SHARES_CHART_MONTHLY_TOOLTIP),
						NWidget(WWT_TEXT, INVALID_COLOUR, WID_CS_CHART_LEGEND), SetFill(1, 1), SetResize(1, 0), SetAlignment(SA_RIGHT | SA_VERT_CENTER), SetStringTip(STR_COMPANY_SHARES_CHART_LEGEND), SetTextStyle(TC_BLACK, FS_SMALL),
						NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_CS_BANKING), SetStringTip(STR_COMPANY_SHARES_BANKING, STR_COMPANY_SHARES_BANKING_TOOLTIP),
					EndContainer(),
					NWidget(WWT_EMPTY, INVALID_COLOUR, WID_CS_CHART), SetFill(1, 1), SetResize(1, 1), SetToolTip(STR_COMPANY_SHARES_CHART_TOOLTIP),
				EndContainer(),
			EndContainer(),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_CS_HOLDERS), SetFill(1, 0), SetResize(1, 0), SetToolTip(STR_COMPANY_SHARES_HOLDERS_TOOLTIP),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_CS_SENTIMENT), SetFill(1, 0), SetResize(1, 0), SetToolTip(STR_COMPANY_SHARES_SENTIMENT_TOOLTIP),
		EndContainer(),
	EndContainer(),
	NWidget(NWID_SELECTION, INVALID_COLOUR, WID_CS_SEL_ACTIONS),
		NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
			NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_CS_IPO), SetStringTip(STR_COMPANY_SHARES_IPO), SetFill(1, 0), SetResize(1, 0),
			NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_CS_ISSUE), SetStringTip(STR_COMPANY_SHARES_ISSUE), SetFill(1, 0), SetResize(1, 0),
			NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_CS_BUYBACK), SetStringTip(STR_COMPANY_SHARES_BUYBACK), SetFill(1, 0), SetResize(1, 0),
			NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_CS_INJECT), SetStringTip(STR_COMPANY_SHARES_INJECT), SetFill(1, 0), SetResize(1, 0),
			NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_CS_DIVIDEND), SetStringTip(STR_COMPANY_SHARES_DIVIDEND_BUTTON), SetFill(1, 0), SetResize(1, 0),
		EndContainer(),
		NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
			NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_CS_BUY), SetStringTip(STR_COMPANY_SHARES_BUY), SetFill(1, 0), SetResize(1, 0),
			NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_CS_SELL), SetStringTip(STR_COMPANY_SHARES_SELL), SetFill(1, 0), SetResize(1, 0),
			NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_CS_MERGE), SetStringTip(STR_COMPANY_SHARES_MERGE), SetFill(1, 0), SetResize(1, 0),
		EndContainer(),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PANEL, COLOUR_GREY), SetFill(1, 1), SetResize(1, 0),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_CS_STATUS), SetFill(1, 0), SetResize(1, 0), SetPadding(WidgetDimensions::unscaled.framerect),
		EndContainer(),
		NWidget(WWT_RESIZEBOX, COLOUR_GREY),
	EndContainer(),
};

/** The description of the shares window. */
static WindowDesc _company_shares_desc(
	WDP_AUTO, "corporate_company_shares", 0, 0,
	WC_COMPANY_SHARES, WC_NONE,
	{},
	_nested_company_shares_widgets
);

/**
 * Open the shares window of a company, or bring it to the front.
 * @param company The company.
 */
void ShowCompanySharesWindow(CompanyID company)
{
	if (!Company::IsValidID(company)) return;
	AllocateWindowDescFront<CompanySharesWindow>(_company_shares_desc, company);
}
