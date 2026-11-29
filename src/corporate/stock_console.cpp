/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file stock_console.cpp Developer console command "stock": read the stock exchange through its
 * queries and post its real commands on behalf of a company.
 *
 * In single player it posts the commands as any company, as the "switch company" cheat would let a
 * player do. In a network game only as the local company (company "me"), exactly as the player's
 * windows post them: the server checks every command again. It does nothing the commands do not do
 * themselves. Headless test games drive the exchange with it from console scripts, the multiplayer
 * check from a client (see docs/magnate/DEV_NOTES.md).
 */

#include "../stdafx.h"
#include "corporate_text.h"
#include "stock_base.h"
#include "stock_cmd.h"
#include "stock_func.h"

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

/** Decimal digits of a #SharePrice below one pound. */
static constexpr int SHARE_PRICE_DECIMALS = 6;

/**
 * Parse a company id as the console shows them (company 1 is CompanyID 0), or "me" for the local company.
 * @param arg The argument.
 * @return The company, if it exists.
 */
static std::optional<CompanyID> ParseConsoleCompany(std::string_view arg)
{
	if (arg == "me") return Company::IsValidID(_local_company) ? std::optional<CompanyID>{_local_company} : std::nullopt;
	const std::optional<uint32_t> number = ParseInteger(arg);
	if (!number.has_value() || *number < 1 || *number > MAX_COMPANIES) return std::nullopt;
	const CompanyID company{static_cast<CompanyID::BaseType>(*number - 1)};
	if (!Company::IsValidID(company)) return std::nullopt;
	return company;
}

/**
 * Parse an amount of pounds with up to six decimals into a share price, e.g. "0.25".
 * @param arg The argument.
 * @return The price, if the argument is a valid non-negative amount.
 */
static std::optional<SharePrice> ParseConsoleSharePrice(std::string_view arg)
{
	const std::optional<int64_t> units = ParseDecimal(arg, SHARE_PRICE_DECIMALS);
	if (!units.has_value() || *units > STOCK_MAX_PRICE.base()) return std::nullopt;
	return SharePrice{*units};
}

/**
 * Parse an amount, or "max" for the largest amount the exchange accepts now.
 * @param arg The argument.
 * @param range The accepted range, for "max".
 * @return The amount, if valid.
 */
static std::optional<int64_t> ParseConsoleAmount(std::string_view arg, const StockRange &range)
{
	if (arg == "max") {
		if (range.IsEmpty()) return std::nullopt;
		return range.max;
	}
	return ParseInteger<int64_t>(arg);
}

/**
 * Print a quote.
 * @param quote The quote.
 */
static void PrintQuote(const StockQuote &quote)
{
	if (!quote.IsAllowed()) {
		IConsolePrint(CC_ERROR, "Refused: {}.", GetStockRefusalName(quote.refusal));
		return;
	}
	IConsolePrint(CC_INFO, "Quote: {} shares at {}, value {}, fee {}, company cash {:+}, price after {}.",
			quote.shares.base(), FormatLogPrice(quote.price), quote.value, quote.fee, static_cast<int64_t>(quote.cash), FormatLogPrice(quote.price_after));
}

/**
 * Print the stock of one company through the query interface.
 * @param company The company.
 */
static void PrintCompanyStock(CompanyID company)
{
	const StockQuoteInfo quote = GetStockQuote(company);
	const StockShareholders holders = GetStockShareholders(company);
	IConsolePrint(CC_DEFAULT, "Company {}: {}, price {} (fair {}, sentiment {:+}bp, day {:+}bp), market cap {}, P/E {}, dividend {} (yield {}bp, streak {}), retained earnings {}.",
			company.base() + 1, quote.listed ? "listed" : "unlisted", FormatLogPrice(quote.price), FormatLogPrice(quote.fair_value), quote.sentiment.base(), quote.day_change.base(),
			quote.market_cap, FormatLogMultiple(quote.price_earnings), FormatLogPrice(quote.dividend_per_share), quote.dividend_yield.base(), quote.dividend_record.streak,
			quote.retained_earnings);

	std::string companies;
	for (size_t holder = 0; holder < holders.companies.size(); holder++) {
		if (holders.companies[holder] != 0) companies += fmt::format(" company {}: {}", holder + 1, holders.companies[holder].base());
	}
	IConsolePrint(CC_DEFAULT, "  shares {}: founder {}, public {}{}; fortune {}, founder net worth {}; history {} days, {} months.",
			holders.total.base(), holders.founder.base(), holders.public_float.base(), companies, GetFounderFortune(company), GetFounderNetWorth(company),
			GetStockPriceHistory(company, StockHistoryPeriod::Daily).size(), GetStockPriceHistory(company, StockHistoryPeriod::Monthly).size());
}

/** Print every company's stock and the retired founders. */
static void PrintMarket()
{
	for (const Company *c : Company::Iterate()) PrintCompanyStock(c->index);
	for (const RetiredFounder &founder : GetRetiredFounders()) {
		IConsolePrint(CC_DEFAULT, "Retired: {} of {} (company {}), net worth {}, {} in {}.", GetRetiredFounderName(founder), GetRetiredCompanyName(founder),
				founder.company.base() + 1, founder.net_worth, to_underlying(founder.exit), founder.year);
	}
}

/**
 * Post a command as a company and report the outcome.
 * @param company The company to act for.
 * @param quote The quote the exchange gives the action now.
 * @param post Posts the command; returns whether it succeeded.
 */
template <typename TPost>
static void PostAs(CompanyID company, const StockQuote &quote, TPost &&post)
{
	PrintQuote(quote);
	AutoRestoreBackup cur_company(_current_company, company);
	const bool succeeded = post();
	if (succeeded) {
		IConsolePrint(CC_INFO, _networking ? "Command sent to the server." : "Command executed.");
	} else if (_pause_mode.Any()) {
		/* A loaded game is still paused while scripts/game_start.scr runs; schedule actions for the next month instead. */
		IConsolePrint(CC_ERROR, "Command failed: the game is paused.");
	} else {
		IConsolePrint(CC_ERROR, "Command failed.");
	}
}

/** Print the usage of the stock console command. */
static void PrintStockHelp()
{
	IConsolePrint(CC_HELP, "Developer access to the stock exchange. Company ids as in the company list (company 1 is 1), 'me' for your own.");
	IConsolePrint(CC_HELP, "Single player: acts for any company. Network game: only for your own company, which the server checks.");
	IConsolePrint(CC_HELP, "  stock info [<company>]                      show quotes, shareholders, fortunes and retired founders");
	IConsolePrint(CC_HELP, "  stock ipo|issue|buyback <company> <shares>  capital actions; 'max' for the largest amount allowed now");
	IConsolePrint(CC_HELP, "  stock inject <company> <money>              founder capital injection from the fortune");
	IConsolePrint(CC_HELP, "  stock dividend <company> <pounds>           quarterly dividend per share, e.g. 0.25");
	IConsolePrint(CC_HELP, "  stock buy|sell <company> <issuer> <shares>  trade against the public float; 'max' allowed");
	IConsolePrint(CC_HELP, "  stock merge <company> <target>              merge a company controlled with more than 50 %");
}

/**
 * Run a capital action from the console.
 * @param company The acting company.
 * @param action The action.
 * @param arg The amount argument.
 * @return True when the arguments were valid.
 */
static bool RunCapitalAction(CompanyID company, StockCapitalAction action, std::string_view arg)
{
	std::optional<int64_t> amount;
	if (action == StockCapitalAction::SetDividend) {
		const std::optional<SharePrice> dividend = ParseConsoleSharePrice(arg);
		if (dividend.has_value()) amount = dividend->base();
	} else {
		amount = ParseConsoleAmount(arg, GetStockCapitalActionRange(company, action, StockQueryBasis::Now));
	}
	if (!amount.has_value()) {
		IConsolePrint(CC_ERROR, "Invalid amount '{}' (or no amount is possible now: {}).", arg, GetStockRefusalName(QuoteStockCapitalAction(company, action, 1, StockQueryBasis::Now).refusal));
		return true;
	}
	PostAs(company, QuoteStockCapitalAction(company, action, *amount, StockQueryBasis::Now), [&]() { return Command<CMD_STOCK_CAPITAL>::Post(STR_ERROR_STOCK_ACTION_FAILED, action, *amount); });
	return true;
}

/**
 * The console command "stock".
 * @param argv The arguments.
 * @return False when the usage should be shown.
 */
static bool ConStock(std::span<std::string_view> argv)
{
	if (argv.size() < 2) {
		PrintStockHelp();
		return true;
	}
	const std::string_view verb = argv[1];

	if (verb == "info") {
		if (argv.size() == 2) {
			PrintMarket();
			return true;
		}
		const std::optional<CompanyID> company = ParseConsoleCompany(argv[2]);
		if (!company.has_value()) return false;
		PrintCompanyStock(*company);
		return true;
	}

	if (argv.size() < 4) {
		PrintStockHelp();
		return true;
	}
	const std::optional<CompanyID> company = ParseConsoleCompany(argv[2]);
	if (!company.has_value()) {
		IConsolePrint(CC_ERROR, "Company '{}' does not exist.", argv[2]);
		return true;
	}
	if (_networking && *company != _local_company) {
		IConsolePrint(CC_ERROR, "In a network game the stock developer commands act for your own company only ('me').");
		return true;
	}

	if (verb == "ipo") return RunCapitalAction(*company, StockCapitalAction::Ipo, argv[3]);
	if (verb == "issue") return RunCapitalAction(*company, StockCapitalAction::Issue, argv[3]);
	if (verb == "buyback") return RunCapitalAction(*company, StockCapitalAction::Buyback, argv[3]);
	if (verb == "inject") return RunCapitalAction(*company, StockCapitalAction::InjectFortune, argv[3]);
	if (verb == "dividend") return RunCapitalAction(*company, StockCapitalAction::SetDividend, argv[3]);

	const std::optional<CompanyID> other = ParseConsoleCompany(argv[3]);
	if (!other.has_value()) {
		IConsolePrint(CC_ERROR, "Company '{}' does not exist.", argv[3]);
		return true;
	}

	if (verb == "merge") {
		PostAs(*company, QuoteStockMerger(*company, *other, StockQueryBasis::Now), [&]() { return Command<CMD_STOCK_CONTROL>::Post(STR_ERROR_STOCK_ACTION_FAILED, StockControlAction::Merge, *other); });
		return true;
	}

	if ((verb == "buy" || verb == "sell") && argv.size() >= 5) {
		const StockTradeAction action = verb == "buy" ? StockTradeAction::Buy : StockTradeAction::Sell;
		const std::optional<int64_t> shares = ParseConsoleAmount(argv[4], GetStockTradeRange(*company, action, *other));
		if (!shares.has_value()) {
			IConsolePrint(CC_ERROR, "Invalid share count '{}' (or no trade is possible now: {}).", argv[4], GetStockRefusalName(QuoteStockTrade(*company, action, *other, ShareCount{1}).refusal));
			return true;
		}
		PostAs(*company, QuoteStockTrade(*company, action, *other, ShareCount{*shares}), [&]() { return Command<CMD_STOCK_TRADE>::Post(STR_ERROR_STOCK_ACTION_FAILED, action, *other, ShareCount{*shares}); });
		return true;
	}

	PrintStockHelp();
	return true;
}

/** Register the console command of the stock exchange. */
void RegisterStockConsoleCommands()
{
	IConsole::CmdRegister("stock", ConStock);
}
