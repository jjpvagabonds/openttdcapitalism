/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file stock_order_gui.cpp The order dialog of the stock exchange: choose an amount within what
 * the exchange accepts now, see the live quote and what the order would leave behind, confirm.
 *
 * The dialog computes nothing itself: the accepted range comes from GetStock...Range(), the terms
 * and consequences from Preview...() (stock_func.h), which runs the exchange's own pricing on a
 * copy of the market. The amount is typed or chosen with a slider; every change, and every
 * invalidation by the exchange (a new day's prices, a trade), quotes again. Confirming posts the
 * command with exactly the amount shown; the server checks it again.
 */

#include "../stdafx.h"
#include "corporate_gui.h"
#include "corporate_gui_common.h"
#include "stock_cmd.h"
#include "stock_func.h"

#include "../command_func.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../core/geometry_func.hpp"
#include "../core/string_consumer.hpp"
#include "../currency.h"
#include "../gfx_func.h"
#include "../querystring_gui.h"
#include "../slider_func.h"
#include "../strings_func.h"
#include "../window_func.h"
#include "../window_gui.h"
#include "../zoom_func.h"

#include "../widgets/stock_widget.h"

#include "../table/strings.h"

#include "../safeguards.h"

/** Positions of the amount slider; the accepted range is spread over them. */
static constexpr int ORDER_SLIDER_STEPS = 1'000;
/** Width of the dialog's text, in pixels at 1x zoom. */
static constexpr int ORDER_TEXT_WIDTH = 340;
/** Most characters of a typed amount. */
static constexpr uint16_t ORDER_AMOUNT_CHARS = 20;

/** How an order's amount is entered. */
enum class StockAmountKind : uint8_t {
	Shares, ///< A number of shares.
	Money, ///< Money, typed in the player's currency.
	Price, ///< A price per share, typed in the player's currency with decimals.
	None, ///< No amount (a merger).
};

/** What the dialog of one order shows. */
struct StockOrderText {
	StringID caption; ///< Caption, with the company as parameter.
	StringID confirm; ///< Label of the confirm button.
	StringID amount; ///< Label of the amount.
	StockAmountKind kind; ///< How the amount is entered.
};

/** The texts of every order, in #StockOrder order. */
static constexpr StockOrderText _stock_order_texts[] = {
	{STR_STOCK_ORDER_IPO_CAPTION, STR_STOCK_ORDER_IPO_CONFIRM, STR_STOCK_ORDER_AMOUNT_NEW_SHARES, StockAmountKind::Shares},
	{STR_STOCK_ORDER_ISSUE_CAPTION, STR_STOCK_ORDER_ISSUE_CONFIRM, STR_STOCK_ORDER_AMOUNT_NEW_SHARES, StockAmountKind::Shares},
	{STR_STOCK_ORDER_BUYBACK_CAPTION, STR_STOCK_ORDER_BUYBACK_CONFIRM, STR_STOCK_ORDER_AMOUNT_SHARES, StockAmountKind::Shares},
	{STR_STOCK_ORDER_INJECT_CAPTION, STR_STOCK_ORDER_INJECT_CONFIRM, STR_STOCK_ORDER_AMOUNT_MONEY, StockAmountKind::Money},
	{STR_STOCK_ORDER_DIVIDEND_CAPTION, STR_STOCK_ORDER_DIVIDEND_CONFIRM, STR_STOCK_ORDER_AMOUNT_DIVIDEND, StockAmountKind::Price},
	{STR_STOCK_ORDER_BUY_CAPTION, STR_STOCK_ORDER_BUY_CONFIRM, STR_STOCK_ORDER_AMOUNT_SHARES, StockAmountKind::Shares},
	{STR_STOCK_ORDER_SELL_CAPTION, STR_STOCK_ORDER_SELL_CONFIRM, STR_STOCK_ORDER_AMOUNT_SHARES, StockAmountKind::Shares},
	{STR_STOCK_ORDER_MERGE_CAPTION, STR_STOCK_ORDER_MERGE_CONFIRM, STR_EMPTY, StockAmountKind::None},
};
static_assert(std::size(_stock_order_texts) == to_underlying(StockOrder::End));

/** Descriptions of the orders, in #StockOrder order. */
static constexpr StringID _stock_order_descriptions[] = {
	STR_STOCK_ORDER_IPO_DESCRIPTION,
	STR_STOCK_ORDER_ISSUE_DESCRIPTION,
	STR_STOCK_ORDER_BUYBACK_DESCRIPTION,
	STR_STOCK_ORDER_INJECT_DESCRIPTION,
	STR_STOCK_ORDER_DIVIDEND_DESCRIPTION,
	STR_STOCK_ORDER_BUY_DESCRIPTION,
	STR_STOCK_ORDER_SELL_DESCRIPTION,
	STR_STOCK_ORDER_MERGE_DESCRIPTION,
};
static_assert(std::size(_stock_order_descriptions) == to_underlying(StockOrder::End));

/**
 * Get the capital action of an order on the company's own shares.
 * @param order The order; one of the first five.
 * @return The action.
 */
static StockCapitalAction GetOrderCapitalAction(StockOrder order)
{
	switch (order) {
		case StockOrder::Ipo: return StockCapitalAction::Ipo;
		case StockOrder::Issue: return StockCapitalAction::Issue;
		case StockOrder::Buyback: return StockCapitalAction::Buyback;
		case StockOrder::Inject: return StockCapitalAction::InjectFortune;
		case StockOrder::Dividend: return StockCapitalAction::SetDividend;
		default: NOT_REACHED();
	}
}

/**
 * Check whether an order is a company's action on its own shares.
 * @param order The order.
 * @return True for the capital actions.
 */
static bool IsCapitalOrder(StockOrder order)
{
	return order <= StockOrder::Dividend;
}

/**
 * Get the player's currency rate, as typed money amounts are converted (as upstream's "give money" does).
 * @return Units of the local currency per pound; at least one.
 */
static int64_t GetOrderCurrencyRate()
{
	return std::max<int64_t>(GetCurrency().rate, 1);
}

/** The order dialog of the stock exchange. Only one is open at a time; its parent is the shares window it was opened from. */
struct StockOrderWindow : Window {
	CompanyID issuer; ///< The company whose shares the order is about.
	CompanyID actor; ///< The company placing the order: the local company when the dialog opened.
	StockOrder order; ///< The order.
	const StockOrderText &text; ///< Its texts.

	int64_t amount = 0; ///< The amount, in the exchange's unit: shares, pounds, or #SharePrice units.
	bool amount_valid = true; ///< Whether the typed amount could be read.
	StockRange range{}; ///< The amounts the exchange accepts now.
	StockOrderPreview preview{}; ///< The quote and consequences of the amount.
	CorporateFigures terms{}; ///< The terms as shown.
	std::string verdict{}; ///< Why the order is refused, or a note on it.
	TextColour verdict_colour = TC_BLACK; ///< Colour of the verdict.
	QueryString amount_editbox; ///< The typed amount.

	/**
	 * Create the dialog.
	 * @param desc The window description.
	 * @param parent The window it was opened from.
	 * @param issuer The company whose shares the order is about.
	 * @param order The order.
	 */
	StockOrderWindow(WindowDesc &desc, Window *parent, CompanyID issuer, StockOrder order) :
			Window(desc), issuer(issuer), actor(_local_company), order(order), text(_stock_order_texts[to_underlying(order)]),
			amount_editbox(ORDER_AMOUNT_CHARS * MAX_CHAR_LENGTH, ORDER_AMOUNT_CHARS)
	{
		this->parent = parent;
		this->amount_editbox.text.afilter = this->text.kind == StockAmountKind::Price ? CS_ALPHANUMERAL : CS_NUMERAL;
		this->amount_editbox.ok_button = WID_SO_CONFIRM;
		this->amount_editbox.cancel_button = WID_SO_CANCEL;
		this->querystrings[WID_SO_AMOUNT] = &this->amount_editbox;

		this->range = this->GetRange();
		this->amount = this->GetDefaultAmount();
		this->UpdateEditbox();
		this->Requote();

		this->CreateNestedTree();
		this->GetWidget<NWidgetStacked>(WID_SO_SEL_AMOUNT)->SetDisplayedPlane(this->text.kind == StockAmountKind::None ? SZSP_NONE : 0);
		this->FinishInitNested(0);
		if (this->text.kind != StockAmountKind::None) this->SetFocusedWidget(WID_SO_AMOUNT);
		this->UpdateConfirm();
	}

	/**
	 * Get the amounts the exchange accepts now.
	 * @return The range; for a merger a single "amount".
	 */
	StockRange GetRange() const
	{
		if (IsCapitalOrder(this->order)) return GetStockCapitalActionRange(this->issuer, GetOrderCapitalAction(this->order));
		if (this->order == StockOrder::Buy) return GetStockTradeRange(this->actor, StockTradeAction::Buy, this->issuer);
		if (this->order == StockOrder::Sell) return GetStockTradeRange(this->actor, StockTradeAction::Sell, this->issuer);
		return {0, 0};
	}

	/**
	 * Get the amount the dialog opens with: the current dividend, otherwise the middle of the accepted range.
	 * @return The amount.
	 */
	int64_t GetDefaultAmount() const
	{
		if (this->order == StockOrder::Dividend) return GetStockQuote(this->issuer).dividend_per_share.base();
		if (this->range.IsEmpty()) return std::max<int64_t>(this->range.min, 1);
		return this->range.min + (this->range.max - this->range.min) / 2;
	}

	/** Write the amount into the editbox, in the player's currency where it is money. */
	void UpdateEditbox()
	{
		switch (this->text.kind) {
			case StockAmountKind::Shares:
				this->amount_editbox.text.Assign(fmt::format("{}", this->amount));
				break;

			case StockAmountKind::Money:
				this->amount_editbox.text.Assign(fmt::format("{}", MulDivSaturating(this->amount, GetOrderCurrencyRate(), 1, Rounding::Down)));
				break;

			case StockAmountKind::Price: {
				const int64_t hundredths = GetSharePriceInLocalHundredths(SharePrice{this->amount});
				this->amount_editbox.text.Assign(fmt::format("{}.{:02}", hundredths / 100, hundredths % 100));
				break;
			}

			default:
				break;
		}
	}

	/**
	 * Read a typed price with up to two decimals, "12", "12.5" or "12,50".
	 * @param typed The text.
	 * @return Hundredths of the local currency, if the text is a valid price.
	 */
	static std::optional<int64_t> ParseTypedPrice(std::string_view typed)
	{
		const size_t point = typed.find_first_of(".,");
		const std::optional<int64_t> whole = typed.substr(0, point).empty() ? std::optional<int64_t>{0} : ParseInteger<int64_t>(typed.substr(0, point));
		if (!whole.has_value() || *whole < 0) return std::nullopt;
		int64_t fraction = 0;
		if (point != std::string_view::npos) {
			std::string digits{typed.substr(point + 1)};
			if (digits.size() > 2) return std::nullopt;
			digits.resize(2, '0');
			const std::optional<int64_t> parsed = ParseInteger<int64_t>(digits);
			if (!parsed.has_value()) return std::nullopt;
			fraction = *parsed;
		}
		return *whole * 100 + fraction;
	}

	/** Read the amount from the editbox. */
	void ReadEditbox()
	{
		const std::string_view typed = this->amount_editbox.text.GetText();
		std::optional<int64_t> value;
		switch (this->text.kind) {
			case StockAmountKind::Shares:
				value = ParseInteger<int64_t>(typed);
				break;

			case StockAmountKind::Money:
				value = ParseInteger<int64_t>(typed);
				if (value.has_value()) value = *value / GetOrderCurrencyRate();
				break;

			case StockAmountKind::Price: {
				const std::optional<int64_t> hundredths = ParseTypedPrice(typed);
				if (hundredths.has_value()) value = GetSharePriceFromLocalHundredths(*hundredths).base();
				break;
			}

			default:
				return;
		}
		this->amount_valid = value.has_value();
		if (value.has_value()) this->amount = *value;
	}

	/** Quote the order again for the current amount and build the terms and the verdict. */
	void Requote()
	{
		switch (this->order) {
			case StockOrder::Buy: this->preview = PreviewStockTrade(this->actor, StockTradeAction::Buy, this->issuer, ShareCount{this->amount}); break;
			case StockOrder::Sell: this->preview = PreviewStockTrade(this->actor, StockTradeAction::Sell, this->issuer, ShareCount{this->amount}); break;
			case StockOrder::Merge: this->preview = PreviewStockMerger(this->actor, this->issuer); break;
			default: this->preview = PreviewStockCapitalAction(this->issuer, GetOrderCapitalAction(this->order), this->amount); break;
		}
		this->BuildTerms();
		this->BuildVerdict();
	}

	/**
	 * Format a stake with its level, e.g. "12.00% (insider)".
	 * @param stake The stake.
	 * @param level Its level.
	 * @return The text.
	 */
	static std::string GetStakeText(BasisPoints stake, StakeLevel level)
	{
		if (level == StakeLevel::None) return GetCorporatePercentString(stake);
		return GetString(STR_STOCK_ORDER_STAKE_WITH_LEVEL, GetCorporatePercentString(stake), GetStakeLevelName(level));
	}

	/** Build the terms of the quote and the consequences of the order. */
	void BuildTerms()
	{
		CorporateFigures &t = this->terms;
		t.clear();
		const StockQuote &q = this->preview.quote;
		const StockOrderPreview &p = this->preview;
		auto add = [&t](StringID label, std::string value, TextColour colour = TC_WHITE) {
			t.push_back({GetString(label), std::move(value), colour});
		};
		const bool allowed = q.IsAllowed();
		const std::string na = GetCorporateNotApplicableString();
		if (!allowed && q.refusal != StockRefusal::NotEnoughCash) {
			/* Refused before it was priced: the labels say what the order would show, the values are unknown. */
			this->BuildTermLabels();
			return;
		}
		auto founder_after = [&]() {
			return std::pair{allowed ? GetCorporatePercentString(p.founder_stake_after) : na, allowed && p.founder_stake_after <= GetStockStakeThreshold(StakeLevel::Control) ? TC_ORANGE : TC_WHITE};
		};

		switch (this->order) {
			case StockOrder::Ipo:
			case StockOrder::Issue: {
				add(STR_STOCK_ORDER_TERM_OFFER_PRICE, GetStockPriceString(q.price));
				add(STR_STOCK_ORDER_TERM_NEW_SHARES, GetCorporateSharesString(q.shares));
				add(STR_STOCK_ORDER_TERM_PUBLIC_PAYS, GetCorporateMoneyString(q.value));
				add(STR_STOCK_ORDER_TERM_UNDERWRITING_FEE, GetCorporateMoneyString(q.fee));
				add(STR_STOCK_ORDER_TERM_CASH_TO_COMPANY, GetCorporateMoneyString(q.cash));
				const auto [founder, colour] = founder_after();
				add(STR_STOCK_ORDER_TERM_FOUNDER_AFTER, founder, colour);
				break;
			}

			case StockOrder::Buyback: {
				add(STR_STOCK_ORDER_TERM_AVERAGE_PRICE, GetStockPriceString(q.price));
				add(STR_STOCK_ORDER_TERM_SHARES, GetCorporateSharesString(q.shares));
				add(STR_STOCK_ORDER_TERM_VALUE, GetCorporateMoneyString(q.value));
				add(STR_STOCK_ORDER_TERM_BROKER_FEE, GetCorporateMoneyString(q.fee));
				add(STR_STOCK_ORDER_TERM_COMPANY_PAYS, GetCorporateMoneyString(-q.cash));
				const auto [founder, colour] = founder_after();
				add(STR_STOCK_ORDER_TERM_FOUNDER_AFTER, founder, colour);
				add(STR_STOCK_ORDER_TERM_PRICE_AFTER, GetStockPriceString(q.price_after));
				break;
			}

			case StockOrder::Inject: {
				const bool listed = GetStockQuote(this->issuer).listed;
				add(STR_STOCK_ORDER_TERM_FROM_FORTUNE, GetCorporateMoneyString(q.value));
				add(STR_STOCK_ORDER_TERM_PRICE_PER_NEW_SHARE, listed ? GetStockPriceString(q.price) : na);
				add(STR_STOCK_ORDER_TERM_NEW_FOUNDER_SHARES, listed ? GetCorporateSharesString(q.shares) : na);
				const auto [founder, colour] = founder_after();
				add(STR_STOCK_ORDER_TERM_FOUNDER_AFTER, founder, colour);
				add(STR_STOCK_ORDER_TERM_FORTUNE_AFTER, allowed ? GetCorporateMoneyString(p.fortune_after) : na);
				break;
			}

			case StockOrder::Dividend: {
				const StockQuoteInfo current = GetStockQuote(this->issuer);
				add(STR_STOCK_ORDER_TERM_CURRENT_DIVIDEND, GetStockPriceString(current.dividend_per_share));
				add(STR_STOCK_ORDER_TERM_NEW_DIVIDEND, GetStockPriceString(q.price));
				add(STR_STOCK_ORDER_TERM_QUARTERLY_PAYOUT, GetCorporateMoneyString(q.value));
				add(STR_STOCK_ORDER_TERM_TO_FORTUNE, allowed ? GetCorporateMoneyString(p.founder_income) : na);
				add(STR_STOCK_ORDER_TERM_YIELD, allowed ? GetCorporatePercentString(p.dividend_yield) : na);
				const bool covered = !this->range.IsEmpty() && this->amount <= this->range.max;
				add(STR_STOCK_ORDER_TERM_COVERED, GetString(covered ? STR_STOCK_ORDER_COVERED_YES : STR_STOCK_ORDER_COVERED_NO), covered ? TC_WHITE : TC_ORANGE);
				break;
			}

			case StockOrder::Buy:
			case StockOrder::Sell: {
				const bool buy = this->order == StockOrder::Buy;
				add(STR_STOCK_ORDER_TERM_AVERAGE_PRICE, GetStockPriceString(q.price));
				add(STR_STOCK_ORDER_TERM_SHARES, GetCorporateSharesString(q.shares));
				add(STR_STOCK_ORDER_TERM_VALUE, GetCorporateMoneyString(q.value));
				add(STR_STOCK_ORDER_TERM_BROKER_FEE, GetCorporateMoneyString(q.fee));
				add(buy ? STR_STOCK_ORDER_TERM_TOTAL_COST : STR_STOCK_ORDER_TERM_YOU_RECEIVE, GetCorporateMoneyString(buy ? -q.cash : q.cash));
				add(STR_STOCK_ORDER_TERM_STAKE_AFTER, allowed ? GetStakeText(p.actor_stake_after, p.actor_level_after) : na);
				add(STR_STOCK_ORDER_TERM_PRICE_AFTER, GetStockPriceString(q.price_after));
				break;
			}

			case StockOrder::Merge:
				add(STR_STOCK_ORDER_TERM_BUYOUT_PRICE, GetStockPriceString(q.price));
				add(STR_STOCK_ORDER_TERM_SHARES_BOUGHT_OUT, GetCorporateSharesString(q.shares));
				add(STR_STOCK_ORDER_TERM_TOTAL_COST, GetCorporateMoneyString(q.value));
				add(STR_STOCK_ORDER_TERM_TO_FOUNDER, allowed ? GetCorporateMoneyString(p.founder_income) : na);
				add(STR_STOCK_ORDER_TERM_CASH_TAKEN_OVER, allowed ? GetCorporateMoneyString(p.inherited_cash) : na, p.inherited_cash < 0 ? TC_ORANGE : TC_WHITE);
				add(STR_STOCK_ORDER_TERM_LOAN_TAKEN_OVER, allowed ? GetCorporateMoneyString(p.inherited_loan) : na, p.inherited_loan > 0 ? TC_ORANGE : TC_WHITE);
				break;

			default: NOT_REACHED();
		}
	}

	/** Build the verdict: why the order is refused, or what to know before confirming. */
	void BuildVerdict()
	{
		const StockQuote &q = this->preview.quote;
		this->verdict_colour = TC_RED;
		if (!this->amount_valid) {
			this->verdict = GetString(this->text.kind == StockAmountKind::Price ? STR_STOCK_ORDER_VERDICT_TYPE_PRICE : STR_STOCK_ORDER_VERDICT_TYPE_NUMBER);
			return;
		}
		if (q.refusal == StockRefusal::NotEnoughCash) {
			this->verdict = GetString(STR_STOCK_ORDER_VERDICT_CASH, this->order == StockOrder::Merge ? q.value : -q.cash);
			return;
		}
		if (!q.IsAllowed()) {
			this->verdict = GetString(STR_STOCK_ORDER_VERDICT_REFUSED, GetStockRefusalReason(q.refusal));
			return;
		}

		this->verdict_colour = TC_BLACK;
		if (this->LosesFounderControl()) {
			this->verdict = GetString(STR_STOCK_ORDER_VERDICT_FOUNDER_CONTROL, GetStockStakeThreshold(StakeLevel::Control).base() / BASIS_POINTS_PER_PERCENT);
			this->verdict_colour = TC_ORANGE;
			return;
		}
		switch (this->order) {
			case StockOrder::Ipo: this->verdict = GetString(STR_STOCK_ORDER_VERDICT_IPO); break;
			case StockOrder::Issue:
			case StockOrder::Buyback: this->verdict = GetString(STR_STOCK_ORDER_VERDICT_COOLING_OFF, GetStockRefusalReason(StockRefusal::CapitalCoolingOff)); break;
			case StockOrder::Dividend: {
				const bool covered = !this->range.IsEmpty() && this->amount <= this->range.max;
				this->verdict = GetString(covered ? STR_STOCK_ORDER_VERDICT_DIVIDEND : STR_STOCK_ORDER_VERDICT_DIVIDEND_UNCOVERED);
				if (!covered) this->verdict_colour = TC_ORANGE;
				break;
			}
			case StockOrder::Buy: this->verdict = GetString(STR_STOCK_ORDER_VERDICT_BUY); break;
			case StockOrder::Merge: this->verdict = GetString(STR_STOCK_ORDER_VERDICT_MERGE, this->issuer); break;
			default: this->verdict = GetString(STR_STOCK_ORDER_VERDICT_READY); break;
		}
	}

	/**
	 * Check whether the order would bring the founder's share down to half or less, so that a rival could gather control.
	 * @return True for a listing or issue that gives up the founder's majority.
	 */
	bool LosesFounderControl() const
	{
		if (!IsCapitalOrder(this->order) || this->order == StockOrder::Dividend || !this->preview.quote.IsAllowed()) return false;
		const StockShareholders holders = GetStockShareholders(this->issuer);
		const BasisPoints control = GetStockStakeThreshold(StakeLevel::Control);
		return GetStockStakeShare(holders.founder, holders.total) > control && this->preview.founder_stake_after <= control;
	}

	/** Build the terms of an order refused before it was priced: its labels, without values. */
	void BuildTermLabels()
	{
		static const std::array<std::vector<StringID>, to_underlying(StockOrder::End)> LABELS{{
			{STR_STOCK_ORDER_TERM_OFFER_PRICE, STR_STOCK_ORDER_TERM_NEW_SHARES, STR_STOCK_ORDER_TERM_PUBLIC_PAYS, STR_STOCK_ORDER_TERM_UNDERWRITING_FEE, STR_STOCK_ORDER_TERM_CASH_TO_COMPANY, STR_STOCK_ORDER_TERM_FOUNDER_AFTER},
			{STR_STOCK_ORDER_TERM_OFFER_PRICE, STR_STOCK_ORDER_TERM_NEW_SHARES, STR_STOCK_ORDER_TERM_PUBLIC_PAYS, STR_STOCK_ORDER_TERM_UNDERWRITING_FEE, STR_STOCK_ORDER_TERM_CASH_TO_COMPANY, STR_STOCK_ORDER_TERM_FOUNDER_AFTER},
			{STR_STOCK_ORDER_TERM_AVERAGE_PRICE, STR_STOCK_ORDER_TERM_SHARES, STR_STOCK_ORDER_TERM_VALUE, STR_STOCK_ORDER_TERM_BROKER_FEE, STR_STOCK_ORDER_TERM_COMPANY_PAYS, STR_STOCK_ORDER_TERM_FOUNDER_AFTER, STR_STOCK_ORDER_TERM_PRICE_AFTER},
			{STR_STOCK_ORDER_TERM_FROM_FORTUNE, STR_STOCK_ORDER_TERM_PRICE_PER_NEW_SHARE, STR_STOCK_ORDER_TERM_NEW_FOUNDER_SHARES, STR_STOCK_ORDER_TERM_FOUNDER_AFTER, STR_STOCK_ORDER_TERM_FORTUNE_AFTER},
			{STR_STOCK_ORDER_TERM_CURRENT_DIVIDEND, STR_STOCK_ORDER_TERM_NEW_DIVIDEND, STR_STOCK_ORDER_TERM_QUARTERLY_PAYOUT, STR_STOCK_ORDER_TERM_TO_FORTUNE, STR_STOCK_ORDER_TERM_YIELD, STR_STOCK_ORDER_TERM_COVERED},
			{STR_STOCK_ORDER_TERM_AVERAGE_PRICE, STR_STOCK_ORDER_TERM_SHARES, STR_STOCK_ORDER_TERM_VALUE, STR_STOCK_ORDER_TERM_BROKER_FEE, STR_STOCK_ORDER_TERM_TOTAL_COST, STR_STOCK_ORDER_TERM_STAKE_AFTER, STR_STOCK_ORDER_TERM_PRICE_AFTER},
			{STR_STOCK_ORDER_TERM_AVERAGE_PRICE, STR_STOCK_ORDER_TERM_SHARES, STR_STOCK_ORDER_TERM_VALUE, STR_STOCK_ORDER_TERM_BROKER_FEE, STR_STOCK_ORDER_TERM_YOU_RECEIVE, STR_STOCK_ORDER_TERM_STAKE_AFTER, STR_STOCK_ORDER_TERM_PRICE_AFTER},
			{STR_STOCK_ORDER_TERM_BUYOUT_PRICE, STR_STOCK_ORDER_TERM_SHARES_BOUGHT_OUT, STR_STOCK_ORDER_TERM_TOTAL_COST, STR_STOCK_ORDER_TERM_TO_FOUNDER, STR_STOCK_ORDER_TERM_CASH_TAKEN_OVER, STR_STOCK_ORDER_TERM_LOAN_TAKEN_OVER},
		}};
		this->terms.clear();
		for (StringID label : LABELS[to_underlying(this->order)]) this->terms.push_back({GetString(label), GetCorporateNotApplicableString()});
	}

	/** Enable the confirm button only for an order the exchange accepts. */
	void UpdateConfirm()
	{
		this->SetWidgetDisabledState(WID_SO_CONFIRM, !this->amount_valid || !this->preview.quote.IsAllowed());
	}

	/**
	 * Get the text describing the accepted amounts.
	 * @return The text.
	 */
	std::string GetRangeText() const
	{
		/* The verdict below says why. */
		if (this->range.IsEmpty()) return GetString(STR_STOCK_ORDER_RANGE_NONE);
		switch (this->text.kind) {
			case StockAmountKind::Shares: return GetString(STR_STOCK_ORDER_RANGE_SHARES, this->range.min, this->range.max);
			case StockAmountKind::Money: return GetString(STR_STOCK_ORDER_RANGE_MONEY, this->range.min, this->range.max);
			case StockAmountKind::Price: return GetString(STR_STOCK_ORDER_RANGE_DIVIDEND, GetStockPriceString(SharePrice{this->range.max}));
			default: return {};
		}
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

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		switch (widget) {
			case WID_SO_CAPTION: return GetString(this->text.caption, this->issuer);
			case WID_SO_AMOUNT_LABEL: return GetString(this->text.amount);
			case WID_SO_RANGE: return this->GetRangeText();
			case WID_SO_CONFIRM: return GetString(this->text.confirm);
			default: return this->Window::GetWidgetString(widget, stringid);
		}
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		const int width = ScaleGUITrad(ORDER_TEXT_WIDTH);
		switch (widget) {
			case WID_SO_EXPLANATION:
				size.width = std::max<uint>(size.width, width);
				size.height = std::max<uint>(size.height, GetStringHeight(_stock_order_descriptions[to_underlying(this->order)], width));
				break;

			case WID_SO_TERMS:
				size = maxdim(size, GetCorporateFiguresSize(this->terms));
				break;

			case WID_SO_VERDICT:
				size.width = std::max<uint>(size.width, width);
				size.height = std::max<uint>(size.height, 2 * GetCharacterHeight(FS_NORMAL));
				break;

			case WID_SO_RANGE:
				size.height = std::max<uint>(size.height, GetCharacterHeight(FS_SMALL));
				break;
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		switch (widget) {
			case WID_SO_EXPLANATION:
				DrawStringMultiLine(r, _stock_order_descriptions[to_underlying(this->order)], TC_BLACK);
				break;

			case WID_SO_SLIDER:
				DrawSliderWidget(r, COLOUR_GREY, COLOUR_GREY, TC_BLACK, 0, ORDER_SLIDER_STEPS, 0, this->GetSliderPosition(), nullptr);
				break;

			case WID_SO_TERMS:
				DrawCorporateFigures(r, this->terms);
				break;

			case WID_SO_VERDICT:
				DrawStringMultiLine(r, this->verdict, this->verdict_colour);
				break;
		}
	}

	void OnClick(Point pt, WidgetID widget, int click_count) override
	{
		switch (widget) {
			case WID_SO_SLIDER: {
				if (this->range.IsEmpty() || this->range.max == this->range.min) break;
				int position = this->GetSliderPosition();
				if (ClickSliderWidget(this->GetWidget<NWidgetBase>(widget)->GetCurrentRect(), pt, 0, ORDER_SLIDER_STEPS, 0, position)) {
					this->amount = this->range.min + MulDivSaturating(position, this->range.max - this->range.min, ORDER_SLIDER_STEPS, Rounding::Nearest);
					this->amount_valid = true;
					this->UpdateEditbox();
					this->Requote();
					this->UpdateConfirm();
					this->SetDirty();
				}
				if (click_count > 0) this->mouse_capture_widget = widget;
				break;
			}

			case WID_SO_CANCEL:
				this->Close();
				break;

			case WID_SO_CONFIRM:
				if (this->IsWidgetDisabled(WID_SO_CONFIRM)) break;
				/* The local company changed since the last invalidation (a takeover, a cheat): the order was quoted for another company. */
				if (this->actor != _local_company) {
					this->Close();
					break;
				}
				if (this->PostOrder()) this->Close();
				break;
		}
	}

	/**
	 * Post the order's command with the amount shown.
	 * @return True when the command was executed (or, in a network game, sent).
	 */
	bool PostOrder() const
	{
		switch (this->order) {
			case StockOrder::Buy: return Command<CMD_STOCK_TRADE>::Post(STR_ERROR_STOCK_ACTION_FAILED, StockTradeAction::Buy, this->issuer, ShareCount{this->amount});
			case StockOrder::Sell: return Command<CMD_STOCK_TRADE>::Post(STR_ERROR_STOCK_ACTION_FAILED, StockTradeAction::Sell, this->issuer, ShareCount{this->amount});
			case StockOrder::Merge: return Command<CMD_STOCK_CONTROL>::Post(STR_ERROR_STOCK_ACTION_FAILED, StockControlAction::Merge, this->issuer);
			default: return Command<CMD_STOCK_CAPITAL>::Post(STR_ERROR_STOCK_ACTION_FAILED, GetOrderCapitalAction(this->order), this->amount);
		}
	}

	void OnEditboxChanged(WidgetID widget) override
	{
		if (widget != WID_SO_AMOUNT) return;
		this->ReadEditbox();
		this->Requote();
		this->UpdateConfirm();
		this->SetDirty();
	}

	/**
	 * Some data on this window has become invalid: prices ticked, cash or holdings changed.
	 * @param data Unused.
	 * @param gui_scope Whether the call is done from GUI scope.
	 */
	void OnInvalidateData([[maybe_unused]] int data = 0, [[maybe_unused]] bool gui_scope = true) override
	{
		if (!gui_scope) return;
		/* An order placed for another company than the local one, or about a company that is gone, makes no sense. */
		if (this->actor != _local_company || !Company::IsValidID(this->issuer) || !Company::IsValidID(this->actor)) {
			this->Close();
			return;
		}
		this->range = this->GetRange();
		this->Requote();
		this->UpdateConfirm();
		if (GetCorporateFiguresSize(this->terms).width > this->GetWidget<NWidgetBase>(WID_SO_TERMS)->current_x) {
			this->ReInit();
			return;
		}
		this->SetDirty();
	}
};

/** The widgets of the order dialog. */
static constexpr std::initializer_list<NWidgetPart> _nested_stock_order_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, COLOUR_GREY),
		NWidget(WWT_CAPTION, COLOUR_GREY, WID_SO_CAPTION), SetToolTip(STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
	EndContainer(),
	NWidget(WWT_PANEL, COLOUR_GREY),
		NWidget(NWID_VERTICAL), SetPadding(WidgetDimensions::unscaled.sparse), SetPIP(0, WidgetDimensions::unscaled.vsep_wide, 0),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_SO_EXPLANATION), SetFill(1, 0),
			NWidget(NWID_SELECTION, INVALID_COLOUR, WID_SO_SEL_AMOUNT),
				NWidget(NWID_VERTICAL), SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0),
					NWidget(NWID_HORIZONTAL), SetPIP(0, WidgetDimensions::unscaled.hsep_wide, 0),
						NWidget(WWT_TEXT, INVALID_COLOUR, WID_SO_AMOUNT_LABEL), SetTextStyle(TC_GOLD), SetAlignment(SA_LEFT | SA_VERT_CENTER), SetFill(0, 1),
						NWidget(WWT_EDITBOX, COLOUR_GREY, WID_SO_AMOUNT), SetStringTip(STR_STOCK_ORDER_AMOUNT_OSKTITLE, STR_STOCK_ORDER_AMOUNT_TOOLTIP), SetFill(1, 0),
					EndContainer(),
					NWidget(WWT_EMPTY, INVALID_COLOUR, WID_SO_SLIDER), SetMinimalTextLines(1, WidgetDimensions::unscaled.vsep_normal), SetFill(1, 0), SetToolTip(STR_STOCK_ORDER_SLIDER_TOOLTIP),
					NWidget(WWT_TEXT, INVALID_COLOUR, WID_SO_RANGE), SetTextStyle(TC_BLACK, FS_SMALL), SetFill(1, 0),
				EndContainer(),
			EndContainer(),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_SO_TERMS), SetFill(1, 0), SetToolTip(STR_STOCK_ORDER_TERMS_TOOLTIP),
			NWidget(WWT_EMPTY, INVALID_COLOUR, WID_SO_VERDICT), SetFill(1, 0),
		EndContainer(),
	EndContainer(),
	NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
		NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_SO_CANCEL), SetStringTip(STR_BUTTON_CANCEL, STR_STOCK_ORDER_CANCEL_TOOLTIP), SetFill(1, 0),
		NWidget(WWT_PUSHTXTBTN, COLOUR_GREY, WID_SO_CONFIRM), SetToolTip(STR_STOCK_ORDER_CONFIRM_TOOLTIP), SetFill(1, 0),
	EndContainer(),
};

/** The description of the order dialog. */
static WindowDesc _stock_order_desc(
	WDP_AUTO, {}, 0, 0,
	WC_STOCK_ORDER, WC_NONE,
	{},
	_nested_stock_order_widgets
);

/**
 * Open the order dialog for an order of the local company, replacing any open one.
 * @param parent The window it is opened from; the dialog closes with it.
 * @param issuer The company whose shares the order is about.
 * @param order The order.
 */
void ShowStockOrderWindow(Window *parent, CompanyID issuer, StockOrder order)
{
	if (!Company::IsValidID(issuer) || !Company::IsValidID(_local_company) || order >= StockOrder::End) return;
	CloseWindowById(WC_STOCK_ORDER, 0);
	new StockOrderWindow(_stock_order_desc, parent, issuer, order);
}
