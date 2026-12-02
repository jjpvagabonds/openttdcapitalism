/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file bank_console.cpp Developer console command "bank": read the banks and the ratings through
 * their queries and post the banks' real command on behalf of a company.
 *
 * As the "stock" command: in single player it acts for any company, in a network game only for the
 * local company ("me"), whose commands the server checks again. Headless test games drive the banks
 * with it from console scripts (dev/bank_scenario.sh).
 */

#include "../stdafx.h"
#include "bank_base.h"
#include "bank_cmd.h"
#include "corporate_text.h"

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
static std::optional<CompanyID> ParseBankConsoleCompany(std::string_view arg)
{
	if (arg == "me") return Company::IsValidID(_local_company) ? std::optional<CompanyID>{_local_company} : std::nullopt;
	const std::optional<uint32_t> number = ParseInteger(arg);
	if (!number.has_value() || *number < 1 || *number > MAX_COMPANIES) return std::nullopt;
	const CompanyID company{static_cast<CompanyID::BaseType>(*number - 1)};
	if (!Company::IsValidID(company)) return std::nullopt;
	return company;
}

/**
 * Parse a bank by its short name.
 * @param arg The argument: crown, union or meridian.
 * @return The bank, if known.
 */
static std::optional<Lender> ParseBankConsoleLender(std::string_view arg)
{
	for (const LenderProfile &profile : _lender_profiles) {
		if (arg == profile.save_key) return profile.lender;
	}
	return std::nullopt;
}

/**
 * Print a company's rating, balance sheet and facilities through the query interface.
 * @param company The company.
 */
static void PrintCompanyCredit(CompanyID company)
{
	const CreditRatingInfo rating = GetCreditRating(company, StockQueryBasis::Now);
	const BalanceSheetSummary sheet = GetBalanceSheetSummary(GetCompanyBalanceSheet(company, StockQueryBasis::Now));
	IConsolePrint(CC_DEFAULT, "Company {}: rated {} (score {}, upgrade at {}, downgrade below {}; now {}), spread {}, valuation {:+}bp{}.", company.base() + 1,
			GetCreditGradeName(rating.grade), rating.score, rating.upgrade_score, rating.downgrade_score, rating.now.score, FormatLogPercent(rating.spread),
			rating.valuation_adjustment.base(), rating.in_arrears ? fmt::format(", in arrears {} for {} months", FormatLogMoney(rating.arrears), rating.arrears_months) : std::string{});
	std::string components;
	for (const CreditComponentScore &component : rating.now.components) {
		components += fmt::format(" {} {}/{} ({}bp)", GetCreditComponentName(component.component), component.points, component.max_points, component.value);
	}
	IConsolePrint(CC_DEFAULT, "  now:{}.", components);
	IConsolePrint(CC_DEFAULT, "  assets {}, debt {} (net {}), net assets {}, asset value {}, EBIT {}, interest {} a year, leverage {}bp.", FormatLogMoney(sheet.total_assets),
			FormatLogMoney(sheet.total_debt), FormatLogMoney(sheet.net_debt), FormatLogMoney(sheet.net_assets), FormatLogMoney(sheet.asset_value), FormatLogMoney(sheet.ebit),
			FormatLogMoney(sheet.annual_interest_cost), sheet.leverage);
	for (const LenderProfile &profile : _lender_profiles) {
		const BankFacilityTerms terms = GetBankFacilityTerms(company, profile.lender, StockQueryBasis::Now);
		IConsolePrint(CC_DEFAULT, "  {}: drawn {}, available {} (limit {}, ceiling {}, line {}), rate {} now {}, {}{}{}.", profile.save_key, FormatLogMoney(terms.drawn),
				FormatLogMoney(terms.available), FormatLogMoney(terms.limit.limit), FormatLogMoney(terms.limit.ceiling), FormatLogMoney(terms.limit.line),
				FormatLogPercent(terms.rate_charged), FormatLogPercent(terms.rate_now.total), terms.draw_refusal == BankRefusal::None ? "lends" : GetBankRefusalName(terms.draw_refusal),
				terms.due > 0 ? fmt::format(", {} due in {} months", FormatLogMoney(terms.due), terms.due_months) : std::string{}, terms.called ? ", called" : "");
	}
}

/**
 * Post the bank command as a company and report the outcome.
 * @param company The company to act for.
 * @param lender The bank.
 * @param action Draw or repay.
 * @param amount The principal.
 */
static void PostBankAction(CompanyID company, Lender lender, BankAction action, Money amount)
{
	const BankPreview preview = PreviewBankAction(company, lender, action, amount, StockQueryBasis::Now);
	if (!preview.quote.IsAllowed()) {
		IConsolePrint(CC_ERROR, "Refused: {}.", GetBankRefusalName(preview.quote.refusal));
		return;
	}
	IConsolePrint(CC_INFO, "Quote: {} {} at {}{}; afterwards drawn {}, total debt {}, interest {} a month, rated {}{}.", action == BankAction::Draw ? "draw" : "repay",
			FormatLogMoney(amount), FormatLogPercent(preview.quote.rate),
			preview.quote.interest > 0 ? fmt::format(" with {} interest accrued this month", FormatLogMoney(preview.quote.interest)) : std::string{},
			FormatLogMoney(preview.drawn_after), FormatLogMoney(preview.total_debt_after),
			FormatLogMoney(preview.monthly_interest_after), GetCreditGradeName(preview.grade_after), preview.loan_called ? ", a bank calls its loan" : "");
	AutoRestoreBackup cur_company(_current_company, company);
	if (Command<CMD_BANK_FACILITY>::Post(STR_ERROR_BANK_ACTION_FAILED, action, lender, amount)) {
		IConsolePrint(CC_INFO, _networking ? "Command sent to the server." : "Command executed.");
	} else {
		IConsolePrint(CC_ERROR, _pause_mode.Any() ? "Command failed: the game is paused." : "Command failed.");
	}
}

/** Print the usage of the bank console command. */
static void PrintBankHelp()
{
	IConsolePrint(CC_HELP, "Developer access to the banks. Company ids as in the company list (company 1 is 1), 'me' for your own; banks: crown, union, meridian.");
	IConsolePrint(CC_HELP, "Single player: acts for any company. Network game: only for your own company, which the server checks.");
	IConsolePrint(CC_HELP, "  bank info [<company>]                        rating, balance sheet and facilities");
	IConsolePrint(CC_HELP, "  bank draw <company> <bank> <amount>|max      borrow; 'max' for the most the bank lends now");
	IConsolePrint(CC_HELP, "  bank repay <company> <bank> <amount>|all|overdue  repay (overdue amounts first); 'all': as much as owed and payable, 'overdue': what is overdue");
}

/**
 * The console command "bank".
 * @param argv The arguments.
 * @return Always true; the usage is printed for invalid arguments.
 */
static bool ConBank(std::span<std::string_view> argv)
{
	if (argv.size() < 2) {
		PrintBankHelp();
		return true;
	}
	const std::string_view verb = argv[1];
	if (verb == "info") {
		if (argv.size() == 2) {
			for (const Company *c : Company::Iterate()) PrintCompanyCredit(c->index);
			return true;
		}
		const std::optional<CompanyID> company = ParseBankConsoleCompany(argv[2]);
		if (company.has_value()) PrintCompanyCredit(*company);
		return true;
	}
	if ((verb != "draw" && verb != "repay") || argv.size() < 5) {
		PrintBankHelp();
		return true;
	}
	const std::optional<CompanyID> company = ParseBankConsoleCompany(argv[2]);
	const std::optional<Lender> lender = ParseBankConsoleLender(argv[3]);
	if (!company.has_value() || !lender.has_value()) {
		IConsolePrint(CC_ERROR, "Unknown company '{}' or bank '{}'.", argv[2], argv[3]);
		return true;
	}
	if (_networking && *company != _local_company) {
		IConsolePrint(CC_ERROR, "In a network game the bank developer commands act for your own company only ('me').");
		return true;
	}
	const BankAction action = verb == "draw" ? BankAction::Draw : BankAction::Repay;
	Money amount = 0;
	if (action == BankAction::Repay && argv[4] == "overdue") {
		amount = GetBankFacilityTerms(*company, *lender, StockQueryBasis::Now).arrears;
		if (amount <= 0) {
			IConsolePrint(CC_INFO, "Nothing is overdue to {}.", GetLenderName(*lender));
			return true;
		}
	} else if (argv[4] == "max" || argv[4] == "all") {
		const BankRange range = GetBankActionRange(*company, *lender, action, StockQueryBasis::Now);
		if (range.IsEmpty()) {
			IConsolePrint(CC_ERROR, "No amount is possible now: {}.", GetBankRefusalName(range.refusal));
			return true;
		}
		amount = range.max;
	} else {
		const std::optional<int64_t> parsed = ParseInteger<int64_t>(argv[4]);
		if (!parsed.has_value()) {
			IConsolePrint(CC_ERROR, "Invalid amount '{}'.", argv[4]);
			return true;
		}
		amount = *parsed;
	}
	PostBankAction(*company, *lender, action, amount);
	return true;
}

/** Register the console command of the banks. */
void RegisterBankConsoleCommands()
{
	IConsole::CmdRegister("bank", ConBank);
}
