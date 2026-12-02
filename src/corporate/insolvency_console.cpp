/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file insolvency_console.cpp Developer console command "insolvency": read the ladder through its
 * queries and post the court's command (and upstream's purchase of a company in liquidation) on behalf
 * of a company.
 *
 * As the "debt" command: in single player it acts for any company, in a network game only for the
 * local company ("me"). Headless test games drive the ladder with it (dev/insolvency_scenario.sh).
 */

#include "../stdafx.h"
#include "corporate_text.h"
#include "insolvency_base.h"
#include "insolvency_cmd.h"

#include "../command_func.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../console_func.h"
#include "../console_internal.h"
#include "../core/backup_type.hpp"
#include "../core/string_consumer.hpp"
#include "../economy_cmd.h"
#include "../network/network.h"
#include "../openttd.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Parse a company id as the console shows them (company 1 is CompanyID 0), or "me" for the local company.
 * @param arg The argument.
 * @return The company, if it exists.
 */
static std::optional<CompanyID> ParseInsolvencyConsoleCompany(std::string_view arg)
{
	if (arg == "me") return Company::IsValidID(_local_company) ? std::optional<CompanyID>{_local_company} : std::nullopt;
	const std::optional<uint32_t> number = ParseInteger(arg);
	if (!number.has_value() || *number < 1 || *number > MAX_COMPANIES) return std::nullopt;
	const CompanyID company{static_cast<CompanyID::BaseType>(*number - 1)};
	if (!Company::IsValidID(company)) return std::nullopt;
	return company;
}

/**
 * Format a date for the console.
 * @param date The date.
 * @return "YYYY-MM-DD"; "-" for none.
 */
static std::string FormatInsolvencyConsoleDate(TimerGameEconomy::Date date)
{
	if (date == TimerGameEconomy::Date{}) return "-";
	const TimerGameEconomy::YearMonthDay ymd = TimerGameEconomy::ConvertDateToYMD(date);
	return fmt::format("{}-{:02}-{:02}", ymd.year, ymd.month + 1, ymd.day);
}

/**
 * Describe a creditor for the console.
 * @param creditor The creditor.
 * @return Its name.
 */
static std::string DescribeInsolvencyCreditor(const Creditor &creditor)
{
	switch (creditor.kind) {
		case CreditorKind::Bank: return std::string{GetLenderName(creditor.lender)};
		case CreditorKind::Company: return fmt::format("company {}", creditor.company.base() + 1);
		case CreditorKind::Public: return "the public";
		default: return "-";
	}
}

/**
 * Print where a company stands on the ladder.
 * @param company The company.
 */
static void PrintInsolvencyStatus(CompanyID company)
{
	const InsolvencyStatus s = GetInsolvencyStatus(company, StockQueryBasis::Now);
	if (!s.active) {
		IConsolePrint(CC_DEFAULT, "Company {}: no insolvency ladder (banking is off).", company.base() + 1);
		return;
	}
	IConsolePrint(CC_DEFAULT, "Company {}: {}{}, arrears {} for {} months, deadline {} (in {} months) then {}, may restructure {}{}, filing {}, due soon {}, restructured debt {}.", company.base() + 1,
			GetInsolvencyRungName(s.rung), s.voluntary ? " (filed)" : "", FormatLogMoney(s.arrears), s.arrears_months, FormatInsolvencyConsoleDate(s.deadline), s.months_to_deadline,
			GetInsolvencyRungName(s.next), s.may_restructure ? "yes" : "no", s.restructure_again != TimerGameEconomy::Date{} ? fmt::format(" (from {})", FormatInsolvencyConsoleDate(s.restructure_again)) : std::string{},
			s.file_refusal == InsolvencyRefusal::None ? "allowed" : GetInsolvencyRefusalName(s.file_refusal), FormatLogMoney(s.due_soon), FormatLogMoney(s.restructured_debt));
	if (s.court != CourtRestriction::None || s.dividends_barred) {
		IConsolePrint(CC_DEFAULT, "  restrictions: dividends {}, buybacks {}, mergers {}, borrowing {}, trading {}, ceiling {}, until {}.", s.dividends_barred ? "barred" : "ok",
				s.buybacks_barred ? "barred" : "ok", s.mergers_barred ? "barred" : "ok", s.borrowing_barred ? "barred" : "ok", s.trading_suspended ? "suspended" : "ok",
				s.grade_ceiling == CreditGrade::End ? std::string_view{"none"} : GetCreditGradeName(s.grade_ceiling), FormatInsolvencyConsoleDate(s.restrictions_until));
	}
	if (s.rung == InsolvencyRung::Liquidation) IConsolePrint(CC_DEFAULT, "  liquidation phase {}, price {}, clawed back {}.", to_underlying(s.phase), FormatLogMoney(s.sale_price), FormatLogMoney(s.clawed_back));
	for (const RestructuredLoanInfo &info : GetRestructuredLoans(company)) {
		IConsolePrint(CC_DEFAULT, "  restructured loan #{} of company {}: owed {} ({} to company {}), at {} from {}, next {} on {}, last {}.", info.loan.id, info.loan.debtor.base() + 1,
				FormatLogMoney(info.owed), FormatLogMoney(info.owed_to_viewer), company.base() + 1, FormatLogPercent(info.loan.rate), FormatInsolvencyConsoleDate(info.loan.first_payment),
				FormatLogMoney(info.next_installment), FormatInsolvencyConsoleDate(info.next_payment), FormatInsolvencyConsoleDate(info.loan.maturity));
	}
}

/**
 * Print what a restructuring of a company would do.
 * @param company The company.
 */
static void PrintRestructuringPreview(CompanyID company)
{
	const RestructuringPreview p = PreviewRestructuring(company);
	const RestructuringPlan &plan = p.plan;
	IConsolePrint(CC_DEFAULT, "Company {}: restructuring {} on {}: owed {}, swept {}, termed {} ({} installments of about {} from {} to {} at {}), converted {} into {} new shares, written off {}.",
			company.base() + 1, p.refusal == InsolvencyRefusal::None ? "possible" : GetInsolvencyRefusalName(p.refusal), FormatInsolvencyConsoleDate(p.settlement), FormatLogMoney(plan.owed),
			FormatLogMoney(plan.swept), FormatLogMoney(plan.termed), plan.installments, FormatLogMoney(plan.first_installment), FormatInsolvencyConsoleDate(p.first_payment),
			FormatInsolvencyConsoleDate(p.maturity), FormatLogPercent(p.rate), FormatLogMoney(plan.converted), plan.new_shares.base(), FormatLogMoney(plan.written_off));
	IConsolePrint(CC_DEFAULT, "  equity {} -> {}; founder {} -> {}; creditors {}{}; claw-back {}; collateral expected {}; probation until {}{}.", FormatLogMoney(plan.equity_before),
			FormatLogMoney(plan.equity_after), FormatLogPercent(plan.founder_stake_before), FormatLogPercent(plan.founder_stake_after), FormatLogPercent(plan.creditor_stake),
			plan.lists_company ? " (the court lists the company)" : "", FormatLogMoney(p.clawback), FormatLogMoney(p.collateral_proceeds), FormatInsolvencyConsoleDate(p.probation_until),
			p.controller_after != CompanyID::Invalid() ? fmt::format("; company {} would control it", p.controller_after.base() + 1) : std::string{});
	for (const RestructuringClaimPreview &claim : p.claims) {
		const RestructuringClaimOutcome &o = claim.outcome;
		IConsolePrint(CC_DEFAULT, "  {} ({}): owed {}, swept {}, termed {}, converted {} ({} shares), written off {}.", DescribeInsolvencyCreditor(claim.creditor),
				claim.seniority == DebtSeniority::Junior ? "junior" : "senior", FormatLogMoney(o.owed), FormatLogMoney(o.swept), FormatLogMoney(o.termed), FormatLogMoney(o.converted),
				o.shares.base(), FormatLogMoney(o.written_off));
	}
	for (const auto &[holder, stake] : p.stakes_after) IConsolePrint(CC_DEFAULT, "  company {} would hold {}.", holder.base() + 1, FormatLogPercent(stake));
}

/**
 * Report the outcome of a posted command.
 * @param posted Whether the command was posted (and, in single player, executed).
 */
static void ReportInsolvencyPosted(bool posted)
{
	if (posted) {
		IConsolePrint(CC_INFO, _networking ? "Command sent to the server." : "Command executed.");
	} else {
		IConsolePrint(CC_ERROR, _pause_mode.Any() ? "Command failed: the game is paused." : "Command failed.");
	}
}

/** Print the usage of the command. */
static void PrintInsolvencyHelp()
{
	IConsolePrint(CC_HELP, "Insolvency ladder (developer). Company ids as in the company list; 'me' is your company.");
	IConsolePrint(CC_HELP, "  insolvency info [<company>]                 where a company stands, its restrictions and restructured loans");
	IConsolePrint(CC_HELP, "  insolvency preview <company>                what a restructuring would do to every claim");
	IConsolePrint(CC_HELP, "  insolvency file <company>                   file for restructuring");
	IConsolePrint(CC_HELP, "  insolvency repay <company> <loan>|first <amount>|all   repay a restructured loan early");
	IConsolePrint(CC_HELP, "  insolvency sales [<company>]                companies in liquidation offered as a whole");
	IConsolePrint(CC_HELP, "  insolvency buy <buyer> <company>            buy a company in liquidation (the buyer must have been asked)");
}

/**
 * The console command "insolvency".
 * @param argv The arguments.
 * @return Always true; the usage is printed for invalid arguments.
 */
static bool ConInsolvency(std::span<std::string_view> argv)
{
	if (argv.size() < 2) {
		PrintInsolvencyHelp();
		return true;
	}
	const std::string_view verb = argv[1];
	std::optional<CompanyID> company;
	if (argv.size() > 2) company = ParseInsolvencyConsoleCompany(argv[2]);

	if (verb == "info") {
		if (company.has_value()) {
			PrintInsolvencyStatus(*company);
		} else {
			for (const Company *c : Company::Iterate()) PrintInsolvencyStatus(c->index);
		}
		return true;
	}
	if (verb == "sales") {
		for (const CompanyForSale &sale : GetCompaniesForSale(company.value_or(CompanyID::Invalid()))) {
			IConsolePrint(CC_DEFAULT, "Company {} for sale at {} until {}{}.", sale.company.base() + 1, FormatLogMoney(sale.price), FormatInsolvencyConsoleDate(sale.until),
					sale.refusal == INVALID_STRING_ID ? ", you may buy it" : (sale.asked ? ", asked but refused" : ""));
		}
		return true;
	}
	if (!company.has_value()) {
		if (argv.size() > 2) IConsolePrint(CC_ERROR, "Unknown company '{}'.", argv[2]);
		PrintInsolvencyHelp();
		return true;
	}
	if (verb == "preview") {
		PrintRestructuringPreview(*company);
		return true;
	}
	if (_networking && *company != _local_company) {
		IConsolePrint(CC_ERROR, "In a network game the insolvency developer commands act for your own company only ('me').");
		return true;
	}
	if (verb == "file") {
		const InsolvencyActionQuote quote = QuoteInsolvencyAction(*company, InsolvencyAction::File, 0, Money{0});
		if (!quote.IsAllowed()) {
			IConsolePrint(CC_ERROR, "Refused: {}.", GetInsolvencyRefusalName(quote.refusal));
			return true;
		}
		AutoRestoreBackup cur_company(_current_company, *company);
		ReportInsolvencyPosted(Command<CMD_INSOLVENCY>::Post(STR_ERROR_INSOLVENCY_ACTION_FAILED, InsolvencyAction::File, uint32_t{0}, Money{0}));
		return true;
	}
	if (verb == "repay" && argv.size() >= 5) {
		uint32_t loan = 0;
		Money owed = 0;
		for (const RestructuredLoanInfo &info : GetRestructuredLoans(*company)) {
			if (info.loan.debtor != *company) continue;
			if (argv[3] == "first" ? loan == 0 : ParseInteger<uint32_t>(argv[3]) == info.loan.id) {
				loan = info.loan.id;
				owed = info.owed;
			}
		}
		const Money amount = argv[4] == "all" ? owed : Money{ParseInteger<int64_t>(argv[4]).value_or(0)};
		const InsolvencyActionQuote quote = QuoteInsolvencyAction(*company, InsolvencyAction::RepayRestructured, loan, amount);
		if (!quote.IsAllowed()) {
			IConsolePrint(CC_ERROR, "Refused: {}.", quote.refusal == InsolvencyRefusal::Repayment ? GetDebtRefusalName(quote.repayment.refusal) : GetInsolvencyRefusalName(quote.refusal));
			return true;
		}
		AutoRestoreBackup cur_company(_current_company, *company);
		ReportInsolvencyPosted(Command<CMD_INSOLVENCY>::Post(STR_ERROR_INSOLVENCY_ACTION_FAILED, InsolvencyAction::RepayRestructured, loan, amount));
		return true;
	}
	if (verb == "buy" && argv.size() >= 4) {
		const std::optional<CompanyID> target = ParseInsolvencyConsoleCompany(argv[3]);
		if (!target.has_value()) {
			IConsolePrint(CC_ERROR, "Unknown company '{}'.", argv[3]);
			return true;
		}
		AutoRestoreBackup cur_company(_current_company, *company);
		ReportInsolvencyPosted(Command<CMD_BUY_COMPANY>::Post(STR_ERROR_CAN_T_BUY_COMPANY, *target, false));
		return true;
	}
	PrintInsolvencyHelp();
	return true;
}

/** Register the console command of the insolvency ladder. */
void RegisterInsolvencyConsoleCommands()
{
	IConsole::CmdRegister("insolvency", ConInsolvency);
}
