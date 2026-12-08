/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_order_gui.cpp The order dialog of the corporate layer (see corporate_order_gui.h):
 * the amount (typed or chosen with a slider within the accepted range), the live quote of the order
 * and its verdict, cancel and confirm. Everything it shows comes from the #CorporateOrder.
 */

#include "../stdafx.h"
#include "corporate_order_gui.h"
#include "corporate_text.h"
#include "stock_func.h"

#include "../company_func.h"
#include "../core/geometry_func.hpp"
#include "../core/string_consumer.hpp"
#include "../dropdown_func.h"
#include "../dropdown_type.h"
#include "../gfx_func.h"
#include "../querystring_gui.h"
#include "../slider_func.h"
#include "../strings_func.h"
#include "../window_func.h"
#include "../window_gui.h"
#include "../zoom_func.h"

#include "../widgets/corporate_widget.h"

#include "../table/strings.h"

#include "../safeguards.h"

/** Positions of the amount slider; the accepted range is spread over them. */
static constexpr int ORDER_SLIDER_STEPS = 1'000;
/** Width of the dialog's text, in pixels at 1x zoom. */
static constexpr int ORDER_TEXT_WIDTH = 340;
/** Most characters of a typed amount. */
static constexpr uint16_t ORDER_AMOUNT_CHARS = 20;
/** Decimals of a typed price: hundredths of the player's currency. */
static constexpr int ORDER_PRICE_DECIMALS = 2;
/** Lines of text the verdict has room for. */
static constexpr uint ORDER_VERDICT_LINES = 2;

static_assert(WID_CO_SEL_OPTION_5 - WID_CO_SEL_OPTION_0 + 1 == CORPORATE_ORDER_MAX_OPTIONS);
static_assert(WID_CO_OPTION_LABEL_5 - WID_CO_OPTION_LABEL_0 + 1 == CORPORATE_ORDER_MAX_OPTIONS);
static_assert(WID_CO_OPTION_5 - WID_CO_OPTION_0 + 1 == CORPORATE_ORDER_MAX_OPTIONS);

int64_t CorporateOrder::GetDefaultAmount(const CorporateOrderRange &range) const
{
	if (range.IsEmpty()) return std::max<int64_t>(range.min, 1);
	const int64_t step = std::max<int64_t>(range.step, 1);
	return range.min + (range.max - range.min) / 2 / step * step;
}

std::string CorporateOrder::GetRangeText(const CorporateOrderRange &range) const
{
	/* The verdict says why nothing is accepted. */
	if (range.IsEmpty()) return GetString(STR_CORPORATE_ORDER_RANGE_NONE);
	switch (this->GetAmountKind()) {
		case CorporateAmountKind::Count: return GetString(STR_CORPORATE_ORDER_RANGE_COUNT, range.min, range.max);
		case CorporateAmountKind::Money: return GetString(STR_CORPORATE_ORDER_RANGE_MONEY, range.min, range.max);
		default: return {};
	}
}

/** The order dialog. Only one is open at a time; its parent is the window it was opened from. */
struct CorporateOrderWindow : Window {
	std::unique_ptr<CorporateOrder> order; ///< What the dialog orders.
	CorporateAmountKind kind; ///< How the amount is entered.
	int64_t amount = 0; ///< The amount, in the order's unit.
	bool amount_valid = true; ///< Whether the typed amount could be read.
	CorporateOrderRange range{}; ///< The amounts accepted now.
	CorporateOrderQuote quote{}; ///< The quote of the amount.
	std::vector<CorporateOrderOption> options{}; ///< The choices besides the amount, with the choice made.
	std::string description{}; ///< What the order does.
	std::optional<int> pending{}; ///< The most thorough invalidation not yet applied (#CorporateInvalidation): several in a tick quote once.
	QueryString amount_editbox; ///< The typed amount.

	/**
	 * Create the dialog.
	 * @param desc The window description.
	 * @param parent The window it was opened from.
	 * @param order What it orders.
	 */
	CorporateOrderWindow(WindowDesc &desc, Window *parent, std::unique_ptr<CorporateOrder> order) :
			Window(desc), order(std::move(order)), amount_editbox(ORDER_AMOUNT_CHARS * MAX_CHAR_LENGTH, ORDER_AMOUNT_CHARS)
	{
		this->parent = parent;
		this->kind = this->order->GetAmountKind();
		this->description = this->order->GetDescription();
		this->amount_editbox.text.afilter = this->kind == CorporateAmountKind::Price ? CS_ALPHANUMERAL : CS_NUMERAL;
		this->amount_editbox.ok_button = WID_CO_CONFIRM;
		this->amount_editbox.cancel_button = WID_CO_CANCEL;
		this->querystrings[WID_CO_AMOUNT] = &this->amount_editbox;

		this->range = this->order->GetRange();
		this->options = this->order->GetOptions();
		this->amount = this->order->GetDefaultAmount(this->range);
		this->UpdateEditbox();
		this->Requote(CI_CHANGED);

		this->CreateNestedTree();
		this->GetWidget<NWidgetStacked>(WID_CO_SEL_AMOUNT)->SetDisplayedPlane(this->kind == CorporateAmountKind::None ? SZSP_NONE : 0);
		this->SetupOptionRows();
		this->FinishInitNested(0);
		if (this->kind != CorporateAmountKind::None) this->SetFocusedWidget(WID_CO_AMOUNT);
		this->UpdateConfirm();
	}

	/** Show a row for each option the order offers, and hide the others. */
	void SetupOptionRows()
	{
		for (size_t i = 0; i < CORPORATE_ORDER_MAX_OPTIONS; i++) {
			this->GetWidget<NWidgetStacked>(WID_CO_SEL_OPTION_0 + static_cast<WidgetID>(i))->SetDisplayedPlane(i < this->options.size() ? 0 : SZSP_NONE);
		}
	}

	/**
	 * Get the option of a widget of an option row.
	 * @param widget The widget.
	 * @param first The first widget of its kind (label or dropdown).
	 * @return The option, or nullptr when the widget is not of that kind or its row is hidden.
	 */
	const CorporateOrderOption *GetOption(WidgetID widget, WidgetID first) const
	{
		if (widget < first || widget >= first + static_cast<WidgetID>(CORPORATE_ORDER_MAX_OPTIONS)) return nullptr;
		const size_t index = widget - first;
		return index < this->options.size() ? &this->options[index] : nullptr;
	}

	/** Write the amount into the editbox, in the player's currency where it is money. */
	void UpdateEditbox()
	{
		switch (this->kind) {
			case CorporateAmountKind::Count:
				this->amount_editbox.text.Assign(fmt::format("{}", this->amount));
				break;

			case CorporateAmountKind::Money:
				this->amount_editbox.text.Assign(fmt::format("{}", MulDivSaturating(this->amount, GetLocalCurrencyRate(), 1, Rounding::Down)));
				break;

			case CorporateAmountKind::Price: {
				const int64_t hundredths = GetSharePriceInLocalHundredths(SharePrice{this->amount});
				this->amount_editbox.text.Assign(fmt::format("{}.{:02}", hundredths / 100, hundredths % 100));
				break;
			}

			default:
				break;
		}
	}

	/** Read the amount from the editbox. */
	void ReadEditbox()
	{
		const std::string_view typed = this->amount_editbox.text.GetText();
		std::optional<int64_t> value;
		switch (this->kind) {
			case CorporateAmountKind::Count:
				value = ParseInteger<int64_t>(typed);
				break;

			case CorporateAmountKind::Money:
				value = ParseInteger<int64_t>(typed);
				if (value.has_value()) value = *value / GetLocalCurrencyRate();
				break;

			case CorporateAmountKind::Price: {
				const std::optional<int64_t> hundredths = ParseDecimal(typed, ORDER_PRICE_DECIMALS);
				if (hundredths.has_value()) value = GetSharePriceFromLocalHundredths(*hundredths).base();
				break;
			}

			default:
				return;
		}
		this->amount_valid = value.has_value();
		if (value.has_value()) this->amount = *value;
	}

	/**
	 * Quote the order again for the current amount.
	 * @param invalidation Why (#CorporateInvalidation).
	 */
	void Requote(int invalidation)
	{
		this->quote = this->order->Quote(this->amount, invalidation);
		if (this->amount_valid) return;
		/* The amount could not be read: say how to type it, and allow nothing. */
		this->quote.allowed = false;
		this->quote.verdict = GetString(this->kind == CorporateAmountKind::Price ? STR_CORPORATE_ORDER_VERDICT_TYPE_PRICE : STR_CORPORATE_ORDER_VERDICT_TYPE_NUMBER);
		this->quote.verdict_colour = TC_RED;
	}

	/** Enable the confirm button only for an order the system accepts. */
	void UpdateConfirm()
	{
		this->SetWidgetDisabledState(WID_CO_CONFIRM, !this->amount_valid || !this->quote.allowed);
	}

	/**
	 * Get the slider position of the amount.
	 * @return The position, from 0 to #ORDER_SLIDER_STEPS.
	 */
	int GetSliderPosition() const
	{
		if (this->range.IsEmpty() || this->range.max == this->range.min) return 0;
		const int64_t offset = std::clamp(this->amount, this->range.min, this->range.max) - this->range.min;
		return static_cast<int>(MulDivSaturating(offset, ORDER_SLIDER_STEPS, this->range.max - this->range.min, Rounding::Nearest));
	}

	/**
	 * Get the amount at a slider position: within the range, in whole steps from its start.
	 * @param position The position, from 0 to #ORDER_SLIDER_STEPS.
	 * @return The amount.
	 */
	int64_t GetSliderAmount(int position) const
	{
		const int64_t step = std::max<int64_t>(this->range.step, 1);
		const int64_t offset = MulDivSaturating(position, this->range.max - this->range.min, ORDER_SLIDER_STEPS, Rounding::Nearest);
		return std::min(this->range.min + (offset + step / 2) / step * step, this->range.max);
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		switch (widget) {
			case WID_CO_CAPTION: return this->order->GetCaption();
			case WID_CO_AMOUNT_LABEL: return this->order->GetAmountLabel();
			case WID_CO_RANGE: return this->order->GetRangeText(this->range);
			case WID_CO_CONFIRM: return this->order->GetConfirmLabel();
			default:
				if (const CorporateOrderOption *option = this->GetOption(widget, WID_CO_OPTION_LABEL_0); option != nullptr) return option->label;
				if (const CorporateOrderOption *option = this->GetOption(widget, WID_CO_OPTION_0); option != nullptr) {
					return option->choices.empty() ? std::string{} : option->choices[std::clamp<int>(option->selected, 0, static_cast<int>(option->choices.size()) - 1)];
				}
				return this->Window::GetWidgetString(widget, stringid);
		}
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		const int width = ScaleGUITrad(ORDER_TEXT_WIDTH);
		switch (widget) {
			case WID_CO_EXPLANATION:
				size.width = std::max<uint>(size.width, width);
				size.height = std::max<uint>(size.height, GetStringHeight(this->description, width));
				break;

			case WID_CO_TERMS:
				size = maxdim(size, GetCorporateFiguresSize(this->quote.terms));
				break;

			case WID_CO_VERDICT:
				size.width = std::max<uint>(size.width, width);
				size.height = std::max<uint>(size.height, std::max<uint>(ORDER_VERDICT_LINES * GetCharacterHeight(FS_NORMAL), GetStringHeight(this->quote.verdict, width)));
				break;

			case WID_CO_RANGE:
				size.height = std::max<uint>(size.height, GetCharacterHeight(FS_SMALL));
				break;

			default:
				/* The labels of the options in one column, so their dropdowns line up. */
				if (this->GetOption(widget, WID_CO_OPTION_LABEL_0) != nullptr) {
					for (const CorporateOrderOption &option : this->options) size.width = std::max(size.width, GetStringBoundingBox(option.label).width);
				}
				break;
		}
	}

	bool OnTooltip([[maybe_unused]] Point pt, WidgetID widget, TooltipCloseCondition close_cond) override
	{
		const CorporateOrderOption *option = this->GetOption(widget, WID_CO_OPTION_0);
		if (option == nullptr) option = this->GetOption(widget, WID_CO_OPTION_LABEL_0);
		if (option == nullptr || option->tooltip.empty()) return false;
		GuiShowTooltips(this, GetEncodedString(STR_CORPORATE_ORDER_OPTION_TOOLTIP, option->tooltip), close_cond);
		return true;
	}

	void OnDropdownSelect(WidgetID widget, int index, [[maybe_unused]] int click_result) override
	{
		if (this->GetOption(widget, WID_CO_OPTION_0) == nullptr) return;
		this->order->SelectOption(widget - WID_CO_OPTION_0, index);
		this->Reconsider(CI_CHANGED);
	}

	/**
	 * Ask the order again for its range and options and quote again: a choice was made or the game changed.
	 * @param invalidation Why (#CorporateInvalidation).
	 */
	void Reconsider(int invalidation)
	{
		const size_t shown = this->options.size();
		this->range = this->order->GetRange();
		this->options = this->order->GetOptions();
		this->Requote(invalidation);
		this->UpdateConfirm();
		if (this->options.size() != shown) {
			this->SetupOptionRows();
			this->ReInit();
			return;
		}
		if (this->OutgrewLayout()) {
			this->ReInit();
			return;
		}
		this->SetDirty();
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		switch (widget) {
			case WID_CO_EXPLANATION:
				DrawStringMultiLine(r, this->description, TC_BLACK);
				break;

			case WID_CO_SLIDER:
				DrawSliderWidget(r, COLOUR_GREY, COLOUR_GREY, TC_BLACK, 0, ORDER_SLIDER_STEPS, 0, this->GetSliderPosition(), nullptr);
				break;

			case WID_CO_TERMS:
				DrawCorporateFigures(r, this->quote.terms);
				break;

			case WID_CO_VERDICT:
				DrawStringMultiLine(r, this->quote.verdict, this->quote.verdict_colour);
				break;
		}
	}

	void OnClick(Point pt, WidgetID widget, int click_count) override
	{
		switch (widget) {
			case WID_CO_SLIDER: {
				if (this->range.IsEmpty() || this->range.max == this->range.min) break;
				int position = this->GetSliderPosition();
				if (ClickSliderWidget(this->GetWidget<NWidgetBase>(widget)->GetCurrentRect(), pt, 0, ORDER_SLIDER_STEPS, 0, position)) {
					this->amount = this->GetSliderAmount(position);
					this->amount_valid = true;
					this->UpdateEditbox();
					this->Changed(CI_CHANGED);
				}
				if (click_count > 0) this->mouse_capture_widget = widget;
				break;
			}

			case WID_CO_CANCEL:
				this->Close();
				break;

			default:
				if (const CorporateOrderOption *option = this->GetOption(widget, WID_CO_OPTION_0); option != nullptr) {
					DropDownList list;
					uint width = 0;
					for (size_t i = 0; i < option->choices.size(); i++) {
						width = std::max(width, GetStringBoundingBox(option->choices[i]).width);
						list.push_back(MakeDropDownListStringItem(std::string{option->choices[i]}, static_cast<int>(i)));
					}
					ShowDropDownList(this, std::move(list), option->selected, widget, width + WidgetDimensions::scaled.dropdowntext.Horizontal());
				}
				break;

			case WID_CO_CONFIRM:
				if (this->IsWidgetDisabled(WID_CO_CONFIRM)) break;
				/* The local company changed since the last invalidation (a takeover, a cheat): the order was quoted for another company. */
				if (!this->order->IsStillValid()) {
					this->Close();
					break;
				}
				if (this->order->Post(this->amount)) this->Close();
				break;
		}
	}

	void OnEditboxChanged(WidgetID widget) override
	{
		if (widget != WID_CO_AMOUNT) return;
		this->ReadEditbox();
		this->Changed(CI_CHANGED);
	}

	/**
	 * Quote again and show it; lay the dialog out again when the terms or the verdict outgrew it.
	 * @param invalidation Why (#CorporateInvalidation).
	 */
	void Changed(int invalidation)
	{
		this->Requote(invalidation);
		this->UpdateConfirm();
		if (this->OutgrewLayout()) {
			this->ReInit();
			return;
		}
		this->SetDirty();
	}

	/**
	 * Check whether the terms or the verdict outgrew the space the dialog was laid out with.
	 * @return True when it must be laid out again.
	 */
	bool OutgrewLayout() const
	{
		const int width = ScaleGUITrad(ORDER_TEXT_WIDTH);
		const NWidgetBase *terms = this->GetWidget<NWidgetBase>(WID_CO_TERMS);
		const NWidgetBase *verdict = this->GetWidget<NWidgetBase>(WID_CO_VERDICT);
		const Dimension needed = GetCorporateFiguresSize(this->quote.terms);
		return needed.width > terms->current_x || needed.height > terms->current_y || static_cast<uint>(GetStringHeight(this->quote.verdict, std::max<int>(verdict->current_x, width))) > verdict->current_y;
	}

	/**
	 * Some data on this window has become invalid: prices, cash, debts or the company changed.
	 * @param data What changed (#CorporateInvalidation).
	 * @param gui_scope Whether the call is done from GUI scope.
	 */
	void OnInvalidateData(int data = 0, bool gui_scope = true) override
	{
		if (!gui_scope) return;
		/* An order placed for another company than the local one, or about a company that is gone, makes no sense. */
		if (!this->order->IsStillValid()) {
			this->Close();
			return;
		}
		/* CI_CHANGED (0) is more thorough than CI_DAY (1); the quote follows when the dialog is painted. */
		this->pending = this->pending.has_value() ? std::min(*this->pending, data) : data;
		this->SetDirty();
	}

	void OnPaint() override
	{
		if (this->pending.has_value()) {
			const int invalidation = *this->pending;
			this->pending.reset();
			const size_t shown = this->options.size();
			this->range = this->order->GetRange();
			this->options = this->order->GetOptions();
			this->Requote(invalidation);
			this->UpdateConfirm();
			if (this->options.size() != shown) this->SetupOptionRows();
			if (this->options.size() != shown || this->OutgrewLayout()) {
				this->ReInit();
				return;
			}
		}
		this->DrawWidgets();
	}
};

/**
 * Make the option rows of the order dialog: per option a label and a dropdown, in a selection that hides
 * the row when the order offers fewer options.
 * @return The rows.
 */
static std::unique_ptr<NWidgetBase> MakeCorporateOrderOptionRows()
{
	auto rows = std::make_unique<NWidgetVertical>();
	rows->SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0);
	for (WidgetID i = 0; i < static_cast<WidgetID>(CORPORATE_ORDER_MAX_OPTIONS); i++) {
		auto selection = std::make_unique<NWidgetStacked>(WID_CO_SEL_OPTION_0 + i);
		auto row = std::make_unique<NWidgetHorizontal>();
		row->SetPIP(0, WidgetDimensions::unscaled.hsep_wide, 0);
		auto label = std::make_unique<NWidgetLeaf>(WWT_TEXT, INVALID_COLOUR, WID_CO_OPTION_LABEL_0 + i, WidgetData{}, STR_NULL);
		label->SetTextStyle(TC_GOLD, FS_NORMAL);
		label->SetAlignment(SA_LEFT | SA_VERT_CENTER);
		label->SetFill(0, 1);
		row->Add(std::move(label));
		auto dropdown = std::make_unique<NWidgetLeaf>(WWT_DROPDOWN, COLOUR_GREY, WID_CO_OPTION_0 + i, WidgetData{}, STR_NULL);
		dropdown->SetFill(1, 0);
		dropdown->SetResize(1, 0);
		row->Add(std::move(dropdown));
		selection->Add(std::move(row));
		rows->Add(std::move(selection));
	}
	return rows;
}

/** The widgets of the order dialog. */
static constexpr std::initializer_list<NWidgetPart> _nested_corporate_order_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, COLOUR_GREY),
		NWidget(WWT_CAPTION, COLOUR_GREY, WID_CO_CAPTION), SetToolTip(STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
	EndContainer(),
	NWidget(WWT_PANEL, COLOUR_GREY),
		NWidget(NWID_VERTICAL), SetPadding(WidgetDimensions::unscaled.sparse), SetPIP(0, WidgetDimensions::unscaled.vsep_wide, 0),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_CO_EXPLANATION), SetFill(1, 0),
			NWidget(NWID_SELECTION, INVALID_COLOUR, WID_CO_SEL_AMOUNT),
				NWidget(NWID_VERTICAL), SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0),
					NWidget(NWID_HORIZONTAL), SetPIP(0, WidgetDimensions::unscaled.hsep_wide, 0),
						NWidget(WWT_TEXT, INVALID_COLOUR, WID_CO_AMOUNT_LABEL), SetTextStyle(TC_GOLD), SetAlignment(SA_LEFT | SA_VERT_CENTER), SetFill(0, 1),
						NWidget(WWT_EDITBOX, COLOUR_GREY, WID_CO_AMOUNT), SetStringTip(STR_CORPORATE_ORDER_AMOUNT_OSKTITLE, STR_CORPORATE_ORDER_AMOUNT_TOOLTIP), SetFill(1, 0),
					EndContainer(),
					NWidget(WWT_EMPTY, INVALID_COLOUR, WID_CO_SLIDER), SetMinimalTextLines(1, WidgetDimensions::unscaled.vsep_normal), SetFill(1, 0), SetToolTip(STR_CORPORATE_ORDER_SLIDER_TOOLTIP),
					NWidget(WWT_TEXT, INVALID_COLOUR, WID_CO_RANGE), SetTextStyle(TC_BLACK, FS_SMALL), SetFill(1, 0),
				EndContainer(),
			EndContainer(),
			NWidgetFunction(MakeCorporateOrderOptionRows),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_CO_TERMS), SetFill(1, 0), SetToolTip(STR_CORPORATE_ORDER_TERMS_TOOLTIP),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_CO_VERDICT), SetFill(1, 0),
		EndContainer(),
	EndContainer(),
	NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
		NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_CO_CANCEL), SetStringTip(STR_BUTTON_CANCEL, STR_CORPORATE_ORDER_CANCEL_TOOLTIP), SetFill(1, 0),
		NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_CO_CONFIRM), SetToolTip(STR_CORPORATE_ORDER_CONFIRM_TOOLTIP), SetFill(1, 0),
	EndContainer(),
};

/** The description of the order dialog. */
static WindowDesc _corporate_order_desc(
	WDP_AUTO, {}, 0, 0,
	WC_CORPORATE_ORDER, WC_NONE,
	{},
	_nested_corporate_order_widgets
);

/**
 * Open the order dialog for an order of the local company, replacing any open one.
 * @param parent The window it is opened from; the dialog closes with it.
 * @param order What to order.
 */
void ShowCorporateOrderWindow(Window *parent, std::unique_ptr<CorporateOrder> order)
{
	if (order == nullptr || !order->IsStillValid()) return;
	CloseWindowById(WC_CORPORATE_ORDER, 0);
	new CorporateOrderWindow(_corporate_order_desc, parent, std::move(order));
}
