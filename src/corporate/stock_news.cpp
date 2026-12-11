/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file stock_news.cpp What the stock exchange tells the players: the whole newspaper policy.
 *
 * Public news (NewsType::Economy), for every player:
 * - every listing;
 * - stakes, by the level the newspaper last reported (GetAnnouncedStakeLevel()): a stake is
 *   reported when it grows past a threshold, and reported reduced only once it is clearly below
 *   it, so a stake wobbling around a threshold makes one item. From
 *   #STOCK_NEWS_MIN_THIRD_PARTY_LEVEL on (a contender for control) every change is reported;
 *   below it only growing stakes that concern the local company (IsStakeNewsworthy()).
 *
 * Advice (NewsType::Advice), only for the local company, as the plan's onboarding (§2):
 * - a rival's stake in it reaches a threshold for the first time in the session: what the rival
 *   can do now and how to defend (later crossings of that level get the short item), and a
 *   contender or controller falls back;
 * - it may list for the first time: what a listing gives and what it costs;
 * - its dividend was missed, for lack of cash, because its retained profits no longer covered it,
 *   or because it is in arrears with a bank;
 * - it was taken over (the player becomes a spectator).
 *
 * Everything here is display: news items are local and nothing is saved. The memory of reported
 * stake levels is local too; after a load it is seeded with the stakes in the savegame, so loading
 * announces nothing. Triggers are game state only, so all clients report the same events, each
 * worded for its own local company.
 */

#include "../stdafx.h"
#include "corporate_news.h"
#include "stock_base.h"
#include "stock_func.h"

#include "../company_base.h"
#include "../company_func.h"
#include "../debug.h"
#include "../news_func.h"
#include "../openttd.h"
#include "../strings_func.h"

#include "../table/strings.h"

#include "../safeguards.h"

/** Level of every stake as the newspaper last reported it, indexed by issuer, then holder. Local display state. */
static std::array<std::array<StakeLevel, MAX_COMPANIES>, MAX_COMPANIES> _reported_stakes{};

/** Companies that were told they may list (or that were eligible or listed when the game was loaded). Local display state. */
static CompanyMask _listing_advice_given{};

/** Stake levels the local company was given the full advice for (what a rival can do there, the defences); later crossings get the short item. Local display state. */
static std::array<bool, to_underlying(StakeLevel::End)> _stake_advice_given{};

/**
 * Get the reported level of a stake.
 * @param issuer The company whose shares are held.
 * @param holder The holder.
 * @return The level, for changing it.
 */
static StakeLevel &ReportedStake(CompanyID issuer, CompanyID holder)
{
	return _reported_stakes[issuer.base()][holder.base()];
}

/**
 * Get a company's name for a newspaper item.
 * @param company The company; must exist.
 * @return The name in the local language.
 */
static std::string GetNewsCompanyName(CompanyID company)
{
	return GetString(STR_COMPANY_NAME, company);
}

/**
 * Convert a ratio to whole percent for a newspaper text.
 * @param ratio The ratio.
 * @return The ratio in percent, rounded down.
 */
static int64_t ToWholePercent(BasisPoints ratio)
{
	return ratio.base() / BASIS_POINTS_PER_PERCENT;
}

/**
 * Check whether news can be shown: not on the title screen, nor in unit tests, which run as one
 * (formatting a company name there never returns, see DEV_NOTES "Traps").
 * @return True when news items may be posted.
 */
static bool CanPostStockNews()
{
	return _game_mode != GM_MENU;
}

/* Memory of what was reported. */

/** Forget everything reported, before a new game or a savegame load. */
void ResetStockNews()
{
	for (auto &row : _reported_stakes) row.fill(StakeLevel::None);
	_listing_advice_given = {};
	_stake_advice_given.fill(false);
}

/**
 * Take the stakes and listings of a loaded savegame as reported, so that loading announces nothing
 * and only what changes from now on makes news.
 */
void SeedStockNews()
{
	ResetStockNews();
	for (CompanyID issuer = CompanyID::Begin(); issuer < MAX_COMPANIES; ++issuer) {
		if (!_stock_market.HasCompany(issuer)) continue;
		const StockIssuer &state = _stock_market.Get(issuer);
		for (CompanyID holder = CompanyID::Begin(); holder < MAX_COMPANIES; ++holder) {
			ReportedStake(issuer, holder) = GetStakeLevel(state.holdings[holder], state.total_shares);
		}
		if (state.listed || !GetStockCapitalActionRange(issuer, StockCapitalAction::Ipo, StockQueryBasis::LastValuation).IsEmpty()) _listing_advice_given.Set(issuer);
	}
}

/**
 * Forget what was reported about a company that was just founded or removed (its ID may be reused).
 * @param company The company.
 */
void ForgetStockNewsOfCompany(CompanyID company)
{
	for (CompanyID other = CompanyID::Begin(); other < MAX_COMPANIES; ++other) {
		ReportedStake(company, other) = StakeLevel::None;
		ReportedStake(other, company) = StakeLevel::None;
	}
	_listing_advice_given.Reset(company);
}

/* Stakes. */

/**
 * Get the public newspaper text of a stake whose reported level changed: the highest threshold
 * reached, or the lowest given up.
 * @param issuer The company whose shares are held.
 * @param holder The holder.
 * @param before The level reported before.
 * @param after The level reported now.
 * @return The text.
 */
static EncodedString GetStakeNews(CompanyID issuer, CompanyID holder, StakeLevel before, StakeLevel after)
{
	const std::string holder_name = GetNewsCompanyName(holder);
	const std::string issuer_name = GetNewsCompanyName(issuer);
	if (after > before) {
		if (after == StakeLevel::Control) return GetEncodedString(STR_STOCK_NEWS_CONTROL_GAINED, holder_name, issuer_name);
		return GetEncodedString(STR_STOCK_NEWS_STAKE_RAISED, holder_name, ToWholePercent(GetStakeThreshold(after)), issuer_name);
	}
	if (before == StakeLevel::Control) return GetEncodedString(STR_STOCK_NEWS_CONTROL_LOST, holder_name, issuer_name);
	const StakeLevel given_up = static_cast<StakeLevel>(to_underlying(after) + 1);
	return GetEncodedString(STR_STOCK_NEWS_STAKE_REDUCED, holder_name, ToWholePercent(GetStakeThreshold(given_up)), issuer_name);
}

/**
 * Get the advice for the local company when the reported level of a rival's stake in it changed:
 * what the rival can do at its new level and how to defend.
 * @param holder The rival.
 * @param before The level reported before.
 * @param after The level reported now.
 * @return The text.
 */
static EncodedString GetRivalStakeAdvice(CompanyID holder, StakeLevel before, StakeLevel after)
{
	const std::string rival = GetNewsCompanyName(holder);
	const int64_t control = ToWholePercent(GetStakeThreshold(StakeLevel::Control));
	if (after < before) {
		if (before == StakeLevel::Control) return GetEncodedString(STR_STOCK_ADVICE_RIVAL_CONTROL_LOST, rival, control);
		const StakeLevel given_up = static_cast<StakeLevel>(to_underlying(after) + 1);
		return GetEncodedString(STR_STOCK_ADVICE_RIVAL_REDUCED, rival, ToWholePercent(GetStakeThreshold(given_up)));
	}

	const int64_t monthly = ToWholePercent(STOCK_MONTHLY_VOLUME_CAP);
	switch (after) {
		case StakeLevel::Disclosure: return GetEncodedString(STR_STOCK_ADVICE_RIVAL_DISCLOSURE, rival, rival, ToWholePercent(GetStakeThreshold(after)), control, monthly, control);
		case StakeLevel::Insider: return GetEncodedString(STR_STOCK_ADVICE_RIVAL_INSIDER, rival, rival, ToWholePercent(GetStakeThreshold(after)), control, monthly);
		case StakeLevel::Tender: return GetEncodedString(STR_STOCK_ADVICE_RIVAL_TENDER, rival, ToWholePercent(GetStakeThreshold(after)), control);
		default: return GetEncodedString(STR_STOCK_ADVICE_RIVAL_CONTROL, rival, rival, control, ToWholePercent(STOCK_MERGER_PREMIUM));
	}
}

/**
 * Post the item for one stake whose reported level changed, if it is news for the local player.
 * @param issuer The company whose shares are held.
 * @param holder The holder.
 * @param before The level reported before.
 * @param after The level reported now.
 */
static void PostStakeNews(CompanyID issuer, CompanyID holder, StakeLevel before, StakeLevel after)
{
	const bool concerns_local = issuer == _local_company || holder == _local_company;
	const bool newsworthy = IsStakeNewsworthy(before, after, concerns_local);
	/* Every change of a reported level is logged, so a headless game shows what any company, had it been the local one, would have been told. */
	/* The full advice when a rival first reaches a level in the local company, and when it falls back from a contender's level; otherwise the short item. */
	const bool advice = newsworthy && issuer == _local_company && (after < before || !_stake_advice_given[to_underlying(after)]);
	Debug(corporate, 1, "Stock news: stake of company {} in company {} reported {} -> {}: {}", holder, issuer, to_underlying(before), to_underlying(after),
			!newsworthy ? "not news" : (advice ? "advice to the local company" : "newspaper"));
	if (!newsworthy || !CanPostStockNews()) return;

	if (advice) {
		if (after > before) _stake_advice_given[to_underlying(after)] = true;
		/* It opens the local company's own shares window, where every defence is. */
		AddCorporateNewsItem(GetRivalStakeAdvice(holder, before, after), NewsType::Advice, CorporateNewsWindow::CompanyShares, issuer);
		return;
	}
	AddCorporateNewsItem(GetStakeNews(issuer, holder, before, after), NewsType::Economy, CorporateNewsWindow::CompanyShares, issuer);
}

/**
 * Report every stake whose level, as the newspaper sees it, changed. Called after everything that
 * changes shareholdings: trades, issues, buybacks, injections, mergers and removals of companies.
 * It looks at all stakes, so passive changes (a holder diluted by an issue) are covered too.
 */
void AnnounceStockStakes()
{
	for (CompanyID issuer = CompanyID::Begin(); issuer < MAX_COMPANIES; ++issuer) {
		if (!_stock_market.HasCompany(issuer)) {
			for (CompanyID holder = CompanyID::Begin(); holder < MAX_COMPANIES; ++holder) ReportedStake(issuer, holder) = StakeLevel::None;
			continue;
		}
		const StockIssuer &state = _stock_market.Get(issuer);
		for (CompanyID holder = CompanyID::Begin(); holder < MAX_COMPANIES; ++holder) {
			StakeLevel &reported = ReportedStake(issuer, holder);
			const StakeLevel before = reported;
			reported = _stock_market.HasCompany(holder) ? GetAnnouncedStakeLevel(state.holdings[holder], state.total_shares, before) : StakeLevel::None;
			if (reported != before && _stock_market.HasCompany(holder)) PostStakeNews(issuer, holder, before, reported);
		}
	}
}

/* Listing, dividends, takeover. */

/**
 * Announce a listing.
 * @param company The company that went public.
 * @param shares The new shares sold.
 * @param value What the public paid for them.
 */
void AnnounceStockListing(CompanyID company, ShareCount shares, Money value)
{
	_listing_advice_given.Set(company);
	if (!CanPostStockNews()) return;
	AddCorporateNewsItem(GetEncodedString(STR_STOCK_NEWS_IPO, GetNewsCompanyName(company), shares.base(), value), NewsType::Economy, CorporateNewsWindow::CompanyShares, company);
}

/**
 * Get the advice for a company that may list: what a listing gives and what it costs.
 * @param company The company.
 * @return The text.
 */
static EncodedString GetListingAdvice(CompanyID company)
{
	return GetEncodedString(STR_STOCK_ADVICE_MAY_LIST, STOCK_IPO_MIN_QUARTERS / STOCK_QUARTERS_PER_YEAR, GetNewsCompanyName(company),
			ToWholePercent(STOCK_IPO_MIN_SIZE), ToWholePercent(STOCK_IPO_MAX_SIZE), ToWholePercent(STOCK_IPO_DISCOUNT), ToWholePercent(STOCK_UNDERWRITING_FEE),
			ToWholePercent(GetStakeThreshold(StakeLevel::Control)));
}

/**
 * Tell the local company, once, when it may list for the first time: what a listing gives and
 * costs. Called monthly, after the valuations.
 */
void AdviseStockListing()
{
	const CompanyID company = _local_company;
	if (!_stock_market.HasCompany(company) || _listing_advice_given.Test(company)) return;
	if (_stock_market.Get(company).listed || GetStockCapitalActionRange(company, StockCapitalAction::Ipo, StockQueryBasis::LastValuation).IsEmpty()) return;

	_listing_advice_given.Set(company);
	Debug(corporate, 1, "Stock news: advice to the local company: it may list now");
	if (!CanPostStockNews()) return;
	AddCorporateNewsItem(GetListingAdvice(company), NewsType::Advice, CorporateNewsWindow::CompanyShares, company);
}

/**
 * Tell the local company that its dividend was missed, for lack of cash, because its retained
 * profits no longer covered it, or because it is in arrears with a bank.
 * @param company The company whose dividend was missed; nothing is posted unless it is the local company.
 * @param total The payout it could not make.
 * @param dividend The dividend per share.
 * @param covered_by_profits Whether the retained earnings covered it, so that only the cash (or the arrears) stopped it.
 * @param in_arrears Whether the company is in arrears with a bank, which stops every dividend.
 */
void AdviseMissedDividend(CompanyID company, Money total, SharePrice dividend, bool covered_by_profits, bool in_arrears)
{
	if (company != _local_company || !CanPostStockNews()) return;
	Debug(corporate, 1, "Stock news: advice to the local company: its dividend was missed");
	const StringID text = !covered_by_profits ? STR_STOCK_ADVICE_DIVIDEND_NOT_COVERED : (in_arrears ? STR_STOCK_ADVICE_DIVIDEND_ARREARS : STR_STOCK_ADVICE_DIVIDEND_MISSED);
	AddCorporateNewsItem(GetEncodedString(text, GetNewsCompanyName(company), total, GetStockPriceString(dividend)), NewsType::Advice, in_arrears ? CorporateNewsWindow::Banking : CorporateNewsWindow::CompanyShares, company);
}

/**
 * Tell the local player that their company was taken over, by whom and what it paid them.
 * Local display only: every client executes the merger, each tells its own player.
 * @param acquirer The company that took it over.
 * @param payout What the founder's shares were bought out for, paid into the fortune.
 * @param net_worth The founder's final net worth: the whole fortune.
 */
void AnnounceLocalCompanyTakenOver(CompanyID acquirer, Money payout, Money net_worth)
{
	if (!CanPostStockNews()) return;
	AddNewsItem(GetEncodedString(STR_STOCK_NEWS_LOCAL_COMPANY_TAKEN_OVER, GetNewsCompanyName(acquirer), payout, net_worth), NewsType::Economy, NewsStyle::Normal, {});
}

/* Samples. */

/**
 * Post a sample of a newspaper item with the local company and a rival, to check the layout of the
 * texts (the screenshot tour of the "corporate" console command does). Display only.
 * @param sample Which sample, below #STOCK_NEWS_SAMPLES.
 * @param rival The rival named in it.
 */
void PostStockNewsSample(uint sample, CompanyID rival)
{
	const CompanyID local = _local_company;
	if (!Company::IsValidID(local) || !Company::IsValidID(rival) || !CanPostStockNews()) return;
	switch (sample) {
		case 0: AddNewsItem(GetRivalStakeAdvice(rival, StakeLevel::None, StakeLevel::Disclosure), NewsType::Advice, NewsStyle::Normal, {}); break;
		case 1: AddNewsItem(GetRivalStakeAdvice(rival, StakeLevel::Tender, StakeLevel::Control), NewsType::Advice, NewsStyle::Normal, {}); break;
		case 2: AddNewsItem(GetListingAdvice(local), NewsType::Advice, NewsStyle::Normal, {}); break;
		case 3: AdviseMissedDividend(local, Money{123'456}, SharePrice{SHARE_PRICE_SCALE / 4}, true, false); break;
		case 4: AdviseMissedDividend(local, Money{123'456}, SharePrice{SHARE_PRICE_SCALE / 4}, false, false); break;
		default: AddNewsItem(GetStakeNews(local, rival, StakeLevel::Insider, StakeLevel::Tender), NewsType::Economy, NewsStyle::Normal, {}); break;
	}
}
