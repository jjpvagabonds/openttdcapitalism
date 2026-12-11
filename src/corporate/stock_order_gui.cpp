/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file stock_order_gui.cpp The orders of the stock exchange in the order dialog (corporate_order_gui.h):
 * a company's capital actions on its own shares, trades in another company's shares and a merger.
 *
 * The accepted range comes from GetStock...Range(), the terms and consequences from Preview...()
 * (stock_func.h), which runs the exchange's own pricing on a copy of the market; capital orders and
 * mergers are priced on the company's last valuation (StockQueryBasis::LastValuation), so a refresh
 * walks no vehicles. Confirming posts the command with exactly the amount shown; the exchange prices it
 * again from the vehicles as they are, and the server checks it.
 */

#include "../stdafx.h"
#include "corporate_gui.h"
#include "corporate_order_gui.h"
#include "stock_cmd.h"
#include "stock_func.h"

#include "../command_func.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../strings_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/** What the dialog of one order shows. */
struct StockOrderText {
	StringID caption; ///< Caption, with the company as parameter.
	StringID confirm; ///< Label of the confirm button.
	StringID amount; ///< Label of the amount.
	CorporateAmountKind kind; ///< How the amount is entered.
};

/** The texts of every order, in #StockOrder order. */
static constexpr StockOrderText _stock_order_texts[] = {
	{STR_STOCK_ORDER_IPO_CAPTION, STR_STOCK_ORDER_IPO_CONFIRM, STR_STOCK_ORDER_AMOUNT_NEW_SHARES, CorporateAmountKind::Count},
	{STR_STOCK_ORDER_ISSUE_CAPTION, STR_STOCK_ORDER_ISSUE_CONFIRM, STR_STOCK_ORDER_AMOUNT_NEW_SHARES, CorporateAmountKind::Count},
	{STR_STOCK_ORDER_BUYBACK_CAPTION, STR_STOCK_ORDER_BUYBACK_CONFIRM, STR_STOCK_ORDER_AMOUNT_SHARES, CorporateAmountKind::Count},
	{STR_STOCK_ORDER_INJECT_CAPTION, STR_STOCK_ORDER_INJECT_CONFIRM, STR_STOCK_ORDER_AMOUNT_MONEY, CorporateAmountKind::Money},
	{STR_STOCK_ORDER_DIVIDEND_CAPTION, STR_STOCK_ORDER_DIVIDEND_CONFIRM, STR_STOCK_ORDER_AMOUNT_DIVIDEND, CorporateAmountKind::Price},
	{STR_STOCK_ORDER_BUY_CAPTION, STR_STOCK_ORDER_BUY_CONFIRM, STR_STOCK_ORDER_AMOUNT_SHARES, CorporateAmountKind::Count},
	{STR_STOCK_ORDER_SELL_CAPTION, STR_STOCK_ORDER_SELL_CONFIRM, STR_STOCK_ORDER_AMOUNT_SHARES, CorporateAmountKind::Count},
	{STR_STOCK_ORDER_MERGE_CAPTION, STR_STOCK_ORDER_MERGE_CONFIRM, STR_EMPTY, CorporateAmountKind::None},
};
static_assert(std::size(_stock_order_texts) == to_underlying(StockOrder::End));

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

/** An order of the stock exchange, placed by the local company. */
class StockCorporateOrder : public CorporateOrder {
	CompanyID issuer; ///< The company whose shares the order is about.
	CompanyID actor; ///< The company placing the order: the local company when the dialog opened.
	StockOrder order; ///< The order.
	const StockOrderText &text; ///< Its texts.
	int64_t amount = 0; ///< The amount last quoted.
	StockOrderPreview preview{}; ///< The quote and consequences of that amount.

public:
	/**
	 * Create the order.
	 * @param issuer The company whose shares the order is about.
	 * @param order The order.
	 */
	StockCorporateOrder(CompanyID issuer, StockOrder order) : issuer(issuer), actor(_local_company), order(order), text(_stock_order_texts[to_underlying(order)]) {}

	std::string GetCaption() const override { return GetString(this->text.caption, this->issuer); }
	std::string GetDescription() const override { return GetString(GetStockOrderDescription(this->order)); }
	std::string GetConfirmLabel() const override { return GetString(this->text.confirm); }
	CorporateAmountKind GetAmountKind() const override { return this->text.kind; }
	std::string GetAmountLabel() const override { return GetString(this->text.amount); }

	CorporateOrderRange GetRange() const override
	{
		StockRange range{0, 0};
		if (IsCapitalOrder(this->order)) {
			range = GetStockCapitalActionRange(this->issuer, GetOrderCapitalAction(this->order), StockQueryBasis::LastValuation);
		} else if (this->order == StockOrder::Buy) {
			range = GetStockTradeRange(this->actor, StockTradeAction::Buy, this->issuer);
		} else if (this->order == StockOrder::Sell) {
			range = GetStockTradeRange(this->actor, StockTradeAction::Sell, this->issuer);
		}
		CorporateOrderRange result{range.min, range.max};
		if (range.IsEmpty()) result.refusal = GetStockRefusalReason(range.refusal);
		return result;
	}

	int64_t GetDefaultAmount(const CorporateOrderRange &range) const override
	{
		/* A dividend opens at the current one, so the player changes it rather than types it. */
		if (this->order == StockOrder::Dividend) return GetStockQuote(this->issuer).dividend_per_share.base();
		return this->CorporateOrder::GetDefaultAmount(range);
	}

	std::string GetRangeText(const CorporateOrderRange &range) const override
	{
		if (range.IsEmpty()) return this->CorporateOrder::GetRangeText(range);
		switch (this->text.kind) {
			case CorporateAmountKind::Count: return GetString(STR_STOCK_ORDER_RANGE_SHARES, range.min, range.max);
			case CorporateAmountKind::Price: return GetString(STR_STOCK_ORDER_RANGE_DIVIDEND, GetStockPriceString(SharePrice{range.max}));
			default: return this->CorporateOrder::GetRangeText(range);
		}
	}

	CorporateOrderQuote Quote(int64_t amount, [[maybe_unused]] int invalidation) override
	{
		this->amount = amount;
		switch (this->order) {
			case StockOrder::Buy: this->preview = PreviewStockTrade(this->actor, StockTradeAction::Buy, this->issuer, ShareCount{amount}); break;
			case StockOrder::Sell: this->preview = PreviewStockTrade(this->actor, StockTradeAction::Sell, this->issuer, ShareCount{amount}); break;
			case StockOrder::Merge: this->preview = PreviewStockMerger(this->actor, this->issuer, StockQueryBasis::LastValuation); break;
			default: this->preview = PreviewStockCapitalAction(this->issuer, GetOrderCapitalAction(this->order), amount, StockQueryBasis::LastValuation); break;
		}
		CorporateOrderQuote quote;
		quote.allowed = this->preview.quote.IsAllowed();
		this->BuildTerms(quote.terms);
		this->BuildVerdict(quote);
		return quote;
	}

	bool Post(int64_t amount) const override
	{
		switch (this->order) {
			case StockOrder::Buy: return Command<CMD_STOCK_TRADE>::Post(STR_ERROR_STOCK_ACTION_FAILED, StockTradeAction::Buy, this->issuer, ShareCount{amount});
			case StockOrder::Sell: return Command<CMD_STOCK_TRADE>::Post(STR_ERROR_STOCK_ACTION_FAILED, StockTradeAction::Sell, this->issuer, ShareCount{amount});
			case StockOrder::Merge: return Command<CMD_STOCK_CONTROL>::Post(STR_ERROR_STOCK_ACTION_FAILED, StockControlAction::Merge, this->issuer);
			default: return Command<CMD_STOCK_CAPITAL>::Post(STR_ERROR_STOCK_ACTION_FAILED, GetOrderCapitalAction(this->order), amount);
		}
	}

	bool IsStillValid() const override
	{
		return this->actor == _local_company && Company::IsValidID(this->issuer) && Company::IsValidID(this->actor);
	}

private:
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

	/**
	 * Build the terms of the quote and the consequences of the order.
	 * @param t The terms to fill in.
	 */
	void BuildTerms(CorporateFigures &t) const
	{
		t.clear();
		const StockQuote &q = this->preview.quote;
		const StockOrderPreview &p = this->preview;
		auto add = [&t](StringID label, std::string value, TextColour colour = TC_WHITE) {
			t.push_back({GetString(label), std::move(value), colour});
		};
		const bool allowed = q.IsAllowed();
		const std::string na = GetCorporateNotApplicableString();
		if (!allowed && q.refusal != StockRefusal::NotEnoughCash && q.refusal != StockRefusal::DividendNotCovered) {
			/* Refused before it was priced: the labels say what the order would show, the values are unknown. */
			this->BuildTermLabels(t);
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
				const StockDividendCoverage coverage = GetStockDividendCoverage(this->issuer);
				add(STR_STOCK_ORDER_TERM_CURRENT_DIVIDEND, GetStockPriceString(current.dividend_per_share));
				add(STR_STOCK_ORDER_TERM_NEW_DIVIDEND, GetStockPriceString(q.price));
				add(STR_STOCK_ORDER_TERM_QUARTERLY_PAYOUT, GetCorporateMoneyString(q.value));
				add(STR_STOCK_ORDER_TERM_RETAINED, GetCorporateMoneyString(coverage.retained_earnings), coverage.retained_earnings < 0 ? TC_RED : TC_WHITE);
				add(STR_STOCK_ORDER_TERM_DISTRIBUTABLE, GetStockPriceString(coverage.by_profits), allowed ? TC_WHITE : TC_RED);
				add(STR_STOCK_ORDER_TERM_TO_FORTUNE, allowed ? GetCorporateMoneyString(p.founder_income) : na);
				add(STR_STOCK_ORDER_TERM_YIELD, allowed ? GetCorporatePercentString(p.dividend_yield) : na);
				const bool covered = this->amount <= coverage.by_cash.base();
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
				add(STR_STOCK_ORDER_TERM_NEXT_PRICE, GetStockPriceString(q.price_after));
				break;
			}

			case StockOrder::Merge:
				add(STR_STOCK_ORDER_TERM_BUYOUT_PRICE, GetStockPriceString(q.price));
				add(STR_STOCK_ORDER_TERM_SHARES_BOUGHT_OUT, GetCorporateSharesString(q.shares));
				add(STR_STOCK_ORDER_TERM_TOTAL_COST, GetCorporateMoneyString(q.value));
				add(STR_STOCK_ORDER_TERM_PAID_BY_TARGET, GetCorporateMoneyString(p.target_cash_used));
				add(STR_STOCK_ORDER_TERM_PAID_BY_YOU, GetCorporateMoneyString(p.acquirer_cash_needed), q.refusal == StockRefusal::NotEnoughCash ? TC_RED : TC_WHITE);
				add(STR_STOCK_ORDER_TERM_TO_FOUNDER, allowed ? GetCorporateMoneyString(p.founder_income) : na);
				add(STR_STOCK_ORDER_TERM_CASH_TAKEN_OVER, allowed ? GetCorporateMoneyString(p.inherited_cash) : na, p.inherited_cash < 0 ? TC_ORANGE : TC_WHITE);
				add(STR_STOCK_ORDER_TERM_LOAN_TAKEN_OVER, allowed ? GetCorporateMoneyString(p.inherited_loan) : na, p.inherited_loan > 0 ? TC_ORANGE : TC_WHITE);
				break;

			default: NOT_REACHED();
		}
	}

	/**
	 * Build the verdict: why the order is refused, or what to know before confirming.
	 * @param quote The quote to fill in.
	 */
	void BuildVerdict(CorporateOrderQuote &quote) const
	{
		const StockQuote &q = this->preview.quote;
		quote.verdict_colour = TC_RED;
		if (q.refusal == StockRefusal::NotEnoughCash) {
			quote.verdict = GetString(STR_STOCK_ORDER_VERDICT_CASH, this->order == StockOrder::Merge ? this->preview.acquirer_cash_needed : -q.cash);
			return;
		}
		if (q.refusal == StockRefusal::DividendNotCovered) {
			const StockDividendCoverage coverage = GetStockDividendCoverage(this->issuer);
			quote.verdict = GetString(STR_STOCK_ORDER_VERDICT_NOT_COVERED, std::max<Money>(coverage.retained_earnings, 0), GetStockPriceString(coverage.by_profits));
			return;
		}
		if (!q.IsAllowed()) {
			quote.verdict = GetString(STR_CORPORATE_ORDER_VERDICT_REFUSED, GetStockRefusalReason(q.refusal));
			return;
		}

		quote.verdict_colour = TC_BLACK;
		if (this->LosesFounderControl()) {
			quote.verdict = GetString(STR_STOCK_ORDER_VERDICT_FOUNDER_CONTROL, GetStockStakeThreshold(StakeLevel::Control).base() / BASIS_POINTS_PER_PERCENT);
			quote.verdict_colour = TC_ORANGE;
			return;
		}
		switch (this->order) {
			case StockOrder::Ipo: quote.verdict = GetString(STR_STOCK_ORDER_VERDICT_IPO); break;
			case StockOrder::Issue:
			case StockOrder::Buyback: quote.verdict = GetString(STR_STOCK_ORDER_VERDICT_COOLING_OFF, GetStockRefusalReason(StockRefusal::CapitalCoolingOff)); break;
			case StockOrder::Dividend: {
				const bool covered = this->amount <= GetStockDividendCoverage(this->issuer).by_cash.base();
				quote.verdict = GetString(covered ? STR_STOCK_ORDER_VERDICT_DIVIDEND : STR_STOCK_ORDER_VERDICT_DIVIDEND_UNCOVERED);
				if (!covered) quote.verdict_colour = TC_ORANGE;
				break;
			}
			case StockOrder::Buy: quote.verdict = GetString(STR_STOCK_ORDER_VERDICT_BUY); break;
			case StockOrder::Merge: quote.verdict = GetString(STR_STOCK_ORDER_VERDICT_MERGE, this->issuer); break;
			default: quote.verdict = GetString(STR_CORPORATE_ORDER_VERDICT_READY); break;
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

	/**
	 * Build the terms of an order refused before it was priced: its labels, without values.
	 * @param t The terms to fill in.
	 */
	void BuildTermLabels(CorporateFigures &t) const
	{
		static const std::array<std::vector<StringID>, to_underlying(StockOrder::End)> LABELS{{
			{STR_STOCK_ORDER_TERM_OFFER_PRICE, STR_STOCK_ORDER_TERM_NEW_SHARES, STR_STOCK_ORDER_TERM_PUBLIC_PAYS, STR_STOCK_ORDER_TERM_UNDERWRITING_FEE, STR_STOCK_ORDER_TERM_CASH_TO_COMPANY, STR_STOCK_ORDER_TERM_FOUNDER_AFTER},
			{STR_STOCK_ORDER_TERM_OFFER_PRICE, STR_STOCK_ORDER_TERM_NEW_SHARES, STR_STOCK_ORDER_TERM_PUBLIC_PAYS, STR_STOCK_ORDER_TERM_UNDERWRITING_FEE, STR_STOCK_ORDER_TERM_CASH_TO_COMPANY, STR_STOCK_ORDER_TERM_FOUNDER_AFTER},
			{STR_STOCK_ORDER_TERM_AVERAGE_PRICE, STR_STOCK_ORDER_TERM_SHARES, STR_STOCK_ORDER_TERM_VALUE, STR_STOCK_ORDER_TERM_BROKER_FEE, STR_STOCK_ORDER_TERM_COMPANY_PAYS, STR_STOCK_ORDER_TERM_FOUNDER_AFTER, STR_STOCK_ORDER_TERM_PRICE_AFTER},
			{STR_STOCK_ORDER_TERM_FROM_FORTUNE, STR_STOCK_ORDER_TERM_PRICE_PER_NEW_SHARE, STR_STOCK_ORDER_TERM_NEW_FOUNDER_SHARES, STR_STOCK_ORDER_TERM_FOUNDER_AFTER, STR_STOCK_ORDER_TERM_FORTUNE_AFTER},
			{STR_STOCK_ORDER_TERM_CURRENT_DIVIDEND, STR_STOCK_ORDER_TERM_NEW_DIVIDEND, STR_STOCK_ORDER_TERM_QUARTERLY_PAYOUT, STR_STOCK_ORDER_TERM_RETAINED, STR_STOCK_ORDER_TERM_DISTRIBUTABLE, STR_STOCK_ORDER_TERM_TO_FORTUNE, STR_STOCK_ORDER_TERM_YIELD, STR_STOCK_ORDER_TERM_COVERED},
			{STR_STOCK_ORDER_TERM_AVERAGE_PRICE, STR_STOCK_ORDER_TERM_SHARES, STR_STOCK_ORDER_TERM_VALUE, STR_STOCK_ORDER_TERM_BROKER_FEE, STR_STOCK_ORDER_TERM_TOTAL_COST, STR_STOCK_ORDER_TERM_STAKE_AFTER, STR_STOCK_ORDER_TERM_NEXT_PRICE},
			{STR_STOCK_ORDER_TERM_AVERAGE_PRICE, STR_STOCK_ORDER_TERM_SHARES, STR_STOCK_ORDER_TERM_VALUE, STR_STOCK_ORDER_TERM_BROKER_FEE, STR_STOCK_ORDER_TERM_YOU_RECEIVE, STR_STOCK_ORDER_TERM_STAKE_AFTER, STR_STOCK_ORDER_TERM_NEXT_PRICE},
			{STR_STOCK_ORDER_TERM_BUYOUT_PRICE, STR_STOCK_ORDER_TERM_SHARES_BOUGHT_OUT, STR_STOCK_ORDER_TERM_TOTAL_COST, STR_STOCK_ORDER_TERM_TO_FOUNDER, STR_STOCK_ORDER_TERM_CASH_TAKEN_OVER, STR_STOCK_ORDER_TERM_LOAN_TAKEN_OVER},
		}};
		t.clear();
		for (StringID label : LABELS[to_underlying(this->order)]) t.push_back({GetString(label), GetCorporateNotApplicableString()});
	}
};

/**
 * Open the order dialog for an order of the local company on the stock exchange, replacing any open one.
 * @param parent The window it is opened from; the dialog closes with it.
 * @param issuer The company whose shares the order is about.
 * @param order The order.
 */
void ShowStockOrderWindow(Window *parent, CompanyID issuer, StockOrder order)
{
	if (!Company::IsValidID(issuer) || !Company::IsValidID(_local_company) || order >= StockOrder::End) return;
	ShowCorporateOrderWindow(parent, std::make_unique<StockCorporateOrder>(issuer, order));
}
