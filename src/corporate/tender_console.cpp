/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file tender_console.cpp Developer console command "tender": read the open offers, estimates and
 * defence costs through their queries and post the real command on behalf of a company.
 *
 * As the "debt" command: in single player it acts for any company, in a network game only for the local
 * company ("me"), whose commands the server checks again. Headless test games drive tender offers with
 * it from console scripts (dev/tender_scenario.sh). "first" names the company's first open offer (raise,
 * withdraw) or the first open offer for shares it holds (tender, untender).
 */

#include "../stdafx.h"
#include "bank_func.h"
#include "corporate_text.h"
#include "tender_base.h"
#include "tender_cmd.h"

#include "../command_func.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../console_func.h"
#include "../console_internal.h"
#include "../core/backup_type.hpp"
#include "../core/string_consumer.hpp"
#include "../network/network.h"
#include "../openttd.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Parse a company id as the console shows them (company 1 is CompanyID 0), or "me" for the local company.
 * @param arg The argument.
 * @return The company, if it exists.
 */
static std::optional<CompanyID> ParseTenderConsoleCompany(std::string_view arg)
{
	if (arg == "me") return Company::IsValidID(_local_company) ? std::optional<CompanyID>{_local_company} : std::nullopt;
	const std::optional<uint32_t> number = ParseInteger(arg);
	if (!number.has_value() || *number < 1 || *number > MAX_COMPANIES) return std::nullopt;
	const CompanyID company{static_cast<CompanyID::BaseType>(*number - 1)};
	if (!Company::IsValidID(company)) return std::nullopt;
	return company;
}

/** Print the usage of the command. */
static void PrintTenderHelp()
{
	IConsolePrint(CC_HELP, "Developer access to tender offers. Company ids as in the company list, 'me' for your own; banks: union, meridian.");
	IConsolePrint(CC_HELP, "Single player: acts for any company. Network game: only for your own company.");
	IConsolePrint(CC_HELP, "  tender info [<company>]                                   open offers (as the company sees them) and failed bidders waiting");
	IConsolePrint(CC_HELP, "  tender estimate <target> <price>                          what the public would tender at a price");
	IConsolePrint(CC_HELP, "  tender defence <target>                                   what each defence costs the target now");
	IConsolePrint(CC_HELP, "  tender launch <bidder> <target> <price> <shares> <condition> [<bank> <amount>|max]");
	IConsolePrint(CC_HELP, "      price: pounds with decimals, 'min', 'min+<bp>' or 'max' (where the whole float tenders); shares: a number or 'max'; condition: 'none', 'control' or basis points");
	IConsolePrint(CC_HELP, "  tender raise <bidder> <offer>|first <price> <shares>|same|max <condition>|same [<bank> <amount>|max]");
	IConsolePrint(CC_HELP, "  tender withdraw <bidder> <offer>|first                    withdraw an outbid offer");
	IConsolePrint(CC_HELP, "  tender tender <holder> <offer>|first <shares>|all          tender shares (replaces the earlier tender)");
	IConsolePrint(CC_HELP, "  tender untender <holder> <offer>|first                    take the tendered shares back");
}

/**
 * Report the outcome of a posted command.
 * @param posted Whether the command was posted (and, in single player, executed).
 */
static void ReportTenderPosted(bool posted)
{
	if (posted) {
		IConsolePrint(CC_INFO, _networking ? "Command sent to the server." : "Command executed.");
	} else {
		IConsolePrint(CC_ERROR, _pause_mode.Any() ? "Command failed: the game is paused." : "Command failed.");
	}
}

/**
 * Parse a price: pounds with up to two decimals, "min" (the lowest price allowed now), "min+<bp>" or "max"
 * (the highest price allowed now: the one at which the whole float tenders, TenderQuote::max_price).
 * @param arg The argument.
 * @param min The lowest price allowed now.
 * @param max The highest price allowed now.
 * @return The price, if valid.
 */
static std::optional<SharePrice> ParseTenderPrice(std::string_view arg, SharePrice min, SharePrice max)
{
	if (arg == "min") return min;
	if (arg == "max") return max;
	if (arg.starts_with("min+")) {
		const std::optional<int32_t> extra = ParseInteger<int32_t>(arg.substr(4));
		if (!extra.has_value()) return std::nullopt;
		return ScaleSharePrice(min, BasisPoints{BASIS_POINTS_PER_UNIT + *extra}, Rounding::Up);
	}
	const std::optional<int64_t> hundredths = ParseDecimal(arg, 2);
	if (!hundredths.has_value()) return std::nullopt;
	return SharePrice{*hundredths * (SHARE_PRICE_SCALE / 100)};
}

/**
 * Parse a condition: "none", "control" (more than half) or basis points.
 * @param arg The argument.
 * @return The condition, if valid.
 */
static std::optional<BasisPoints> ParseTenderCondition(std::string_view arg)
{
	if (arg == "none") return BASIS_POINTS_NONE;
	if (arg == "control") return GetStakeThreshold(StakeLevel::Control);
	const std::optional<int32_t> bp = ParseInteger<int32_t>(arg);
	if (!bp.has_value()) return std::nullopt;
	return BasisPoints{*bp};
}

/**
 * Parse a bank by its short name.
 * @param arg The argument: union or meridian.
 * @return The bank, if known.
 */
static std::optional<Lender> ParseTenderLender(std::string_view arg)
{
	for (const LenderProfile &profile : _lender_profiles) {
		if (arg == profile.save_key) return profile.lender;
	}
	return std::nullopt;
}

/**
 * Print every open offer as a company sees it.
 * @param viewer The company; invalid for a neutral view.
 */
static void PrintTenderOffers(CompanyID viewer)
{
	const std::vector<TenderOfferInfo> offers = GetTenderOffers(viewer);
	if (offers.empty()) IConsolePrint(CC_INFO, "No open tender offers.");
	for (const TenderOfferInfo &info : offers) {
		const TenderOffer &o = info.offer;
		IConsolePrint(CC_INFO, "Offer #{} of company {} for company {}: {} shares at {} ({} over the market {}, {} over fair value {}), condition more than {}, closes in {} month(s){}",
				o.id, o.bidder.base() + 1, o.target.base() + 1, o.sought.base(), FormatLogPrice(o.price), FormatLogPercent(info.premium_market), FormatLogPrice(info.market_price),
				FormatLogPercent(info.premium_fair), FormatLogPrice(info.fair_value), FormatLogPercent(o.condition), info.months_left, info.best ? ", best offer" : "");
		IConsolePrint(CC_INFO, "  escrow {}, financed {} by {}, {} raise(s) left; bidder holds {}, {} if filled; public expected to tender {} ({}..{}), companies tendered {}; chance of success {}; quoted price {}",
				FormatLogMoney(o.escrow), FormatLogMoney(o.borrowed), o.lender == Lender::End ? std::string_view{"nobody"} : GetLenderName(o.lender), info.raises_left,
				FormatLogPercent(info.bidder_stake), FormatLogPercent(info.stake_if_filled), FormatLogPercent(info.acceptance.expected), FormatLogPercent(info.acceptance.low),
				FormatLogPercent(info.acceptance.high), info.companies_tendered.base(), FormatLogPercent(info.success_chance), FormatLogPrice(info.quoted_price));
		if (viewer != CompanyID::Invalid() && info.viewer_held > 0) {
			IConsolePrint(CC_INFO, "  company {} holds {} ({} free), tendered {}", viewer.base() + 1, info.viewer_held.base(), info.viewer_free.base(), info.viewer_tendered.base());
		}
	}
}

/**
 * Print what each defence would cost a company now.
 * @param target The company.
 */
static void PrintTenderDefence(CompanyID target)
{
	const TenderDefenceCosts costs = GetTenderDefenceCosts(target);
	if (!costs.in_play) {
		IConsolePrint(CC_INFO, "Company {} is not in play.", target.base() + 1);
		return;
	}
	IConsolePrint(CC_INFO, "Company {}: market price {}, quoted {}; best offer {} of company {} (condition more than {}, chance {})", target.base() + 1, FormatLogPrice(costs.market_price),
			FormatLogPrice(costs.quoted_price), FormatLogPrice(costs.best_offer), costs.best_bidder.base() + 1, FormatLogPercent(costs.best_condition), FormatLogPercent(costs.best_success_chance));
	IConsolePrint(CC_INFO, "  injection: fortune {} buys {} founder shares at {}, costing the score {}; the best bidder would then hold {} if filled", FormatLogMoney(costs.fortune),
			costs.injection_shares.base(), FormatLogPrice(costs.injection_price), FormatLogMoney(costs.injection_score_cost), FormatLogPercent(costs.best_stake_if_filled_after_injection));
	if (costs.buyback.IsEmpty()) {
		IConsolePrint(CC_INFO, "  buyback: refused ({})", GetStockRefusalName(costs.buyback.refusal));
	} else {
		IConsolePrint(CC_INFO, "  buyback: up to {} shares this month for {} ({} over the market price)", costs.buyback.max, FormatLogMoney(costs.buyback_cost), FormatLogPercent(costs.buyback_premium));
	}
	IConsolePrint(CC_INFO, "  dividend: up to {} per share; issue: {}", FormatLogPrice(SharePrice{costs.dividend.IsEmpty() ? 0 : costs.dividend.max}), GetStockRefusalName(costs.issue_refusal));
}

/**
 * Quote and post a tender action for a company.
 * @param company The acting company.
 * @param request The action.
 */
static void PostTender(CompanyID company, const TenderRequest &request)
{
	const TenderPreview preview = PreviewTenderAction(company, request);
	if (!preview.quote.IsAllowed()) {
		IConsolePrint(CC_ERROR, "Refused: {}{}.", GetTenderRefusalName(preview.quote.refusal),
				preview.quote.refusal == TenderRefusal::FinancingRefused ? fmt::format(" ({})", GetBankRefusalName(preview.quote.bank_refusal)) : std::string{});
		return;
	}
	if (request.action == TenderAction::Launch || request.action == TenderAction::Raise) {
		IConsolePrint(CC_INFO, "Quote: {} shares at {} (minimum {}), escrow {}, fee {}, borrowed {} (the bank would lend up to {}), cash needed {}; public expected to tender {} ({}..{}); chance of success {}; closes {}",
				request.shares.base(), FormatLogPrice(request.price), FormatLogPrice(preview.quote.min_price), FormatLogMoney(preview.quote.consideration), FormatLogMoney(preview.quote.fee),
				FormatLogMoney(preview.quote.borrow), FormatLogMoney(preview.quote.borrow_limit), FormatLogMoney(preview.quote.cash_needed), FormatLogPercent(preview.acceptance.expected),
				FormatLogPercent(preview.acceptance.low), FormatLogPercent(preview.acceptance.high), FormatLogPercent(preview.success_chance), preview.quote.closes);
	}
	AutoRestoreBackup cur_company(_current_company, company);
	ReportTenderPosted(Command<CMD_TENDER_OFFER>::Post(STR_ERROR_TENDER_ACTION_FAILED, request.action, request.offer, request.target, request.price, request.shares, request.condition,
			request.lender, request.borrow));
}

/**
 * Pick an offer: a number, or "first" for the first open offer that matches.
 * @param arg The argument.
 * @param match Whether an offer is the one "first" means.
 * @return The offer; zero when none.
 */
template <typename TMatch>
static uint32_t ParseTenderOffer(std::string_view arg, TMatch &&match)
{
	if (arg == "first") {
		for (const TenderOffer &offer : _tender_book.offers) {
			if (match(offer)) return offer.id;
		}
		return 0;
	}
	return ParseInteger<uint32_t>(arg).value_or(0);
}

/**
 * Read the optional financing of a launch or a raise: a bank and an amount or "max".
 * @param argv The arguments.
 * @param index Where the bank's name would be.
 * @param company The bidder.
 * @param request The action, to complete; its terms are set.
 * @return False after printing an error.
 */
static bool ParseTenderFinancing(std::span<std::string_view> argv, size_t index, CompanyID company, TenderRequest &request)
{
	if (argv.size() <= index) return true;
	const std::optional<Lender> lender = ParseTenderLender(argv[index]);
	if (!lender.has_value() || argv.size() <= index + 1) {
		IConsolePrint(CC_ERROR, "Financing: <bank> <amount>|max with bank union or meridian.");
		return false;
	}
	request.lender = *lender;
	if (argv[index + 1] == "max") {
		/* As much as the bank lends and the escrow needs. */
		TenderRequest probe = request;
		probe.borrow = 0;
		const TenderQuote quote = QuoteTenderAction(company, probe);
		request.borrow = std::min(quote.borrow_limit, quote.escrow_added);
		return true;
	}
	request.borrow = ParseInteger<int64_t>(argv[index + 1]).value_or(0);
	return true;
}

/**
 * The console command "tender".
 * @param argv The arguments.
 * @return Always true.
 */
static bool ConTender(std::span<std::string_view> argv)
{
	if (argv.size() < 2) {
		PrintTenderHelp();
		return true;
	}
	const std::string_view verb = argv[1];
	if (verb == "info") {
		const std::optional<CompanyID> viewer = argv.size() > 2 ? ParseTenderConsoleCompany(argv[2]) : std::nullopt;
		PrintTenderOffers(viewer.value_or(CompanyID::Invalid()));
		for (const TenderCooldown &cooldown : _tender_book.cooldowns) {
			IConsolePrint(CC_INFO, "Company {} may bid for company {} again from {}.", cooldown.bidder.base() + 1, cooldown.target.base() + 1, cooldown.until);
		}
		return true;
	}
	if (argv.size() < 3) {
		PrintTenderHelp();
		return true;
	}
	const std::optional<CompanyID> company = ParseTenderConsoleCompany(argv[2]);
	if (!company.has_value()) {
		IConsolePrint(CC_ERROR, "Unknown company '{}'.", argv[2]);
		return true;
	}
	if (verb == "estimate" && argv.size() >= 4) {
		const std::optional<SharePrice> price = ParseTenderPrice(argv[3], SharePrice{0}, SharePrice{0});
		const TenderAcceptanceEstimate estimate = GetTenderAcceptanceEstimate(*company, price.value_or(SharePrice{0}));
		IConsolePrint(CC_INFO, "At {} the public weighs the offer against {} (loyalty {}): premium {}, expected to tender {} of the float ({}..{}).", FormatLogPrice(price.value_or(SharePrice{0})),
				FormatLogPrice(estimate.reservation_price), FormatLogPercent(estimate.loyalty), FormatLogPercent(estimate.premium), FormatLogPercent(estimate.expected),
				FormatLogPercent(estimate.low), FormatLogPercent(estimate.high));
		return true;
	}
	if (verb == "defence") {
		PrintTenderDefence(*company);
		return true;
	}
	if (_networking && *company != _local_company) {
		IConsolePrint(CC_ERROR, "In a network game the tender developer commands act for your own company only ('me').");
		return true;
	}

	TenderRequest request;
	request.actor = *company;
	if (verb == "launch" && argv.size() >= 7) {
		const std::optional<CompanyID> target = ParseTenderConsoleCompany(argv[3]);
		if (!target.has_value()) {
			IConsolePrint(CC_ERROR, "Unknown company '{}'.", argv[3]);
			return true;
		}
		request.action = TenderAction::Launch;
		request.target = *target;
		/* A probe gives the lowest price and the shares there are to seek. */
		TenderRequest probe = request;
		probe.price = SharePrice{1};
		probe.shares = ShareCount{1};
		const TenderQuote bounds = QuoteTenderAction(*company, probe);
		const std::optional<SharePrice> price = ParseTenderPrice(argv[4], bounds.min_price, bounds.max_price);
		const std::optional<BasisPoints> condition = ParseTenderCondition(argv[6]);
		if (!price.has_value() || !condition.has_value()) {
			PrintTenderHelp();
			return true;
		}
		request.price = *price;
		request.shares = argv[5] == "max" ? bounds.available : ShareCount{ParseInteger<int64_t>(argv[5]).value_or(0)};
		request.condition = *condition;
		if (!ParseTenderFinancing(argv, 7, *company, request)) return true;
		PostTender(*company, request);
		return true;
	}
	if (verb == "raise" && argv.size() >= 7) {
		request.action = TenderAction::Raise;
		request.offer = ParseTenderOffer(argv[3], [&](const TenderOffer &offer) { return offer.bidder == *company; });
		const TenderOffer *offer = _tender_book.Find(request.offer);
		if (offer == nullptr) {
			IConsolePrint(CC_ERROR, "No such offer of company {}.", company->base() + 1);
			return true;
		}
		TenderRequest probe = request;
		probe.price = offer->price;
		probe.shares = offer->sought;
		probe.condition = offer->condition;
		const TenderQuote bounds = QuoteTenderAction(*company, probe);
		const std::optional<SharePrice> price = argv[4] == "same" ? std::optional<SharePrice>{offer->price} : ParseTenderPrice(argv[4], bounds.min_price, bounds.max_price);
		const std::optional<BasisPoints> condition = argv[6] == "same" ? std::optional<BasisPoints>{offer->condition} : ParseTenderCondition(argv[6]);
		if (!price.has_value() || !condition.has_value()) {
			PrintTenderHelp();
			return true;
		}
		request.price = *price;
		request.shares = argv[5] == "same" ? offer->sought : (argv[5] == "max" ? bounds.available : ShareCount{ParseInteger<int64_t>(argv[5]).value_or(0)});
		request.condition = *condition;
		request.lender = offer->lender;
		if (!ParseTenderFinancing(argv, 7, *company, request)) return true;
		PostTender(*company, request);
		return true;
	}
	if (verb == "withdraw" && argv.size() >= 4) {
		request.action = TenderAction::Withdraw;
		request.offer = ParseTenderOffer(argv[3], [&](const TenderOffer &offer) { return offer.bidder == *company; });
		PostTender(*company, request);
		return true;
	}
	if ((verb == "tender" && argv.size() >= 5) || (verb == "untender" && argv.size() >= 4)) {
		const bool tender = verb == "tender";
		request.action = tender ? TenderAction::Tender : TenderAction::Untender;
		request.offer = ParseTenderOffer(argv[3], [&](const TenderOffer &offer) {
			if (offer.bidder == *company) return false;
			return tender ? GetStockShareholders(offer.target).companies[company->base()] > 0 : offer.tendered[*company] > 0;
		});
		if (tender) {
			const TenderHolderView view = GetTenderHolderView(*company, request.offer);
			request.shares = argv[4] == "all" ? view.free : ShareCount{ParseInteger<int64_t>(argv[4]).value_or(0)};
		}
		PostTender(*company, request);
		return true;
	}
	PrintTenderHelp();
	return true;
}

/** Register the console command of tender offers. */
void RegisterTenderConsoleCommands()
{
	IConsole::CmdRegister("tender", ConTender);
}
