/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file tender_news.cpp What the newspaper says about tender offers: the whole news policy of tenders.
 *
 * Public news (NewsType::Economy), for every player: an offer launched (price, premium, shares sought,
 * condition, the close), a rival offer, a raise, the result of the close in numbers (shares bought, the
 * price, the bidder's stake; or what was tendered against what the condition needed), a withdrawal.
 * Advice (NewsType::Advice), for the local company only: to the target's owner at a launch or a rival
 * offer (what is at stake, the deadline, the defences and what they cost); to a holder of the target's
 * shares (that it can tender, what it gets, until when), again a month before the close.
 * Everything here is display: the triggers are game state, so every client reports the same, each worded
 * for its own local company.
 */

#include "../stdafx.h"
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
 * Get the months from today to a day, for a newspaper text.
 * @param date The day.
 * @return The months; at least one.
 */
static uint GetTenderNewsMonths(TimerGameEconomy::Date date)
{
	const TimerGameEconomy::YearMonthDay today = TimerGameEconomy::ConvertDateToYMD(TimerGameEconomy::date);
	const TimerGameEconomy::YearMonthDay then = TimerGameEconomy::ConvertDateToYMD(date);
	return static_cast<uint>(std::max<int32_t>((then.year.base() - today.year.base()) * 12 + then.month - today.month, 1));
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
 * Advise the local company when an offer is launched for its shares: what is at stake, the deadline and
 * the defences.
 * @param info The offer.
 */
static void AdviseTenderTarget(const TenderOfferInfo &info)
{
	AddNewsItem(GetEncodedString(STR_TENDER_ADVICE_TARGET, GetTenderNewsName(info.offer.bidder), GetStockPriceString(info.offer.price), GetTenderNewsPercent(info.premium_market),
			info.offer.sought.base(), GetTenderNewsCondition(info.offer.condition), info.months_left, GetTenderNewsPercent(info.bidder_stake), GetTenderNewsPercent(info.stake_if_filled),
			STOCK_MONTHLY_VOLUME_CAP.base() / BASIS_POINTS_PER_PERCENT), NewsType::Advice, NewsStyle::Normal, {});
}

/**
 * Advise the local company when an offer is launched for shares it holds: it can tender them.
 * @param info The offer, as the local company sees it.
 */
static void AdviseTenderHolder(const TenderOfferInfo &info)
{
	AddNewsItem(GetEncodedString(STR_TENDER_ADVICE_HOLDER, GetTenderNewsName(info.offer.bidder), GetStockPriceString(info.offer.price), GetTenderNewsName(info.offer.target),
			GetTenderNewsPercent(info.premium_market), info.viewer_held.base(), info.viewer_free.base(), info.months_left, GetTenderNewsName(info.offer.target)), NewsType::Advice, NewsStyle::Normal, {});
}

/**
 * Put an event of a tender offer in the newspaper, and advise the local company when it is the target or
 * holds the target's shares.
 * @param event The event.
 */
void AnnounceTenderEvent(const TenderEvent &event)
{
	if (_game_mode == GM_MENU || !Company::IsValidID(event.bidder) || !Company::IsValidID(event.target)) return;
	const std::vector<TenderOfferInfo> offers = GetTenderOffers(_local_company);
	const TenderOfferInfo *info = FindOfferInfo(offers, event);
	switch (event.kind) {
		case TenderEventKind::Launched:
			if (info == nullptr) return;
			AddNewsItem(GetEncodedString(STR_TENDER_NEWS_LAUNCHED, GetTenderNewsName(event.bidder), GetTenderNewsName(event.target), GetStockPriceString(event.price),
					GetTenderNewsPercent(info->premium_market), event.shares.base(), GetTenderNewsCondition(event.condition), GetTenderNewsMonths(event.closes)), NewsType::Economy, NewsStyle::Normal, {});
			break;

		case TenderEventKind::Contested: {
			if (info == nullptr) return;
			SharePrice rival{0};
			for (const TenderOfferInfo &other : offers) {
				if (other.offer.target == event.target && other.offer.id != event.offer) rival = std::max(rival, other.offer.price);
			}
			AddNewsItem(GetEncodedString(STR_TENDER_NEWS_CONTESTED, GetTenderNewsName(event.target), GetTenderNewsName(event.bidder), GetStockPriceString(event.price), GetStockPriceString(rival),
					GetTenderNewsMonths(event.closes)), NewsType::Economy, NewsStyle::Normal, {});
			break;
		}

		case TenderEventKind::Raised:
			AddNewsItem(GetEncodedString(STR_TENDER_NEWS_RAISED, GetTenderNewsName(event.bidder), GetTenderNewsName(event.target), GetStockPriceString(event.price), event.shares.base(),
					GetTenderNewsMonths(event.closes)), NewsType::Economy, NewsStyle::Normal, {});
			break;

		case TenderEventKind::Succeeded:
			AddNewsItem(GetEncodedString(STR_TENDER_NEWS_SUCCEEDED, GetTenderNewsName(event.bidder), GetTenderNewsName(event.target), event.shares.base(), GetStockPriceString(event.price), event.amount,
					GetTenderNewsPercent(event.stake_after)), NewsType::Economy, NewsStyle::Normal, {});
			return;

		case TenderEventKind::ConditionFailed:
			AddNewsItem(GetEncodedString(STR_TENDER_NEWS_FAILED, GetTenderNewsName(event.bidder), GetTenderNewsName(event.target), (event.public_tendered + event.companies_tendered).base(),
					GetTenderNewsPercent(event.condition)), NewsType::Economy, NewsStyle::Normal, {});
			return;

		case TenderEventKind::Withdrawn:
			AddNewsItem(GetEncodedString(STR_TENDER_NEWS_WITHDRAWN, GetTenderNewsName(event.bidder), GetTenderNewsName(event.target)), NewsType::Economy, NewsStyle::Normal, {});
			return;

		default:
			return;
	}

	/* A launch, a rival offer or a raise: the target's owner and the holders are told what they can do. */
	if (info == nullptr || !Company::IsValidID(_local_company) || event.kind == TenderEventKind::Raised) return;
	if (_local_company == event.target) {
		AdviseTenderTarget(*info);
	} else if (_local_company != event.bidder && info->viewer_held > 0) {
		AdviseTenderHolder(*info);
	}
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
		AddNewsItem(GetEncodedString(STR_TENDER_ADVICE_REMINDER, GetTenderNewsName(info.offer.bidder), GetStockPriceString(info.offer.price), GetTenderNewsName(info.offer.target),
				info.viewer_held.base(), info.viewer_tendered.base()), NewsType::Advice, NewsStyle::Normal, {});
	}
}
