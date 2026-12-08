/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file tender_order_gui.cpp The orders of tender offers in the order dialog (corporate_order_gui.h):
 * launch or raise an offer (the price, and as options the shares sought, the condition, the bank that
 * finances it and how much it lends), tender shares to an offer, take them back, withdraw an outbid offer.
 *
 * The price range comes from GetTenderBidRange(), the terms and consequences from PreviewTenderAction()
 * (the escrow, the fee, the financing and the bank's limit, the public's expected acceptance and the
 * bankers' range, the chance of success, the stake if it fills, the cost if it fails, the cash left) and
 * GetTenderHolderView(); refusals in words from GetTenderRefusalReason(). The preview executes the offer on
 * copies of the markets, so a mere day keeps the last quote.
 */

#include "../stdafx.h"
#include "bank_calc.h"
#include "bank_func.h"
#include "corporate_order_gui.h"
#include "deal_gui.h"
#include "tender_balance.h"
#include "tender_cmd.h"

#include "../command_func.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../strings_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/** Steps of the financing choice: none, a quarter, a half, three quarters or all of what the bank lends for the offer. */
static constexpr int TENDER_ORDER_BORROW_STEPS = 4;

/** The chance of success below which the dialog warns that the offer is more likely to fail. */
static constexpr BasisPoints TENDER_ORDER_EVEN_ODDS{BASIS_POINTS_FULL.base() / 2};

/** The options of a bid, in the order of its dropdowns. */
enum TenderBidOption : uint8_t {
	TBO_SHARES, ///< The shares sought.
	TBO_CONDITION, ///< The condition.
	TBO_LENDER, ///< The bank that finances the offer, or the bidder's own cash.
	TBO_BORROW, ///< How much of what the bank lends.
};

/** A launch or a raise of a tender offer, placed by the local company. The amount is the price. */
class TenderBidOrder : public CorporateOrder {
	CompanyID bidder; ///< The bidder: the local company when the dialog opened.
	CompanyID target; ///< The target.
	TenderAction action; ///< Launch or raise.
	uint32_t offer; ///< The offer raised; zero for a launch.
	int shares_choice = -1; ///< The choice of shares sought; -1 until the first range is known.
	int condition_choice = 0; ///< The choice of condition.
	int lender_choice = 0; ///< The choice of bank: 0 for the bidder's own cash.
	int borrow_choice = TENDER_ORDER_BORROW_STEPS; ///< The quarters of the bank's limit borrowed.
	Money borrow = 0; ///< What the last quote borrows.
	TenderPreview preview{}; ///< The last preview.
	bool quoted = false; ///< Whether #preview holds a quote.

	/**
	 * Check whether this is a raise.
	 * @return True for a raise.
	 */
	bool IsRaise() const { return this->action == TenderAction::Raise; }

	/**
	 * Get the range of the bid now.
	 * @return The range.
	 */
	TenderBidRange GetBidRange() const { return GetTenderBidRange(this->bidder, this->action, this->target, this->offer); }

	/**
	 * Get the numbers of shares the bid may seek: the fewest, then in steps of the smallest launch, the shares
	 * that give control, and every share there is.
	 * @param range The range.
	 * @return The choices, ascending.
	 */
	static std::vector<ShareCount> GetShareChoices(const TenderBidRange &range)
	{
		std::vector<ShareCount> choices;
		if (range.available <= 0) return choices;
		const ShareCount step = std::max(range.step, ShareCount{1});
		for (ShareCount shares = range.min_sought; shares < range.available; shares += step) choices.push_back(shares);
		if (range.control_shares > range.min_sought && range.control_shares < range.available) choices.push_back(range.control_shares);
		choices.push_back(range.available);
		std::ranges::sort(choices);
		const auto [first, last] = std::ranges::unique(choices);
		choices.erase(first, last);
		return choices;
	}

	/**
	 * Get the conditions a bid may name: none, more than the tender stake, control.
	 * @return The choices.
	 */
	static std::array<BasisPoints, 3> GetConditionChoices()
	{
		return {BasisPoints{0}, GetStockStakeThreshold(StakeLevel::Tender), GetStockStakeThreshold(StakeLevel::Control)};
	}

	/**
	 * Get the banks that may finance an offer: those that lend against shares; a raise keeps the bank of its launch.
	 * @param range The range (a raise: its offer).
	 * @return The banks; Lender::End stands for the bidder's own cash.
	 */
	std::vector<Lender> GetLenderChoices(const TenderBidRange &range) const
	{
		if (this->IsRaise() && range.offer.lender != Lender::End) return {range.offer.lender};
		std::vector<Lender> lenders{Lender::End};
		if (!IsBankingEnabled()) return lenders;
		for (Lender lender = Lender::CrownSavings; lender != Lender::End; lender = static_cast<Lender>(to_underlying(lender) + 1)) {
			if (GetLenderProfile(lender).collateral_advance > BASIS_POINTS_NONE) lenders.push_back(lender);
		}
		return lenders;
	}

	/**
	 * Get the shares sought as chosen.
	 * @param range The range.
	 * @return The shares.
	 */
	ShareCount GetShares(const TenderBidRange &range) const
	{
		const std::vector<ShareCount> choices = GetShareChoices(range);
		if (choices.empty()) return range.min_sought;
		return choices[std::clamp<int>(this->shares_choice, 0, static_cast<int>(choices.size()) - 1)];
	}

	/**
	 * Get the bank as chosen.
	 * @param range The range.
	 * @return The bank; Lender::End for the bidder's own cash.
	 */
	Lender GetLender(const TenderBidRange &range) const
	{
		const std::vector<Lender> lenders = this->GetLenderChoices(range);
		return lenders[std::clamp<int>(this->lender_choice, 0, static_cast<int>(lenders.size()) - 1)];
	}

	/**
	 * Make the request of a price with the choices made, without financing.
	 * @param range The range.
	 * @param price The price.
	 * @return The request.
	 */
	TenderRequest MakeRequest(const TenderBidRange &range, SharePrice price) const
	{
		TenderRequest request;
		request.action = this->action;
		request.offer = this->offer;
		request.target = this->target;
		request.price = price;
		request.shares = this->GetShares(range);
		request.condition = GetConditionChoices()[std::clamp<int>(this->condition_choice, 0, 2)];
		request.lender = this->GetLender(range);
		return request;
	}

public:
	/**
	 * Create the order.
	 * @param bidder The bidder.
	 * @param target The target.
	 * @param action Launch or raise.
	 * @param offer The offer raised.
	 */
	TenderBidOrder(CompanyID bidder, CompanyID target, TenderAction action, uint32_t offer) : bidder(bidder), target(target), action(action), offer(offer)
	{
		const TenderBidRange range = this->GetBidRange();
		const std::vector<ShareCount> shares = GetShareChoices(range);
		/* A launch opens on control (or every share there is when control is out of reach); a raise on its own terms. */
		const ShareCount wanted = this->IsRaise() ? range.offer.sought : (range.control_shares > 0 && range.control_shares <= range.available ? range.control_shares : range.available);
		this->shares_choice = 0;
		for (size_t i = 0; i < shares.size(); i++) {
			if (shares[i] <= wanted) this->shares_choice = static_cast<int>(i);
		}
		const std::array<BasisPoints, 3> conditions = GetConditionChoices();
		this->condition_choice = 0;
		const BasisPoints condition = this->IsRaise() ? range.offer.condition : GetStockStakeThreshold(StakeLevel::Control);
		for (size_t i = 0; i < conditions.size(); i++) {
			if (conditions[i] <= condition && conditions[i] < range.max_stake) this->condition_choice = static_cast<int>(i);
		}
		this->borrow_choice = this->IsRaise() ? 0 : TENDER_ORDER_BORROW_STEPS;
	}

	std::string GetCaption() const override { return GetString(this->IsRaise() ? STR_TENDER_ORDER_RAISE_CAPTION : STR_TENDER_ORDER_LAUNCH_CAPTION, this->target); }
	std::string GetConfirmLabel() const override { return GetString(this->IsRaise() ? STR_TENDER_ORDER_RAISE_CONFIRM : STR_TENDER_ORDER_LAUNCH_CONFIRM); }
	CorporateAmountKind GetAmountKind() const override { return CorporateAmountKind::Price; }
	std::string GetAmountLabel() const override { return GetString(STR_TENDER_ORDER_PRICE); }

	std::string GetDescription() const override
	{
		if (this->IsRaise()) return GetString(STR_TENDER_ORDER_RAISE_DESCRIPTION, TENDER_MIN_STEP.base() / BASIS_POINTS_PER_PERCENT, TENDER_MAX_RAISES);
		return GetString(STR_TENDER_ORDER_LAUNCH_DESCRIPTION, TENDER_MIN_PREMIUM.base() / BASIS_POINTS_PER_PERCENT, GetCorporateMonthsString(TENDER_OFFER_MONTHS),
				GetCorporatePercentString(TENDER_ADVISER_FEE), GetCorporatePercentString(TENDER_FAILURE_COST), GetCorporateMonthsString(TENDER_COOLDOWN_MONTHS));
	}

	CorporateOrderRange GetRange() const override
	{
		const TenderBidRange range = this->GetBidRange();
		CorporateOrderRange result{range.min_price.base(), range.full_price.base()};
		if (range.refusal != TenderRefusal::None) {
			result = {1, 0};
			result.refusal = GetTenderRefusalReason(range.refusal);
		}
		return result;
	}

	int64_t GetDefaultAmount(const CorporateOrderRange &range) const override
	{
		/* The lowest price allowed; a raise opens on the lowest higher price. */
		if (this->IsRaise()) return std::min(this->GetBidRange().raise_price.base(), std::max(range.max, range.min));
		return range.min;
	}

	std::string GetRangeText(const CorporateOrderRange &range) const override
	{
		if (range.IsEmpty()) return this->CorporateOrder::GetRangeText(range);
		return GetString(STR_TENDER_ORDER_RANGE, GetStockPriceString(SharePrice{range.min}), GetStockPriceString(SharePrice{range.max}));
	}

	std::vector<CorporateOrderOption> GetOptions() const override
	{
		const TenderBidRange range = this->GetBidRange();
		if (range.refusal != TenderRefusal::None) return {};
		std::vector<CorporateOrderOption> options(4);

		CorporateOrderOption &shares = options[TBO_SHARES];
		shares.label = GetString(STR_TENDER_ORDER_SHARES);
		shares.tooltip = GetString(STR_TENDER_ORDER_SHARES_TOOLTIP, range.available.base(), GetCorporatePercentString(range.stake_now));
		for (ShareCount choice : GetShareChoices(range)) {
			const BasisPoints stake = GetStockStakeShare(range.held + choice, range.total_shares);
			const StringID text = choice == range.available ? STR_TENDER_ORDER_SHARES_ALL : (choice == range.control_shares ? STR_TENDER_ORDER_SHARES_CONTROL : STR_TENDER_ORDER_SHARES_CHOICE);
			shares.choices.push_back(GetString(text, choice.base(), GetCorporatePercentString(stake)));
		}
		shares.selected = this->shares_choice;

		CorporateOrderOption &condition = options[TBO_CONDITION];
		condition.label = GetString(STR_TENDER_ORDER_CONDITION);
		condition.tooltip = GetString(STR_TENDER_ORDER_CONDITION_TOOLTIP, GetCorporatePercentString(range.max_stake));
		for (BasisPoints choice : GetConditionChoices()) condition.choices.push_back(GetTenderConditionText(choice));
		condition.selected = this->condition_choice;

		CorporateOrderOption &lender = options[TBO_LENDER];
		lender.label = GetString(STR_TENDER_ORDER_FINANCING);
		lender.tooltip = GetString(STR_TENDER_ORDER_FINANCING_TOOLTIP);
		for (Lender choice : this->GetLenderChoices(range)) {
			lender.choices.push_back(choice == Lender::End ? GetString(STR_TENDER_ORDER_FINANCING_CASH) : GetString(STR_TENDER_ORDER_FINANCING_BANK, GetLenderNameString(choice)));
		}
		lender.selected = this->lender_choice;

		CorporateOrderOption &borrow = options[TBO_BORROW];
		borrow.label = GetString(STR_TENDER_ORDER_BORROW);
		borrow.tooltip = GetString(STR_TENDER_ORDER_BORROW_TOOLTIP);
		if (this->GetLender(range) == Lender::End) {
			borrow.choices.push_back(GetString(STR_TENDER_ORDER_BORROW_NONE));
			borrow.selected = 0;
		} else {
			for (int step = 0; step <= TENDER_ORDER_BORROW_STEPS; step++) {
				const BasisPoints part{static_cast<int32_t>(BASIS_POINTS_FULL.base() * step / TENDER_ORDER_BORROW_STEPS)};
				borrow.choices.push_back(step == 0 ? GetString(STR_TENDER_ORDER_BORROW_NONE) : GetString(STR_TENDER_ORDER_BORROW_PART, GetCorporatePercentString(part)));
			}
			borrow.selected = this->borrow_choice;
		}
		return options;
	}

	void SelectOption(size_t option, int choice) override
	{
		switch (option) {
			case TBO_SHARES: this->shares_choice = choice; break;
			case TBO_CONDITION: this->condition_choice = choice; break;
			case TBO_LENDER:
				this->lender_choice = choice;
				if (choice != 0 && this->borrow_choice == 0) this->borrow_choice = TENDER_ORDER_BORROW_STEPS;
				break;
			case TBO_BORROW: this->borrow_choice = choice; break;
			default: break;
		}
	}

	CorporateOrderQuote Quote(int64_t amount, int invalidation) override
	{
		/* The preview executes the offer on copies of the markets: a mere day keeps the last one. */
		if (invalidation != CI_DAY || !this->quoted) {
			const TenderBidRange range = this->GetBidRange();
			TenderRequest request = this->MakeRequest(range, SharePrice{amount});
			this->borrow = 0;
			if (request.lender != Lender::End) {
				/* What the bank lends for this offer, then the part of it chosen, never more than the escrow added. */
				const TenderQuote limit = QuoteTenderAction(this->bidder, request);
				const Money most = std::min(limit.borrow_limit, limit.escrow_added);
				this->borrow = MulDivSaturating(std::max<Money>(most, 0).base(), std::clamp(this->borrow_choice, 0, TENDER_ORDER_BORROW_STEPS), TENDER_ORDER_BORROW_STEPS, Rounding::Down);
				request.borrow = this->borrow;
			}
			this->preview = PreviewTenderAction(this->bidder, request);
			this->quoted = true;
		}
		return this->BuildQuote();
	}

	bool Post(int64_t amount) const override
	{
		const TenderBidRange range = this->GetBidRange();
		const TenderRequest request = this->MakeRequest(range, SharePrice{amount});
		return Command<CMD_TENDER_OFFER>::Post(STR_ERROR_TENDER_ACTION_FAILED, this->action, this->offer, this->target, request.price, request.shares, request.condition, request.lender, this->borrow);
	}

	bool IsStillValid() const override
	{
		return this->bidder == _local_company && Company::IsValidID(this->bidder) && Company::IsValidID(this->target);
	}

private:
	/**
	 * Turn the last preview into the dialog's terms and verdict.
	 * @return The quote.
	 */
	CorporateOrderQuote BuildQuote() const
	{
		const TenderPreview &p = this->preview;
		const TenderQuote &q = p.quote;
		CorporateOrderQuote quote;
		quote.allowed = q.IsAllowed();
		const bool priced = quote.allowed || q.refusal == TenderRefusal::NotEnoughCash || q.refusal == TenderRefusal::FinancingRefused;
		const std::string na = GetCorporateNotApplicableString();
		auto add = [&quote](StringID label, std::string value, TextColour colour = TC_WHITE) { quote.terms.push_back({GetString(label), std::move(value), colour}); };
		auto money = [&](Money value) { return priced ? GetCorporateMoneyString(value) : na; };
		const TenderBidRange range = this->GetBidRange();

		add(STR_TENDER_TERM_MARKET, range.market_price > 0 ? GetString(STR_TENDER_TERM_MARKET_VALUE, GetStockPriceString(range.market_price), GetStockPriceString(range.fair_value)) : na);
		add(STR_TENDER_TERM_PREMIUM, quote.allowed ? GetString(STR_TENDER_TERM_PREMIUM_VALUE, GetCorporateChangeString(p.premium_market), GetCorporateChangeString(p.premium_fair)) : na);
		add(STR_TENDER_TERM_SHARES, q.shares > 0 ? GetString(STR_TENDER_TERM_SHARES_VALUE, q.shares.base(), GetCorporatePercentString(GetStockStakeShare(q.shares, range.total_shares))) : na);
		add(STR_TENDER_TERM_ESCROW, money(q.consideration));
		add(STR_TENDER_TERM_FEE, money(q.fee));
		add(STR_TENDER_TERM_BORROWED, priced && this->borrow > 0 ? GetString(STR_TENDER_TERM_BORROWED_VALUE, this->borrow, q.borrow_limit) : (priced ? GetString(STR_TENDER_TERM_BORROWED_NONE) : na));
		add(STR_TENDER_TERM_CASH_NEEDED, money(q.cash_needed), q.refusal == TenderRefusal::NotEnoughCash ? TC_RED : TC_WHITE);
		add(STR_TENDER_TERM_CASH, quote.allowed ? GetChangeText(GetCorporateMoneyString(q.cash_available), GetCorporateMoneyString(p.cash_after)) : money(q.cash_available));
		add(STR_TENDER_TERM_STAKE, quote.allowed ? GetChangeText(GetCorporatePercentString(p.stake_before), GetCorporatePercentString(p.stake_if_filled)) : na,
				quote.allowed && p.stake_if_filled > GetStockStakeThreshold(StakeLevel::Control) ? TC_GREEN : TC_WHITE);
		add(STR_TENDER_TERM_ACCEPTANCE, quote.allowed ? GetString(STR_TENDER_TERM_ACCEPTANCE_VALUE, GetCorporatePercentString(p.acceptance.expected), GetCorporatePercentString(p.acceptance.low), GetCorporatePercentString(p.acceptance.high)) : na);
		add(STR_TENDER_TERM_CHANCE, quote.allowed ? GetCorporatePercentString(p.success_chance) : na, quote.allowed && p.success_chance < TENDER_ORDER_EVEN_ODDS ? TC_ORANGE : TC_WHITE);
		add(STR_TENDER_TERM_CLOSES, priced && q.closes > 0 ? GetCorporateDateString(q.closes) : na);
		add(STR_TENDER_TERM_IF_FAILS, priced ? GetString(STR_TENDER_TERM_IF_FAILS_VALUE, q.failure_cost, GetCorporateMonthsString(TENDER_COOLDOWN_MONTHS)) : na);
		add(STR_TENDER_TERM_PRICE_AFTER, quote.allowed ? GetStockPriceString(p.quoted_price_after) : na);

		quote.verdict_colour = TC_RED;
		if (!quote.allowed) {
			quote.verdict = GetString(STR_CORPORATE_ORDER_VERDICT_REFUSED, GetTenderRefusalReason(q.refusal, q.bank_refusal, this->GetLender(range)));
			return quote;
		}
		quote.verdict_colour = TC_BLACK;
		if (p.success_chance < TENDER_ORDER_EVEN_ODDS) {
			quote.verdict = GetString(STR_TENDER_ORDER_VERDICT_UNLIKELY, GetCorporatePercentString(p.success_chance));
			quote.verdict_colour = TC_ORANGE;
			return quote;
		}
		quote.verdict = GetString(this->IsRaise() ? STR_TENDER_ORDER_VERDICT_RAISE : STR_TENDER_ORDER_VERDICT_LAUNCH, GetCorporateDateString(q.closes));
		return quote;
	}
};

/** Tendering shares to an offer, or taking them back, placed by the local company. */
class TenderHolderOrder : public CorporateOrder {
	CompanyID holder; ///< The holder: the local company when the dialog opened.
	CompanyID target; ///< The target.
	TenderAction action; ///< Tender or untender.
	uint32_t offer; ///< The offer.

	/**
	 * Check whether this tenders shares.
	 * @return True for a tender, false for taking back.
	 */
	bool IsTender() const { return this->action == TenderAction::Tender; }

	/**
	 * Find the offer as the holder sees it.
	 * @return The offer, if it is still open.
	 */
	std::optional<TenderOfferInfo> GetOffer() const
	{
		for (const TenderOfferInfo &info : GetTenderOffers(this->holder)) {
			if (info.offer.id == this->offer) return info;
		}
		return std::nullopt;
	}

public:
	/**
	 * Create the order.
	 * @param holder The holder.
	 * @param target The target.
	 * @param action Tender or untender.
	 * @param offer The offer.
	 */
	TenderHolderOrder(CompanyID holder, CompanyID target, TenderAction action, uint32_t offer) : holder(holder), target(target), action(action), offer(offer) {}

	std::string GetCaption() const override { return GetString(this->IsTender() ? STR_TENDER_ORDER_TENDER_CAPTION : STR_TENDER_ORDER_UNTENDER_CAPTION, this->target); }
	std::string GetConfirmLabel() const override { return GetString(this->IsTender() ? STR_TENDER_ORDER_TENDER_CONFIRM : STR_TENDER_ORDER_UNTENDER_CONFIRM); }
	CorporateAmountKind GetAmountKind() const override { return this->IsTender() ? CorporateAmountKind::Count : CorporateAmountKind::None; }
	std::string GetAmountLabel() const override { return GetString(STR_TENDER_ORDER_TENDER_SHARES); }

	std::string GetDescription() const override
	{
		const std::optional<TenderOfferInfo> info = this->GetOffer();
		if (!info.has_value()) return {};
		return GetString(this->IsTender() ? STR_TENDER_ORDER_TENDER_DESCRIPTION : STR_TENDER_ORDER_UNTENDER_DESCRIPTION, GetCorporateCompanyName(info->offer.bidder), GetStockPriceString(info->offer.price),
				GetCorporateDateString(info->offer.closes));
	}

	CorporateOrderRange GetRange() const override
	{
		if (!this->IsTender()) return {0, 0};
		const TenderHolderView view = GetTenderHolderView(this->holder, this->offer);
		CorporateOrderRange range{1, view.free.base()};
		if (view.refusal != TenderRefusal::None || view.free <= 0) {
			range = {1, 0};
			range.refusal = GetTenderRefusalReason(view.refusal != TenderRefusal::None ? view.refusal : TenderRefusal::NoShares);
		}
		return range;
	}

	int64_t GetDefaultAmount(const CorporateOrderRange &range) const override
	{
		/* Every free share: a holder who tenders, tenders what it may. */
		return std::max(range.max, range.min);
	}

	CorporateOrderQuote Quote(int64_t amount, [[maybe_unused]] int invalidation) override
	{
		TenderRequest request;
		request.action = this->action;
		request.offer = this->offer;
		request.shares = ShareCount{this->IsTender() ? amount : 0};
		const TenderPreview preview = PreviewTenderAction(this->holder, request);
		const TenderHolderView view = GetTenderHolderView(this->holder, this->offer);
		CorporateOrderQuote quote;
		quote.allowed = preview.quote.IsAllowed();
		const std::string na = GetCorporateNotApplicableString();
		auto add = [&quote](StringID label, std::string value, TextColour colour = TC_WHITE) { quote.terms.push_back({GetString(label), std::move(value), colour}); };
		add(STR_TENDER_TERM_OFFER_PRICE, GetStockPriceString(view.price));
		add(STR_TENDER_TERM_MARKET_WITHOUT, GetStockPriceString(view.market_price));
		add(STR_TENDER_TERM_HELD, GetString(STR_TENDER_TERM_HELD_VALUE, view.held.base(), view.pledged.base()));
		add(STR_TENDER_TERM_TENDERED, this->IsTender() ? GetChangeText(GetCorporateSharesString(view.tendered), GetCorporateSharesString(ShareCount{amount})) : GetChangeText(GetCorporateSharesString(view.tendered), GetCorporateSharesString(ShareCount{0})));
		const bool tendering = this->IsTender() && quote.allowed;
		add(STR_TENDER_PANEL_IF_ALL_BOUGHT, tendering ? GetCorporateMoneyString(preview.proceeds_if_filled) : na);
		add(STR_TENDER_PANEL_EXPECTED, tendering ? GetString(STR_TENDER_PANEL_EXPECTED_VALUE, preview.expected_proceeds, GetCorporatePercentString(preview.fill_ratio)) : na);
		add(STR_TENDER_PANEL_CHANCE, quote.allowed ? GetCorporatePercentString(preview.success_chance) : GetCorporatePercentString(view.success_chance));

		if (!quote.allowed) {
			quote.verdict = GetString(STR_CORPORATE_ORDER_VERDICT_REFUSED, GetTenderRefusalReason(preview.quote.refusal));
			quote.verdict_colour = TC_RED;
			return quote;
		}
		quote.verdict = GetString(this->IsTender() ? STR_TENDER_ORDER_VERDICT_TENDER : STR_TENDER_ORDER_VERDICT_UNTENDER);
		return quote;
	}

	bool Post(int64_t amount) const override
	{
		return Command<CMD_TENDER_OFFER>::Post(STR_ERROR_TENDER_ACTION_FAILED, this->action, this->offer, this->target, SharePrice{0}, ShareCount{this->IsTender() ? amount : 0}, BasisPoints{0}, Lender::End, Money{0});
	}

	bool IsStillValid() const override
	{
		return this->holder == _local_company && Company::IsValidID(this->holder) && Company::IsValidID(this->target) && this->GetOffer().has_value();
	}
};

/** Withdrawing an outbid offer, placed by the local company. */
class TenderWithdrawOrder : public CorporateOrder {
	CompanyID bidder; ///< The bidder: the local company when the dialog opened.
	CompanyID target; ///< The target.
	uint32_t offer; ///< The offer.

public:
	/**
	 * Create the order.
	 * @param bidder The bidder.
	 * @param target The target.
	 * @param offer The offer.
	 */
	TenderWithdrawOrder(CompanyID bidder, CompanyID target, uint32_t offer) : bidder(bidder), target(target), offer(offer) {}

	std::string GetCaption() const override { return GetString(STR_TENDER_ORDER_WITHDRAW_CAPTION, this->target); }
	std::string GetConfirmLabel() const override { return GetString(STR_TENDER_ORDER_WITHDRAW_CONFIRM); }
	CorporateAmountKind GetAmountKind() const override { return CorporateAmountKind::None; }
	std::string GetDescription() const override { return GetString(STR_TENDER_ORDER_WITHDRAW_DESCRIPTION, GetCorporateMonthsString(TENDER_COOLDOWN_MONTHS)); }
	CorporateOrderRange GetRange() const override { return {0, 0}; }

	CorporateOrderQuote Quote([[maybe_unused]] int64_t amount, [[maybe_unused]] int invalidation) override
	{
		TenderRequest request;
		request.action = TenderAction::Withdraw;
		request.offer = this->offer;
		const TenderQuote q = QuoteTenderAction(this->bidder, request);
		CorporateOrderQuote quote;
		quote.allowed = q.IsAllowed();
		quote.terms.push_back({GetString(STR_TENDER_TERM_IF_FAILS), q.IsAllowed() ? GetString(STR_TENDER_TERM_IF_FAILS_VALUE, q.failure_cost, GetCorporateMonthsString(TENDER_COOLDOWN_MONTHS)) : GetCorporateNotApplicableString()});
		if (!quote.allowed) {
			quote.verdict = GetString(STR_CORPORATE_ORDER_VERDICT_REFUSED, GetTenderRefusalReason(q.refusal));
			quote.verdict_colour = TC_RED;
			return quote;
		}
		quote.verdict = GetString(STR_TENDER_ORDER_VERDICT_WITHDRAW);
		quote.verdict_colour = TC_ORANGE;
		return quote;
	}

	bool Post([[maybe_unused]] int64_t amount) const override
	{
		return Command<CMD_TENDER_OFFER>::Post(STR_ERROR_TENDER_ACTION_FAILED, TenderAction::Withdraw, this->offer, this->target, SharePrice{0}, ShareCount{0}, BasisPoints{0}, Lender::End, Money{0});
	}

	bool IsStillValid() const override
	{
		return this->bidder == _local_company && Company::IsValidID(this->bidder) && Company::IsValidID(this->target);
	}
};

/**
 * Open the order dialog of a tender action of the local company.
 * @param parent The window it is opened from; the dialog closes with it.
 * @param target The target.
 * @param action The action.
 * @param offer The offer (raise, tender, untender, withdraw).
 */
void ShowTenderOrderWindow(Window *parent, CompanyID target, TenderAction action, uint32_t offer)
{
	const CompanyID company = _local_company;
	if (!Company::IsValidID(company) || !Company::IsValidID(target)) return;
	switch (action) {
		case TenderAction::Launch:
		case TenderAction::Raise:
			ShowCorporateOrderWindow(parent, std::make_unique<TenderBidOrder>(company, target, action, offer));
			break;
		case TenderAction::Tender:
		case TenderAction::Untender:
			ShowCorporateOrderWindow(parent, std::make_unique<TenderHolderOrder>(company, target, action, offer));
			break;
		case TenderAction::Withdraw:
			ShowCorporateOrderWindow(parent, std::make_unique<TenderWithdrawOrder>(company, target, offer));
			break;
		default:
			break;
	}
}
