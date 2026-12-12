/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file tender_panel_gui.cpp The tender panel of the shares window: while an offer for the company is open,
 * the contest in words (the best offer, its premium, the public's expected acceptance, the chance, the
 * close), the offers side by side, and what they mean to the viewer — its holding and what tendering
 * brings, its own offer, or, for the target's owner, what each defence costs now and what it achieves.
 * Everything comes from GetTenderOffers(), GetTenderHolderView(), GetTenderDefenceCosts() and the quotes.
 */

#include "../stdafx.h"
#include "bank_func.h"
#include "deal_gui.h"
#include "stock_func.h"
#include "tender_balance.h"

#include "../company_base.h"
#include "../strings_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Describe an offer's condition: "more than 50.00% (control)", "more than 25.00%" or "none".
 * @param condition The condition.
 * @return The text.
 */
std::string GetTenderConditionText(BasisPoints condition)
{
	if (condition <= 0) return GetString(STR_TENDER_CONDITION_NONE);
	if (condition == GetStockStakeThreshold(StakeLevel::Control)) return GetString(STR_TENDER_CONDITION_CONTROL, GetCorporatePercentString(condition));
	return GetString(STR_TENDER_CONDITION_STAKE, GetCorporatePercentString(condition));
}

/**
 * Describe how an offer ended, for the record of recent takeovers.
 * @param result The result.
 * @return The text, e.g. "bought 2,500 shares for £30,000; holds 52.00%".
 */
std::string GetTenderOutcomeText(const TenderResult &result)
{
	switch (result.kind) {
		case TenderEventKind::Succeeded: return GetString(STR_TENDER_OUTCOME_SUCCEEDED, result.bought.base(), result.amount, GetCorporatePercentString(result.stake_after));
		case TenderEventKind::ConditionFailed: return GetString(STR_TENDER_OUTCOME_FAILED, result.tendered.base(), GetCorporatePercentString(result.condition));
		case TenderEventKind::Outbid: return GetString(STR_TENDER_OUTCOME_OUTBID);
		case TenderEventKind::Withdrawn: return GetString(STR_TENDER_OUTCOME_WITHDRAWN);
		default: return GetString(STR_TENDER_OUTCOME_VOID);
	}
}

/**
 * Get a refusal of the exchange as the reason a button shows.
 * @param refusal The refusal.
 * @return The sentence, or empty for none.
 */
static std::string GetTenderRefusalText(TenderRefusal refusal)
{
	return refusal == TenderRefusal::None ? std::string{} : GetTenderRefusalReason(refusal);
}

/**
 * Add the sentences of the contest: the best offer and how it stands.
 * @param view The view.
 * @param offers The open offers for the company, best first.
 */
static void AddTenderContestText(SharesTenderView &view, const std::vector<TenderOfferInfo> &offers)
{
	const TenderOfferInfo &best = offers.front();
	const TenderOffer &o = best.offer;
	std::string text = view.owner ? GetString(STR_TENDER_PANEL_HEADLINE_OWN, GetCorporateCompanyName(o.bidder), GetStockPriceString(o.price), GetCorporatePercentString(best.premium_market), o.sought.base(),
			GetTenderConditionText(o.condition), GetCorporateDateString(o.closes)) : GetString(STR_TENDER_PANEL_HEADLINE, GetCorporateCompanyName(o.bidder), GetStockPriceString(o.price), view.company,
			GetCorporatePercentString(best.premium_market), o.sought.base(), GetTenderConditionText(o.condition), GetCorporateDateString(o.closes));
	if (offers.size() > 1) text = GetString(STR_BANKING_JOIN, text, GetString(STR_TENDER_PANEL_CONTESTED, static_cast<uint>(offers.size() - 1)));
	view.summary.AddText(std::move(text), view.owner ? TC_RED : TC_ORANGE);
	view.summary.AddText(GetString(STR_TENDER_PANEL_STANDING, GetCorporatePercentString(best.acceptance.expected), GetCorporatePercentString(best.acceptance.low),
			GetCorporatePercentString(best.acceptance.high), best.companies_tendered.base(), GetCorporatePercentString(best.success_chance), GetStockPriceString(best.quoted_price),
			GetStockPriceString(best.market_price)));
}

/**
 * Build the table of the offers: bidder, price, premium, shares sought, condition, the bidder's stake if it
 * fills, the chance, and what the viewer tendered to each (a column only a company that may hold the shares
 * gets: not a spectator, not the target itself).
 * @param view The view.
 * @param offers The open offers for the company, best first.
 */
static void BuildTenderOfferTable(SharesTenderView &view, const std::vector<TenderOfferInfo> &offers)
{
	CorporateTable &table = view.offers;
	const bool may_tender = Company::IsValidID(view.viewer) && !view.owner;
	table.headers = {GetString(STR_TENDER_PANEL_COLUMN_BIDDER), GetString(STR_TENDER_PANEL_COLUMN_PRICE), GetString(STR_TENDER_PANEL_COLUMN_PREMIUM), GetString(STR_TENDER_PANEL_COLUMN_SOUGHT),
			GetString(STR_TENDER_PANEL_COLUMN_CONDITION), GetString(STR_TENDER_PANEL_COLUMN_IF_FILLED), GetString(STR_TENDER_PANEL_COLUMN_CHANCE)};
	if (may_tender) table.headers.push_back(GetString(STR_TENDER_PANEL_COLUMN_YOURS));
	for (const TenderOfferInfo &info : offers) {
		const TenderOffer &o = info.offer;
		const bool own = o.bidder == view.viewer;
		std::vector<CorporateCell> row{
			{GetString(own ? STR_TENDER_PANEL_BIDDER_YOU : STR_TENDER_PANEL_BIDDER, GetCorporateCompanyName(o.bidder), info.raises_left), own ? TC_WHITE : TC_GOLD},
			{GetStockPriceString(o.price), info.best ? TC_WHITE : TC_GREY},
			{GetCorporateChangeString(info.premium_market)},
			{GetCorporateSharesString(o.sought)},
			{o.condition > 0 ? GetCorporatePercentString(o.condition) : GetString(STR_TENDER_CONDITION_NONE)},
			{GetCorporatePercentString(info.stake_if_filled), info.stake_if_filled > GetStockStakeThreshold(StakeLevel::Control) ? TC_ORANGE : TC_WHITE},
			{GetCorporatePercentString(info.success_chance)},
		};
		if (may_tender) row.push_back({info.viewer_held > 0 ? GetCorporateSharesString(info.viewer_tendered) : GetCorporateNotApplicableString()});
		table.AddRow(std::move(row));
		view.offer_ids.push_back(o.id);
		if (Company::IsValidID(o.bidder)) view.chart_lines.push_back({o.price, Company::Get(o.bidder)->colour});
		if (own) view.own_offer = o.id;
	}
}

/**
 * Add what the selected offer means to a holder of the target's shares: what it holds, what is pledged,
 * what it tendered, and what tendering brings against what the shares fetch if the offer fails.
 * @param view The view.
 * @param info The selected offer.
 */
static void AddTenderHolderText(SharesTenderView &view, const TenderOfferInfo &info)
{
	const TenderHolderView holder = GetTenderHolderView(view.viewer, info.offer.id);
	if (holder.held <= 0) {
		view.position.AddText(GetString(STR_TENDER_PANEL_NOT_HOLDER, view.company));
		return;
	}
	view.position.AddText(GetString(STR_TENDER_PANEL_HOLDER, holder.held.base(), holder.pledged.base(), holder.tendered.base(), GetCorporateCompanyName(info.offer.bidder)));
	CorporateFigures figures;
	figures.push_back({GetString(STR_TENDER_PANEL_FREE), GetCorporateSharesString(holder.free)});
	figures.push_back({GetString(STR_TENDER_PANEL_IF_ALL_BOUGHT), GetCorporateMoneyString(holder.proceeds_if_filled)});
	figures.push_back({GetString(STR_TENDER_PANEL_EXPECTED), GetString(STR_TENDER_PANEL_EXPECTED_VALUE, holder.expected_proceeds, GetCorporatePercentString(holder.fill_ratio))});
	figures.push_back({GetString(STR_TENDER_PANEL_AT_MARKET), GetCorporateMoneyString(holder.market_value)});
	figures.push_back({GetString(STR_TENDER_PANEL_CHANCE), GetCorporatePercentString(holder.success_chance)});
	view.position.AddFigures(std::move(figures));
}

/**
 * Add what the viewer's own offer stands at: its escrow and financing, what failing costs, the raises left.
 * @param view The view.
 * @param info The viewer's offer.
 */
static void AddTenderBidderText(SharesTenderView &view, const TenderOfferInfo &info)
{
	const TenderOffer &o = info.offer;
	CorporateFigures figures;
	figures.push_back({GetString(STR_TENDER_PANEL_ESCROW), GetCorporateMoneyString(o.escrow)});
	figures.push_back({GetString(STR_TENDER_PANEL_BORROWED), o.lender == Lender::End ? GetString(STR_TENDER_PANEL_OWN_CASH) : GetString(STR_TENDER_PANEL_BORROWED_FROM, o.borrowed, GetLenderNameString(o.lender))});
	figures.push_back({GetString(STR_TENDER_PANEL_STAKE), GetChangeText(GetCorporatePercentString(info.bidder_stake), GetCorporatePercentString(info.stake_if_filled))});
	figures.push_back({GetString(STR_TENDER_PANEL_IF_FAILS), GetString(STR_TENDER_PANEL_IF_FAILS_VALUE, info.failure_cost, GetCorporateMonthsString(TENDER_COOLDOWN_MONTHS))});
	figures.push_back({GetString(STR_TENDER_PANEL_RAISES), GetString(STR_JUST_INT, info.raises_left)});
	view.position.AddText(GetString(info.best ? STR_TENDER_PANEL_YOUR_OFFER_BEST : STR_TENDER_PANEL_YOUR_OFFER_OUTBID), info.best ? TC_BLACK : TC_ORANGE);
	view.position.AddFigures(std::move(figures));
}

/**
 * Add the defences of the target's owner: what each costs now and what it achieves, from GetTenderDefenceCosts().
 * @param view The view.
 */
static void AddTenderDefenceTable(SharesTenderView &view)
{
	const TenderDefenceCosts costs = GetTenderDefenceCosts(view.company);
	const std::string na = GetCorporateNotApplicableString();
	CorporateTable table;
	table.headers = {GetString(STR_TENDER_DEFENCE_COLUMN_DEFENCE), GetString(STR_TENDER_DEFENCE_COLUMN_COST), GetString(STR_TENDER_DEFENCE_COLUMN_EFFECT)};
	/* Injecting the whole fortune: the founder's new shares dilute the bidder. */
	if (costs.fortune > 0 && costs.injection_shares > 0) {
		table.AddRow({{GetString(STR_TENDER_DEFENCE_INJECT), TC_GOLD}, {GetString(STR_TENDER_DEFENCE_INJECT_COST, costs.fortune, GetStockPriceString(costs.injection_price), costs.injection_score_cost)},
				{GetString(STR_TENDER_DEFENCE_INJECT_EFFECT, costs.injection_shares.base(), GetCorporatePercentString(costs.best_stake_if_filled_after_injection))}});
	} else {
		table.AddRow({{GetString(STR_TENDER_DEFENCE_INJECT), TC_GOLD}, {GetString(STR_TENDER_DEFENCE_NO_FORTUNE)}, {na}});
	}
	if (!costs.buyback.IsEmpty()) {
		table.AddRow({{GetString(STR_TENDER_DEFENCE_BUYBACK), TC_GOLD}, {GetString(STR_TENDER_DEFENCE_BUYBACK_COST, costs.buyback_cost, GetCorporateChangeString(costs.buyback_premium))},
				{GetString(STR_TENDER_DEFENCE_BUYBACK_EFFECT, costs.buyback.max)}});
	} else {
		table.AddRow({{GetString(STR_TENDER_DEFENCE_BUYBACK), TC_GOLD}, {GetString(STR_TENDER_DEFENCE_NOT_NOW), TC_GREY}, {na}});
	}
	if (!costs.dividend.IsEmpty() && costs.dividend.max > 0) {
		table.AddRow({{GetString(STR_TENDER_DEFENCE_DIVIDEND), TC_GOLD}, {GetString(STR_TENDER_DEFENCE_DIVIDEND_COST, GetStockPriceString(SharePrice{costs.dividend.max}))}, {GetString(STR_TENDER_DEFENCE_DIVIDEND_EFFECT)}});
	} else {
		table.AddRow({{GetString(STR_TENDER_DEFENCE_DIVIDEND), TC_GOLD}, {GetString(STR_TENDER_DEFENCE_NOT_NOW), TC_GREY}, {na}});
	}
	/* The white knight, a friend's higher offer, is the White knight button's (its tooltip says what it must beat). */
	/* The prices are in the contest's paragraph above; the issue the offer forbids is in the Issue button's tooltip. */
	view.position.AddTable(std::move(table));

	view.defence_refusals.fill({});
	static constexpr std::array<StockCapitalAction, 3> DEFENCES{StockCapitalAction::Buyback, StockCapitalAction::InjectFortune, StockCapitalAction::SetDividend};
	for (size_t i = 0; i < DEFENCES.size(); i++) {
		const StockRange range = GetStockCapitalActionRange(view.company, DEFENCES[i], StockQueryBasis::LastValuation);
		if (range.IsEmpty()) view.defence_refusals[i] = GetStockRefusalReason(range.refusal);
	}
}

/**
 * Find out which tender actions the viewer may take now, and why not.
 * @param view The view; the offers and the selection are built.
 */
static void BuildTenderRefusals(SharesTenderView &view)
{
	view.bid_refusal.clear();
	view.tender_refusal.clear();
	view.untender_refusal.clear();
	view.withdraw_refusal.clear();
	if (!Company::IsValidID(view.viewer) || view.owner) return;

	const TenderAction bid = view.own_offer != 0 ? TenderAction::Raise : TenderAction::Launch;
	view.bid_refusal = GetTenderRefusalText(GetTenderBidRange(view.viewer, bid, view.company, view.own_offer).refusal);

	if (view.selected < 0) {
		view.tender_refusal = view.untender_refusal = GetString(STR_TENDER_PANEL_NO_OFFER);
	} else {
		const uint32_t offer = view.offer_ids[view.selected];
		const TenderHolderView holder = GetTenderHolderView(view.viewer, offer);
		view.tender_refusal = GetTenderRefusalText(holder.free > 0 || holder.refusal != TenderRefusal::None ? holder.refusal : TenderRefusal::NoShares);
		TenderRequest untender;
		untender.action = TenderAction::Untender;
		untender.offer = offer;
		view.untender_refusal = GetTenderRefusalText(QuoteTenderAction(view.viewer, untender).refusal);
	}
	if (view.own_offer == 0) {
		view.withdraw_refusal = GetTenderRefusalText(TenderRefusal::NotBidder);
	} else {
		TenderRequest withdraw;
		withdraw.action = TenderAction::Withdraw;
		withdraw.offer = view.own_offer;
		view.withdraw_refusal = GetTenderRefusalText(QuoteTenderAction(view.viewer, withdraw).refusal);
	}
}

/**
 * Build what the shares window shows of the tender offers for its company.
 * @param view The view to fill in.
 * @param company The company of the window: the target.
 * @param viewer The local company.
 * @param selected_offer The offer the viewer selected before, kept when it is still open; zero for the default (its own, else the best).
 */
void BuildSharesTenderView(SharesTenderView &view, CompanyID company, CompanyID viewer, uint32_t selected_offer)
{
	view = {};
	view.company = company;
	view.viewer = viewer;
	view.owner = Company::IsValidID(viewer) && viewer == company;

	std::vector<TenderOfferInfo> offers;
	for (const TenderOfferInfo &info : GetTenderOffers(viewer)) {
		if (info.offer.target == company) offers.push_back(info);
	}
	/* Best first: the highest price, on equal prices the earlier. */
	std::ranges::stable_sort(offers, [](const TenderOfferInfo &a, const TenderOfferInfo &b) { return a.offer.price > b.offer.price; });
	view.open = !offers.empty();
	if (view.open) {
		AddTenderContestText(view, offers);
		BuildTenderOfferTable(view, offers);
		/* The selection: the one chosen before, else the viewer's own, else the best. */
		for (size_t i = 0; i < view.offer_ids.size(); i++) {
			if (view.offer_ids[i] == selected_offer) view.selected = static_cast<int>(i);
		}
		if (view.selected < 0) {
			for (size_t i = 0; i < view.offer_ids.size(); i++) {
				if (view.offer_ids[i] == view.own_offer) view.selected = static_cast<int>(i);
			}
		}
		if (view.selected < 0) view.selected = 0;

		const TenderOfferInfo &selected = offers[view.selected];
		if (view.owner) {
			AddTenderDefenceTable(view);
		} else if (Company::IsValidID(viewer)) {
			if (selected.offer.bidder == viewer) {
				AddTenderBidderText(view, selected);
			} else {
				AddTenderHolderText(view, selected);
			}
		}
	}
	BuildTenderRefusals(view);
}
