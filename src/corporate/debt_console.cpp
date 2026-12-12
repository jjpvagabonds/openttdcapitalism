/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file debt_console.cpp Developer console command "debt": read bonds, loans between companies,
 * offers, liens and auctions through their queries and post their real commands on behalf of a company.
 *
 * As the "bank" command: in single player it acts for any company, in a network game only for the
 * local company ("me"), whose commands the server checks again. Headless test games drive the
 * instruments with it from console scripts (dev/debt_scenario.sh). Where a script cannot know a
 * number in advance, "first" names the company's first bond, offer, loan, lien or auction.
 */

#include "../stdafx.h"
#include "climate_func.h"
#include "corporate_text.h"
#include "debt_base.h"
#include "debt_cmd.h"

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
static std::optional<CompanyID> ParseDebtConsoleCompany(std::string_view arg)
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
 * @param arg The argument: union or meridian (crown takes no pledges).
 * @return The bank, if known.
 */
static std::optional<Lender> ParseDebtConsoleLender(std::string_view arg)
{
	for (const LenderProfile &profile : _lender_profiles) {
		if (arg == profile.save_key) return profile.lender;
	}
	return std::nullopt;
}

/**
 * Parse an amount of money, or one of the words a caller allows.
 * @param arg The argument.
 * @return The amount, if it is a number.
 */
static std::optional<int64_t> ParseDebtConsoleNumber(std::string_view arg)
{
	return ParseInteger<int64_t>(arg);
}

/**
 * Parse a rate: basis points ("650" is 6.5 %), or "base+<basis points>" over today's base rate.
 * @param arg The argument.
 * @return The rate, if valid.
 */
static std::optional<BasisPoints> ParseDebtConsoleRate(std::string_view arg)
{
	int32_t offset = 0;
	if (arg.starts_with("base+")) {
		offset = GetBaseInterestRate().base();
		arg.remove_prefix(5);
	}
	const std::optional<int32_t> rate = ParseInteger<int32_t>(arg);
	if (!rate.has_value()) return std::nullopt;
	return BasisPoints{offset + *rate};
}

/**
 * Check whether the console may act for a company.
 * @param company The company.
 * @return True when it may; otherwise an error was printed.
 */
static bool MayActFor(CompanyID company)
{
	if (_networking && company != _local_company) {
		IConsolePrint(CC_ERROR, "In a network game the debt developer commands act for your own company only ('me').");
		return false;
	}
	return true;
}

/**
 * Report the outcome of a posted command.
 * @param posted Whether the command was posted (and, in single player, executed).
 */
static void ReportPosted(bool posted)
{
	if (posted) {
		IConsolePrint(CC_INFO, _networking ? "Command sent to the server." : "Command executed.");
	} else {
		IConsolePrint(CC_ERROR, _pause_mode.Any() ? "Command failed: the game is paused." : "Command failed.");
	}
}

/**
 * Describe an asset for the console.
 * @param asset The asset.
 * @return E.g. "1500 shares of company 3"; "-" for none.
 */
static std::string DescribeConsoleAsset(const AssetRef &asset)
{
	if (asset.kind != AssetKind::Shares) return "-";
	return fmt::format("{} shares of company {}", asset.quantity, asset.issuer.base() + 1);
}

/**
 * Describe a creditor for the console.
 * @param creditor The creditor.
 * @return Its name.
 */
static std::string DescribeConsoleCreditor(const Creditor &creditor)
{
	switch (creditor.kind) {
		case CreditorKind::Bank: return std::string{GetLenderName(creditor.lender)};
		case CreditorKind::Company: return fmt::format("company {}", creditor.company.base() + 1);
		case CreditorKind::Public: return "bondholders";
		default: return "-";
	}
}

/**
 * Format a date for the console.
 * @param date The date.
 * @return "YYYY-MM-DD".
 */
static std::string FormatConsoleDate(TimerGameEconomy::Date date)
{
	const TimerGameEconomy::YearMonthDay ymd = TimerGameEconomy::ConvertDateToYMD(date);
	return fmt::format("{}-{:02}-{:02}", ymd.year, ymd.month + 1, ymd.day);
}

/**
 * Print a company's debt instruments through the query interface.
 * @param company The company.
 */
static void PrintCompanyDebt(CompanyID company)
{
	IConsolePrint(CC_DEFAULT, "Company {}: total debt {}, arrears {}, loans to companies worth {}.", company.base() + 1, FormatLogMoney(GetCompanyTotalDebt(company)),
			FormatLogMoney(GetCompanyArrears(company)), FormatLogMoney(GetCompanyLoanReceivablesValue(company)));
	for (const BondTermOffer &offer : GetBondTermsOnOffer(company, StockQueryBasis::Now)) {
		IConsolePrint(CC_DEFAULT, "  bond {} years: coupon {} (base {}, spread {}, term {}), {} to {}, {}.", offer.term_years, FormatLogPercent(offer.coupon.total), FormatLogPercent(offer.coupon.base),
				FormatLogPercent(offer.coupon.spread), FormatLogPercent(offer.coupon.term_premium), FormatLogMoney(offer.min_face), FormatLogMoney(offer.max_face),
				offer.refusal == DebtRefusal::None ? "on offer" : GetDebtRefusalName(offer.refusal));
	}
	for (const BondInfo &info : GetCompanyBonds(company)) {
		const Bond &b = info.bond;
		IConsolePrint(CC_DEFAULT, "  bond #{}: face {} at {}, {} years, next coupon {} on {}, maturity {}, overdue {}/{}; redeem for {}{}.", b.id, FormatLogMoney(b.face), FormatLogPercent(b.coupon),
				b.term_years, FormatLogMoney(info.next_coupon_amount), FormatConsoleDate(b.next_coupon), FormatConsoleDate(b.maturity), FormatLogMoney(b.coupons_overdue),
				FormatLogMoney(b.principal_overdue), FormatLogMoney(-info.redemption.cash), info.redemption.IsAllowed() ? "" : fmt::format(" ({})", GetDebtRefusalName(info.redemption.refusal)));
	}
	for (const LoanOfferInfo &offer : GetLoanOffers(company)) {
		const CompanyLoanTerms &t = offer.proposal.terms;
		IConsolePrint(CC_DEFAULT, "  offer #{}: company {} {} company {} {} at {} for {} months, security {}{}, lapses {}{}.", offer.id, offer.from.base() + 1,
				offer.proposal.by_lender ? "offers" : "asks", offer.to.base() + 1, FormatLogMoney(t.principal), FormatLogPercent(t.rate), t.term_months, DescribeConsoleAsset(t.security),
				t.keep_collateral ? " (lender keeps it)" : "", FormatConsoleDate(offer.expires),
				offer.to == company ? fmt::format(", {}", offer.accept_refusal == DebtRefusal::None ? "acceptable" : GetDebtRefusalName(offer.accept_refusal)) : std::string{});
	}
	for (const CompanyLoanInfo &info : GetCompanyLoans(company)) {
		const CompanyLoan &l = info.loan;
		IConsolePrint(CC_DEFAULT, "  loan #{}: company {} lent company {} {} at {}, arrears {} for {} months, matures {}, worth {} to the lender, collateral {}{}.", l.id, l.lender.base() + 1,
				l.borrower.base() + 1, FormatLogMoney(l.principal), FormatLogPercent(l.rate), FormatLogMoney(l.arrears), l.arrears_months, FormatConsoleDate(l.maturity),
				FormatLogMoney(info.value_to_lender), FormatLogMoney(info.collateral_value), info.in_default ? ", in default" : "");
	}
	for (const LienInfo &info : GetCompanyLiens(company)) {
		const Lien &l = info.lien;
		IConsolePrint(CC_DEFAULT, "  lien #{}: company {} pledged {} to {}, worth {} (lends {}), owed {}, {}{}.", l.id, l.owner.base() + 1, DescribeConsoleAsset(l.asset),
				DescribeConsoleCreditor(l.creditor), FormatLogMoney(info.value), FormatLogMoney(info.lending_value), FormatLogMoney(info.owed), l.state == LienState::Seized ? "seized" : "pledged",
				info.release_refusal == DebtRefusal::None ? ", releasable" : "");
	}
	const DebtMaturityLadder ladder = GetDebtMaturityLadder(company);
	std::string rungs;
	for (const DebtMaturityRung &rung : ladder.years) rungs += fmt::format(" {}: banks {} bonds {} loans {};", rung.year, FormatLogMoney(rung.banks), FormatLogMoney(rung.bonds), FormatLogMoney(rung.loans));
	IConsolePrint(CC_DEFAULT, "  falls due: overdue {}, revolving {};{}", FormatLogMoney(ladder.overdue), FormatLogMoney(ladder.revolving), rungs);
	for (const DebtClaim &claim : GetCompanyDebtClaims(company)) {
		IConsolePrint(CC_DEFAULT, "  claim of {}: {} owed, {} overdue, {} liens worth {}{}.", DescribeConsoleCreditor(claim.creditor), FormatLogMoney(claim.principal), FormatLogMoney(claim.overdue),
				claim.liens.size(), FormatLogMoney(claim.collateral_value), claim.in_default ? ", in default" : "");
	}
}

/**
 * Print the open auctions as a company sees them.
 * @param viewer The company looking.
 */
static void PrintAuctions(CompanyID viewer)
{
	for (const AuctionInfo &info : GetAuctions(viewer)) {
		IConsolePrint(CC_DEFAULT, "Auction #{}: {} of company {} for {}, worth {} now, reserve {}, closes {}, {} bids{}; company {} {}.", info.id, DescribeConsoleAsset(info.asset),
				info.seller.base() + 1, DescribeConsoleCreditor(info.creditor), FormatLogMoney(info.value_now), FormatLogMoney(info.reserve), FormatConsoleDate(info.closes), info.bids,
				info.own_bid > 0 ? fmt::format(", own bid {}", FormatLogMoney(info.own_bid)) : std::string{}, viewer.base() + 1,
				info.bid_refusal == DebtRefusal::None ? "may bid" : GetDebtRefusalName(info.bid_refusal));
	}
}

/** Print the usage of the debt console command. */
static void PrintDebtHelp()
{
	IConsolePrint(CC_HELP, "Developer access to bonds, loans between companies, liens and auctions. Company ids as in the company list, 'me' for your own; banks: union, meridian.");
	IConsolePrint(CC_HELP, "Single player: acts for any company. Network game: only for your own company. 'first' picks the company's first bond, offer, loan, lien or auction.");
	IConsolePrint(CC_HELP, "  debt info [<company>]                                    bonds, offers, loans, liens, maturities and claims");
	IConsolePrint(CC_HELP, "  debt auctions [<company>]                                open auctions as the company sees them");
	IConsolePrint(CC_HELP, "  debt bond issue <company> <5|10|20> <face>|max           sell a bond to the public");
	IConsolePrint(CC_HELP, "  debt bond redeem <company> <bond>|first                  repay a bond early, at a premium");
	IConsolePrint(CC_HELP, "  debt loan offer|ask <company> <other> <amount> <rate> <months> [<issuer> <shares>|max [keep]]");
	IConsolePrint(CC_HELP, "                                                           offer a loan to <other> / ask <other> for one; rate in basis points or base+<bp>;");
	IConsolePrint(CC_HELP, "                                                           security: shares of <issuer> the borrower pledges; keep: the lender keeps them on a default");
	IConsolePrint(CC_HELP, "  debt loan accept|decline|withdraw <company> <offer>|first");
	IConsolePrint(CC_HELP, "  debt loan repay <company> <loan>|first <amount>|all");
	IConsolePrint(CC_HELP, "  debt pledge <company> <bank> <issuer> <shares>|max       pledge shares to a bank, which lends more against them");
	IConsolePrint(CC_HELP, "  debt release <company> <lien>|first                      end a pledge to a bank");
	IConsolePrint(CC_HELP, "  debt bid <company> <auction>|first <amount>|reserve[+<n>] sealed bid; 'reserve' bids the reserve (plus n)");
	IConsolePrint(CC_HELP, "  debt unbid <company> <auction>|first                     withdraw a bid");
}

/**
 * Pick a number from an argument, or the first matching item.
 * @param arg The argument: a number or "first".
 * @param first The number "first" stands for; zero when there is none.
 * @return The number; zero when none.
 */
static uint32_t ParseSubject(std::string_view arg, uint32_t first)
{
	if (arg == "first") return first;
	const std::optional<uint32_t> number = ParseInteger<uint32_t>(arg);
	return number.value_or(0);
}

/**
 * The bond subcommands.
 * @param company The company.
 * @param argv The arguments from the verb on: issue <term> <face>|max, or redeem <bond>|first.
 */
static void ConDebtBond(CompanyID company, std::span<std::string_view> argv)
{
	if (argv.size() >= 3 && argv[0] == "issue") {
		const std::optional<int64_t> term = ParseDebtConsoleNumber(argv[1]);
		if (!term.has_value() || *term <= 0 || *term > UINT8_MAX) {
			IConsolePrint(CC_ERROR, "Invalid term '{}'.", argv[1]);
			return;
		}
		Money face = 0;
		if (argv[2] == "max") {
			for (const BondTermOffer &offer : GetBondTermsOnOffer(company, StockQueryBasis::Now)) {
				if (offer.term_years == *term) face = offer.max_face;
			}
		} else {
			face = ParseDebtConsoleNumber(argv[2]).value_or(0);
		}
		const BondPreview preview = PreviewBondAction(company, BondAction::Issue, static_cast<uint32_t>(*term), face, StockQueryBasis::Now);
		if (!preview.quote.IsAllowed()) {
			IConsolePrint(CC_ERROR, "Refused: {}.", GetDebtRefusalName(preview.quote.refusal));
			return;
		}
		IConsolePrint(CC_INFO, "Quote: issue {} for {} years at {}, proceeds {} after a fee of {}; afterwards total debt {}, rated {}{}.", FormatLogMoney(face), *term,
				FormatLogPercent(preview.quote.coupon.total), FormatLogMoney(preview.quote.cash), FormatLogMoney(preview.quote.fee), FormatLogMoney(preview.total_debt_after),
				GetCreditGradeName(preview.grade_after), preview.loan_called ? ", a bank calls its loan" : "");
		AutoRestoreBackup cur_company(_current_company, company);
		ReportPosted(Command<CMD_BOND>::Post(STR_ERROR_DEBT_ACTION_FAILED, BondAction::Issue, static_cast<uint32_t>(*term), face));
		return;
	}
	if (argv.size() >= 2 && argv[0] == "redeem") {
		const std::vector<BondInfo> bonds = GetCompanyBonds(company);
		const uint32_t bond = ParseSubject(argv[1], bonds.empty() ? 0 : bonds.front().bond.id);
		const BondQuote quote = QuoteBondAction(company, BondAction::Redeem, bond, 0, StockQueryBasis::Now);
		if (!quote.IsAllowed()) {
			IConsolePrint(CC_ERROR, "Refused: {}.", GetDebtRefusalName(quote.refusal));
			return;
		}
		IConsolePrint(CC_INFO, "Quote: redeem bond #{} for {} (premium {}, accrued {}, overdue {}).", bond, FormatLogMoney(-quote.cash), FormatLogMoney(quote.premium), FormatLogMoney(quote.accrued),
				FormatLogMoney(quote.overdue));
		AutoRestoreBackup cur_company(_current_company, company);
		ReportPosted(Command<CMD_BOND>::Post(STR_ERROR_DEBT_ACTION_FAILED, BondAction::Redeem, bond, Money{0}));
		return;
	}
	PrintDebtHelp();
}

/**
 * Post a loan command and report it.
 * @param company The acting company.
 * @param action The action.
 * @param counterparty The other company.
 * @param subject The offer or the loan.
 * @param terms The terms.
 */
static void PostCompanyLoan(CompanyID company, CompanyLoanAction action, CompanyID counterparty, uint32_t subject, const CompanyLoanTerms &terms)
{
	const CompanyLoanPreview preview = PreviewCompanyLoanAction(company, action, counterparty, subject, terms, StockQueryBasis::Now);
	if (!preview.quote.IsAllowed()) {
		IConsolePrint(CC_ERROR, "Refused: {}.", GetDebtRefusalName(preview.quote.refusal));
		return;
	}
	switch (action) {
		case CompanyLoanAction::Decline:
		case CompanyLoanAction::Withdraw:
			IConsolePrint(CC_INFO, "Quote: {} offer #{}.", action == CompanyLoanAction::Decline ? "decline" : "withdraw", subject);
			break;
		case CompanyLoanAction::Repay:
			IConsolePrint(CC_INFO, "Quote: repay {} of loan #{}{}; interest {} a month afterwards, borrower rated {}.", FormatLogMoney(preview.quote.amount), subject,
					preview.quote.interest > 0 ? fmt::format(" with {} interest accrued this month", FormatLogMoney(preview.quote.interest)) : std::string{},
					FormatLogMoney(preview.quote.monthly_interest), GetCreditGradeName(preview.borrower_grade_after));
			break;
		default:
			IConsolePrint(CC_INFO, "Quote: company {} lends company {} {} at {} until {}, interest {} a month{}.", preview.quote.lender.base() + 1, preview.quote.borrower.base() + 1,
					FormatLogMoney(preview.quote.terms.principal), FormatLogPercent(preview.quote.terms.rate), FormatConsoleDate(preview.quote.maturity), FormatLogMoney(preview.quote.monthly_interest),
					preview.borrower_grade_after != CreditGrade::End ? fmt::format(", borrower rated {} afterwards", GetCreditGradeName(preview.borrower_grade_after)) : std::string{});
			break;
	}
	const bool secured = terms.security.IsValid();
	AutoRestoreBackup cur_company(_current_company, company);
	ReportPosted(Command<CMD_COMPANY_LOAN>::Post(STR_ERROR_DEBT_ACTION_FAILED, action, counterparty, subject, terms.principal, terms.rate, terms.term_months,
			secured ? terms.security.issuer : CompanyID::Invalid(), ShareCount{secured ? terms.security.quantity : 0}, terms.keep_collateral));
}

/**
 * The loan subcommands.
 * @param company The acting company.
 * @param argv The arguments from the verb on.
 */
static void ConDebtLoan(CompanyID company, std::span<std::string_view> argv)
{
	if (argv.size() >= 5 && (argv[0] == "offer" || argv[0] == "ask")) {
		const std::optional<CompanyID> other = ParseDebtConsoleCompany(argv[1]);
		const std::optional<int64_t> amount = ParseDebtConsoleNumber(argv[2]);
		const std::optional<BasisPoints> rate = ParseDebtConsoleRate(argv[3]);
		const std::optional<int64_t> months = ParseDebtConsoleNumber(argv[4]);
		if (!other.has_value() || !amount.has_value() || !rate.has_value() || !months.has_value() || *months < 0 || *months > UINT16_MAX) {
			IConsolePrint(CC_ERROR, "Invalid company, amount, rate or term.");
			return;
		}
		CompanyLoanTerms terms;
		terms.principal = *amount;
		terms.rate = *rate;
		terms.term_months = static_cast<uint16_t>(*months);
		if (argv.size() >= 7) {
			const std::optional<CompanyID> issuer = ParseDebtConsoleCompany(argv[5]);
			if (!issuer.has_value()) {
				IConsolePrint(CC_ERROR, "Unknown issuer '{}'.", argv[5]);
				return;
			}
			const CompanyID borrower = argv[0] == "offer" ? *other : company;
			const int64_t shares = argv[6] == "max" ? GetHoldingPledgeStatus(borrower, *issuer).free.base() : ParseDebtConsoleNumber(argv[6]).value_or(0);
			terms.security = {AssetKind::Shares, *issuer, shares};
			terms.keep_collateral = argv.size() >= 8 && argv[7] == "keep";
		}
		PostCompanyLoan(company, argv[0] == "offer" ? CompanyLoanAction::Offer : CompanyLoanAction::Request, *other, 0, terms);
		return;
	}
	if (argv.size() >= 2 && (argv[0] == "accept" || argv[0] == "decline" || argv[0] == "withdraw")) {
		const bool own = argv[0] == "withdraw";
		uint32_t first = 0;
		CompanyLoanTerms terms;
		const std::vector<LoanOfferInfo> offers = GetLoanOffers(company);
		for (const LoanOfferInfo &offer : offers) {
			if ((own ? offer.from : offer.to) == company && first == 0) first = offer.id;
		}
		const uint32_t subject = ParseSubject(argv[1], first);
		for (const LoanOfferInfo &offer : offers) {
			if (offer.id == subject) terms = offer.proposal.terms;
		}
		const CompanyLoanAction action = argv[0] == "accept" ? CompanyLoanAction::Accept : (argv[0] == "decline" ? CompanyLoanAction::Decline : CompanyLoanAction::Withdraw);
		PostCompanyLoan(company, action, CompanyID::Invalid(), subject, terms);
		return;
	}
	if (argv.size() >= 3 && argv[0] == "repay") {
		uint32_t first = 0;
		Money owed = 0;
		const std::vector<CompanyLoanInfo> loans = GetCompanyLoans(company);
		for (const CompanyLoanInfo &info : loans) {
			if (info.loan.borrower == company && first == 0) first = info.loan.id;
		}
		const uint32_t subject = ParseSubject(argv[1], first);
		for (const CompanyLoanInfo &info : loans) {
			if (info.loan.id == subject) owed = info.loan.principal;
		}
		CompanyLoanTerms terms;
		terms.principal = argv[2] == "all" ? owed : Money{ParseDebtConsoleNumber(argv[2]).value_or(0)};
		PostCompanyLoan(company, CompanyLoanAction::Repay, CompanyID::Invalid(), subject, terms);
		return;
	}
	PrintDebtHelp();
}

/**
 * Post a collateral command and report it.
 * @param company The acting company.
 * @param action The action.
 * @param subject The lien or the auction.
 * @param lender The bank.
 * @param asset The shares.
 * @param amount The bid.
 */
static void PostCollateral(CompanyID company, CollateralAction action, uint32_t subject, Lender lender, const AssetRef &asset, Money amount)
{
	const DebtRefusal refusal = QuoteCollateralAction(company, action, subject, lender, asset, amount, StockQueryBasis::Now);
	if (refusal != DebtRefusal::None) {
		IConsolePrint(CC_ERROR, "Refused: {}.", GetDebtRefusalName(refusal));
		return;
	}
	if (action == CollateralAction::Pledge || action == CollateralAction::Release) {
		const CollateralPreview preview = PreviewCollateralAction(company, action, subject, lender, asset, StockQueryBasis::Now);
		IConsolePrint(CC_INFO, "Quote: worth {}, lending value {}; afterwards the bank lends up to {}, {} more.", FormatLogMoney(preview.quote.value), FormatLogMoney(preview.quote.lending_value),
				FormatLogMoney(preview.quote.limit_after), FormatLogMoney(preview.available_after));
	}
	AutoRestoreBackup cur_company(_current_company, company);
	ReportPosted(Command<CMD_COLLATERAL>::Post(STR_ERROR_DEBT_ACTION_FAILED, action, subject, lender, asset.issuer, ShareCount{asset.quantity}, amount));
}

/**
 * Get the first open auction a company could bid in, or any first auction.
 * @param company The company.
 * @return The auction's number; zero for none.
 */
static uint32_t GetFirstAuction(CompanyID company)
{
	const std::vector<AuctionInfo> auctions = GetAuctions(company);
	for (const AuctionInfo &info : auctions) {
		if (info.bid_refusal == DebtRefusal::None || info.own_bid > 0) return info.id;
	}
	return auctions.empty() ? 0 : auctions.front().id;
}

/**
 * The console command "debt".
 * @param argv The arguments.
 * @return Always true; the usage is printed for invalid arguments.
 */
static bool ConDebt(std::span<std::string_view> argv)
{
	if (argv.size() < 2) {
		PrintDebtHelp();
		return true;
	}
	const std::string_view verb = argv[1];
	if (verb == "info" || verb == "auctions") {
		std::optional<CompanyID> company;
		if (argv.size() > 2) company = ParseDebtConsoleCompany(argv[2]);
		if (verb == "auctions") {
			PrintAuctions(company.value_or(CompanyID::Invalid()));
		} else if (company.has_value()) {
			PrintCompanyDebt(*company);
		} else {
			for (const Company *c : Company::Iterate()) PrintCompanyDebt(c->index);
		}
		return true;
	}

	const size_t first_arg = (verb == "bond" || verb == "loan") ? 3 : 2;
	if (argv.size() <= first_arg) {
		PrintDebtHelp();
		return true;
	}
	const std::optional<CompanyID> company = ParseDebtConsoleCompany(argv[first_arg]);
	if (!company.has_value()) {
		IConsolePrint(CC_ERROR, "Unknown company '{}'.", argv[first_arg]);
		return true;
	}
	if (!MayActFor(*company)) return true;

	if (verb == "bond" || verb == "loan") {
		/* debt bond|loan <verb> <company> <rest...>: pass <verb> and the rest. */
		std::vector<std::string_view> rest{argv[2]};
		for (size_t i = first_arg + 1; i < argv.size(); i++) rest.push_back(argv[i]);
		if (verb == "bond") {
			ConDebtBond(*company, rest);
		} else {
			ConDebtLoan(*company, rest);
		}
		return true;
	}
	if (verb == "pledge" && argv.size() >= 6) {
		const std::optional<Lender> lender = ParseDebtConsoleLender(argv[3]);
		const std::optional<CompanyID> issuer = ParseDebtConsoleCompany(argv[4]);
		if (!lender.has_value() || !issuer.has_value()) {
			IConsolePrint(CC_ERROR, "Unknown bank '{}' or issuer '{}'.", argv[3], argv[4]);
			return true;
		}
		const int64_t shares = argv[5] == "max" ? GetHoldingPledgeStatus(*company, *issuer).free.base() : ParseDebtConsoleNumber(argv[5]).value_or(0);
		PostCollateral(*company, CollateralAction::Pledge, 0, *lender, {AssetKind::Shares, *issuer, shares}, 0);
		return true;
	}
	if (verb == "release" && argv.size() >= 4) {
		uint32_t first = 0;
		for (const LienInfo &info : GetCompanyLiens(*company)) {
			if (info.lien.owner == *company && info.release_refusal == DebtRefusal::None && first == 0) first = info.lien.id;
		}
		PostCollateral(*company, CollateralAction::Release, ParseSubject(argv[3], first), Lender::End, {}, 0);
		return true;
	}
	if ((verb == "bid" && argv.size() >= 5) || (verb == "unbid" && argv.size() >= 4)) {
		const uint32_t auction = ParseSubject(argv[3], GetFirstAuction(*company));
		Money amount = 0;
		if (verb == "bid") {
			std::string_view arg = argv[4];
			if (arg.starts_with("reserve")) {
				arg.remove_prefix(std::string_view{"reserve"}.size());
				for (const AuctionInfo &info : GetAuctions(*company)) {
					if (info.id == auction) amount = info.reserve;
				}
				if (arg.starts_with("+")) amount += ParseDebtConsoleNumber(arg.substr(1)).value_or(0);
			} else {
				amount = ParseDebtConsoleNumber(argv[4]).value_or(0);
			}
		}
		PostCollateral(*company, verb == "bid" ? CollateralAction::Bid : CollateralAction::WithdrawBid, auction, Lender::End, {}, amount);
		return true;
	}
	PrintDebtHelp();
	return true;
}

/** Register the console command of the debt instruments. */
void RegisterDebtConsoleCommands()
{
	IConsole::CmdRegister("debt", ConDebt);
}
