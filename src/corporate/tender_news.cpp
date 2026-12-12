/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file tender_news.cpp What the newspaper says about tender offers: the whole news policy of tenders.
 * Every item opens the target's shares window when clicked, where the reader acts.
 *
 * Public news (NewsType::Economy), for every player not party to it: an offer launched (price, premium,
 * shares sought, condition, the close), a rival offer, a raise, the result of the close in numbers (shares
 * bought, the price, the bidder's stake; or what was tendered against what the condition needed), a
 * withdrawal.
 * Advice (NewsType::Advice), for the local company, instead of the public item where it is a party:
 *  - the target's owner: an offer launched, a rival offer or a raise (what is at stake, the deadline, the
 *    defences and what they cost); the result (the bidder's stake, or that the offer failed);
 *  - a holder of the target's shares: that it can tender, what it gets, until when (at a launch and a
 *    rival offer), again a month before the close while it has not tendered everything;
 *  - the bidder: a rival outbids its offer (raise or withdraw), its offer succeeded (the stake, the merger
 *    it may now make), failed on its condition or was outbid at the close (what it cost, the wait).
 * Everything here is display: the triggers are game state, so every client reports the same, each worded
 * for its own local company.
 */

#include "../stdafx.h"
#include "corporate_gui_common.h"
#include "corporate_news.h"
#include "tender_base.h"

#include "../company_base.h"
#include "../company_func.h"
#include "../news_func.h"
#include "../openttd.h"
#include "../strings_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Get a company's name for a newspaper item.
 * @param company The company; must exist.
 * @return The name in the local language.
 */
static std::string GetTenderNewsName(CompanyID company)
{
	return GetString(STR_COMPANY_NAME, company);
}

/**
 * Format a share for a newspaper text.
 * @param share The share.
 * @return E.g. "42.50%".
 */
static std::string GetTenderNewsPercent(BasisPoints share)
{
	return GetString(STR_CORPORATE_PERCENT, share.base(), 2);
}

/**
 * Describe an offer's condition for a newspaper text.
 * @param condition The condition.
 * @return ", if it wins control", ", if it ends above 75.00%", or nothing for an unconditional offer.
 */
static std::string GetTenderNewsCondition(BasisPoints condition)
{
	if (condition <= 0) return {};
	if (condition == GetStakeThreshold(StakeLevel::Control)) return GetString(STR_TENDER_NEWS_CONDITION_CONTROL);
	return GetString(STR_TENDER_NEWS_CONDITION_STAKE, GetTenderNewsPercent(condition));
}

/**
 * Put an item about an offer in the newspaper: it opens the target's shares window when clicked.
 * @param text The text.
 * @param type NewsType::Economy for everyone's news, NewsType::Advice for the local company's.
 * @param target The target.
 */
static void AddTenderNews(EncodedString &&text, NewsType type, CompanyID target)
{
	AddCorporateNewsItem(std::move(text), type, CorporateNewsWindow::CompanyShares, target);
}

/**
 * Find the open offer of an event, if it is still open.
 * @param offers The open offers, as the local company sees them.
 * @param event The event.
 * @return The offer, or nullptr.
 */
static const TenderOfferInfo *FindOfferInfo(const std::vector<TenderOfferInfo> &offers, const TenderEvent &event)
{
	for (const TenderOfferInfo &info : offers) {
		if (info.offer.id == event.offer) return &info;
	}
	return nullptr;
}

/**
 * Advise the local company when an offer is launched for its shares, raised or contested: what is at
 * stake, the deadline and the defences.
 * @param info The offer.
 */
static void AdviseTenderTarget(const TenderOfferInfo &info)
{
	AddTenderNews(GetEncodedString(STR_TENDER_ADVICE_TARGET, GetTenderNewsName(info.offer.bidder), GetStockPriceString(info.offer.price), GetTenderNewsPercent(info.premium_market),
			info.offer.sought.base(), GetTenderNewsCondition(info.offer.condition), GetCorporateDateString(info.offer.closes), GetTenderNewsPercent(info.bidder_stake), GetTenderNewsPercent(info.stake_if_filled),
			STOCK_MONTHLY_VOLUME_CAP.base() / BASIS_POINTS_PER_PERCENT), NewsType::Advice, info.offer.target);
}

/**
 * Advise the local company when an offer is launched for shares it holds: it can tender them.
 * @param info The offer, as the local company sees it.
 */
static void AdviseTenderHolder(const TenderOfferInfo &info)
{
	AddTenderNews(GetEncodedString(STR_TENDER_ADVICE_HOLDER, GetTenderNewsName(info.offer.bidder), GetStockPriceString(info.offer.price), GetTenderNewsName(info.offer.target),
			GetTenderNewsPercent(info.premium_market), info.viewer_held.base(), info.viewer_free.base(), GetCorporateDateString(info.offer.closes), GetTenderNewsName(info.offer.target)),
			NewsType::Advice, info.offer.target);
}

/**
 * Advise a bidder whose offer a rival just beat: it may raise, or withdraw at the cost of a failed offer.
 * @param offers The open offers, as the local company sees them.
 * @param event The rival offer or raise.
 * @return True when the local company was advised (it bids for the same target, and is no longer the best).
 */
static bool AdviseOutbidBidder(const std::vector<TenderOfferInfo> &offers, const TenderEvent &event)
{
	for (const TenderOfferInfo &own : offers) {
		if (own.offer.target != event.target || own.offer.bidder != _local_company || own.offer.id == event.offer || own.best) continue;
		AddTenderNews(GetEncodedString(STR_TENDER_ADVICE_OUTBID, GetTenderNewsName(event.bidder), GetStockPriceString(event.price), GetTenderNewsName(event.target), GetStockPriceString(own.offer.price),
				own.raises_left, own.failure_cost), NewsType::Advice, event.target);
		return true;
	}
	return false;
}

/**
 * Tell the parties how an offer ended, and everyone else in the newspaper.
 * @param event The end: succeeded, failed on its condition, outbid at the close, withdrawn, void.
 */
static void AnnounceTenderResult(const TenderEvent &event)
{
	const CompanyID local = _local_company;
	const bool bidder = local == event.bidder;
	const bool target = local == event.target;
	switch (event.kind) {
		case TenderEventKind::Succeeded:
			if (bidder) {
				AddTenderNews(GetEncodedString(STR_TENDER_ADVICE_YOU_WON, GetTenderNewsName(event.target), event.shares.base(), GetStockPriceString(event.price), event.amount, GetTenderNewsPercent(event.stake_after),
						GetStakeThreshold(StakeLevel::Control).base() / BASIS_POINTS_PER_PERCENT), NewsType::Advice, event.target);
			} else if (target) {
				AddTenderNews(GetEncodedString(STR_TENDER_ADVICE_TARGET_LOST, GetTenderNewsName(event.bidder), event.shares.base(), GetTenderNewsPercent(event.stake_after)), NewsType::Advice, event.target);
			} else {
				AddTenderNews(GetEncodedString(STR_TENDER_NEWS_SUCCEEDED, GetTenderNewsName(event.bidder), GetTenderNewsName(event.target), event.shares.base(), GetStockPriceString(event.price), event.amount,
						GetTenderNewsPercent(event.stake_after)), NewsType::Economy, event.target);
			}
			break;

		case TenderEventKind::ConditionFailed:
			if (bidder) {
				AddTenderNews(GetEncodedString(STR_TENDER_ADVICE_YOU_FAILED, GetTenderNewsName(event.target), (event.public_tendered + event.companies_tendered).base(), GetTenderNewsPercent(event.condition),
						event.amount, GetCorporateMonthsString(TENDER_COOLDOWN_MONTHS)), NewsType::Advice, event.target);
			} else if (target) {
				AddTenderNews(GetEncodedString(STR_TENDER_ADVICE_TARGET_SAFE, GetTenderNewsName(event.bidder), (event.public_tendered + event.companies_tendered).base()), NewsType::Advice, event.target);
			} else {
				AddTenderNews(GetEncodedString(STR_TENDER_NEWS_FAILED, GetTenderNewsName(event.bidder), GetTenderNewsName(event.target), (event.public_tendered + event.companies_tendered).base(),
						GetTenderNewsPercent(event.condition)), NewsType::Economy, event.target);
			}
			break;

		case TenderEventKind::Outbid:
			/* The winner's item tells everyone; the loser learns what it cost. */
			if (bidder) AddTenderNews(GetEncodedString(STR_TENDER_ADVICE_YOU_OUTBID, GetTenderNewsName(event.target), event.amount, GetCorporateMonthsString(TENDER_COOLDOWN_MONTHS)), NewsType::Advice, event.target);
			break;

		case TenderEventKind::Withdrawn:
			if (!bidder) AddTenderNews(GetEncodedString(STR_TENDER_NEWS_WITHDRAWN, GetTenderNewsName(event.bidder), GetTenderNewsName(event.target)), NewsType::Economy, event.target);
			break;

		case TenderEventKind::Void:
			/* No fault of the bidder: a party merged or went before the court. The bidder learns that its escrow is free; everyone else that the shares tendered stay where they are. */
			if (bidder) {
				AddTenderNews(GetEncodedString(STR_TENDER_ADVICE_VOID, GetTenderNewsName(event.target)), NewsType::Advice, event.target);
			} else {
				AddTenderNews(GetEncodedString(STR_TENDER_NEWS_VOID, GetTenderNewsName(event.bidder), GetTenderNewsName(event.target)), NewsType::Economy, event.target);
			}
			break;

		default:
			break;
	}
}

/**
 * Put an event of a tender offer in the newspaper, and advise the local company when it is the target, a
 * holder of the target's shares or a bidder.
 * @param event The event.
 */
void AnnounceTenderEvent(const TenderEvent &event)
{
	if (_game_mode == GM_MENU || !Company::IsValidID(event.bidder) || !Company::IsValidID(event.target)) return;
	const std::vector<TenderOfferInfo> offers = GetTenderOffers(_local_company);
	const TenderOfferInfo *info = FindOfferInfo(offers, event);
	const bool target = _local_company == event.target;
	const bool own = _local_company == event.bidder;
	switch (event.kind) {
		case TenderEventKind::Launched:
			if (info == nullptr) return;
			if (target) {
				AdviseTenderTarget(*info);
				return;
			}
			if (!own) AddTenderNews(GetEncodedString(STR_TENDER_NEWS_LAUNCHED, GetTenderNewsName(event.bidder), GetTenderNewsName(event.target), GetStockPriceString(event.price),
					GetTenderNewsPercent(info->premium_market), event.shares.base(), GetTenderNewsCondition(event.condition), GetCorporateDateString(event.closes)), NewsType::Economy, event.target);
			break;

		case TenderEventKind::Contested: {
			if (info == nullptr) return;
			if (target) {
				AdviseTenderTarget(*info);
				return;
			}
			if (AdviseOutbidBidder(offers, event) || own) return;
			SharePrice rival{0};
			for (const TenderOfferInfo &other : offers) {
				if (other.offer.target == event.target && other.offer.id != event.offer) rival = std::max(rival, other.offer.price);
			}
			AddTenderNews(GetEncodedString(STR_TENDER_NEWS_CONTESTED, GetTenderNewsName(event.target), GetTenderNewsName(event.bidder), GetStockPriceString(event.price), GetStockPriceString(rival),
					GetCorporateDateString(event.closes)), NewsType::Economy, event.target);
			break;
		}

		case TenderEventKind::Raised:
			if (target && info != nullptr) {
				AdviseTenderTarget(*info);
				return;
			}
			if (AdviseOutbidBidder(offers, event) || own) return;
			AddTenderNews(GetEncodedString(STR_TENDER_NEWS_RAISED, GetTenderNewsName(event.bidder), GetTenderNewsName(event.target), GetStockPriceString(event.price), event.shares.base(),
					GetCorporateDateString(event.closes)), NewsType::Economy, event.target);
			return;

		case TenderEventKind::Succeeded:
		case TenderEventKind::ConditionFailed:
		case TenderEventKind::Outbid:
		case TenderEventKind::Withdrawn:
		case TenderEventKind::Void:
			AnnounceTenderResult(event);
			return;

		default:
			return;
	}

	/* A launch or a rival offer: the holders are told what they can do. */
	if (info == nullptr || !Company::IsValidID(_local_company) || own || target) return;
	if (info->viewer_held > 0) AdviseTenderHolder(*info);
}

/**
 * Remind the local company, a month before the close, of an offer for shares it holds and has not
 * tendered in full.
 */
void RemindTenderHolders()
{
	if (_game_mode == GM_MENU || !Company::IsValidID(_local_company)) return;
	for (const TenderOfferInfo &info : GetTenderOffers(_local_company)) {
		if (info.months_left != 1 || info.offer.bidder == _local_company || info.viewer_free <= 0 || info.viewer_tendered >= info.viewer_free) continue;
		AddTenderNews(GetEncodedString(STR_TENDER_ADVICE_REMINDER, GetTenderNewsName(info.offer.bidder), GetStockPriceString(info.offer.price), GetTenderNewsName(info.offer.target),
				info.viewer_held.base(), info.viewer_tendered.base()), NewsType::Advice, info.offer.target);
	}
}

/**
 * Post a sample of the advice and news of deals between companies, for layout checks (the screenshot
 * tour). Display only.
 * @param sample Which item, from 0 to #DEAL_NEWS_SAMPLES - 1.
 * @param rival A rival of the local company, named in the samples.
 */
void PostDealNewsSample(uint sample, CompanyID rival)
{
	const CompanyID own = _local_company;
	if (!Company::IsValidID(own) || !Company::IsValidID(rival)) return;
	const TimerGameEconomy::Date soon = TimerGameEconomy::date + 30;
	switch (sample) {
		case 0:
			AddTenderNews(GetEncodedString(STR_TENDER_ADVICE_TARGET, GetTenderNewsName(rival), GetStockPriceString(SharePrice{12 * SHARE_PRICE_SCALE}), GetTenderNewsPercent(BasisPoints{2'000}), 4'000,
					GetTenderNewsCondition(GetStakeThreshold(StakeLevel::Control)), GetCorporateDateString(soon), GetTenderNewsPercent(BasisPoints{2'600}), GetTenderNewsPercent(BasisPoints{6'600}),
					STOCK_MONTHLY_VOLUME_CAP.base() / BASIS_POINTS_PER_PERCENT), NewsType::Advice, own);
			break;
		case 1:
			AddTenderNews(GetEncodedString(STR_TENDER_ADVICE_OUTBID, GetTenderNewsName(rival), GetStockPriceString(SharePrice{13 * SHARE_PRICE_SCALE}), GetTenderNewsName(rival), GetStockPriceString(SharePrice{12 * SHARE_PRICE_SCALE}),
					2, Money{4'800}), NewsType::Advice, rival);
			break;
		case 2:
			AddCorporateNewsItem(GetEncodedString(STR_DEBT_ADVICE_LOAN_OFFERED, GetTenderNewsName(rival), Money{300'000}, GetTenderNewsPercent(BasisPoints{725}), GetCorporateMonthsString(12),
					GetString(STR_DEBT_ADVICE_LOAN_SECURED, 1'000, GetTenderNewsName(rival)), GetCorporateDateString(soon)), NewsType::Advice, CorporateNewsWindow::CompanyLoans);
			break;
		default:
			AddCorporateNewsItem(GetEncodedString(STR_DEBT_NEWS_AUCTION_OPENED, 1'000, GetTenderNewsName(rival), GetTenderNewsName(rival), Money{80'000}), NewsType::Economy, CorporateNewsWindow::Auctions);
			break;
	}
}
