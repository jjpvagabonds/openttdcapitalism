/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file bank.cpp The shell around the credit market: inputs from the game, settlements through the
 * ledger (and upstream's loan commands for the Crown loan), lifecycle and periodic hooks, diagnostics.
 *
 * While banking is on, the banks charge every loan's interest, upstream's loan included:
 * CompaniesPayInterest() charges none (CorporateOwnsLoanInterest()). Daily work is O(companies):
 * the balances accrue. Monthly the interest is charged, dues collected, rates set and lines
 * reviewed; quarterly the ratings are reviewed. Both walk the vehicles once for all companies.
 */

#include "../stdafx.h"
#include "bank_base.h"
#include "climate_func.h"
#include "corporate_gui.h"
#include "corporate_save_version.h"
#include "corporate_text.h"
#include "debt_func.h"
#include "ledger_func.h"
#include "stock_func.h"
#include "tender_func.h"

#include "../company_base.h"
#include "../company_func.h"
#include "../core/backup_type.hpp"
#include "../debug.h"
#include "../misc_cmd.h"
#include "../settings_type.h"
#include "../timer/timer_game_economy.h"
#include "../window_func.h"

#include "../safeguards.h"

CreditMarket _credit_market;

/**
 * Check whether banking is on: the corporate layer and its banking setting are both on. Otherwise
 * upstream's loan works as in stock OpenTTD and the other banks do not exist.
 * @return True while the banks run.
 */
bool IsBankingEnabled()
{
	return _settings_game.corporate.enabled && _settings_game.corporate.banking;
}

/* Inputs from the game. */

/**
 * Get a company's recurring costs per quarter (running costs, property maintenance, interest),
 * averaged over the last year.
 * @param c The company.
 * @return The costs; positive. The current quarter so far for a company without complete quarters.
 */
static Money GetQuarterlyCosts(const Company *c)
{
	const size_t quarters = std::min<size_t>(c->num_valid_stat_ent, CREDIT_COST_AVERAGE_QUARTERS);
	if (quarters == 0) return std::max<Money>(-c->cur_economy.expenses, 0);
	Money costs = 0;
	for (size_t quarter = 0; quarter < quarters; quarter++) costs -= c->old_economy[quarter].expenses;
	return std::max<Money>(MulDivSaturating(static_cast<int64_t>(costs), 1, static_cast<int64_t>(quarters), Rounding::Up), 0);
}

/**
 * Gather a company's figures for its balance sheet from its fundamentals (the stock exchange's
 * gather) and the game: cash, shareholdings and retained earnings, the corrected profits, the
 * running costs and upstream's loan. The debt market's part (bonds, loans between companies,
 * collateral) is not included: see GatherCompanyAccounts().
 * @param company The company; must exist.
 * @param fundamentals Its fundamentals (GatherCompanyFundamentals()); only the vehicles, the profits and the quarters are taken from them, cash is read afresh.
 * @return The figures.
 */
CompanyAccounts GatherBaseCompanyAccounts(CompanyID company, const CompanyFundamentals &fundamentals)
{
	const Company *c = Company::Get(company);
	CompanyAccounts accounts;
	accounts.cash = c->money;
	accounts.available_cash = GetAvailableMoney(company);
	accounts.vehicles = fundamentals.vehicle_value;
	accounts.shareholdings = GetStockHoldingsFairValue(company);
	accounts.retained_earnings = GetStockQuote(company).retained_earnings;
	accounts.quarterly_profit = GetStockCorrectedProfits(company, fundamentals);
	accounts.quarters = fundamentals.quarters;
	accounts.quarterly_costs = GetQuarterlyCosts(c);
	accounts.crown_loan = c->current_loan;
	accounts.crown_limit = c->GetMaxLoan();
	/* The shares its open tender offers will buy count for the banks financing them (tender_func.h). */
	accounts.committed_collateral = GetTenderCommittedCollateral(company);
	return accounts;
}

/**
 * Gather a company's figures for its balance sheet, without the debt market's part.
 * @param company The company; must exist.
 * @param basis Whether to walk the vehicles now or take their value at the last valuation.
 * @return The figures.
 */
CompanyAccounts GatherBaseCompanyAccounts(CompanyID company, StockQueryBasis basis)
{
	return GatherBaseCompanyAccounts(company, GatherCompanyFundamentals(company, basis));
}

/**
 * Gather a company's complete figures for its balance sheet: the game's, and the debt market's
 * bonds, loans between companies and collateral pledged to the banks.
 * @param company The company; must exist.
 * @param fundamentals Its fundamentals (GatherCompanyFundamentals()).
 * @return The figures.
 */
CompanyAccounts GatherCompanyAccounts(CompanyID company, const CompanyFundamentals &fundamentals)
{
	CompanyAccounts accounts = GatherBaseCompanyAccounts(company, fundamentals);
	AddDebtInstrumentsToAccounts(company, accounts);
	return accounts;
}

/**
 * Gather a company's complete figures for its balance sheet.
 * @param company The company; must exist.
 * @param basis Whether to walk the vehicles now or take their value at the last valuation.
 * @return The figures.
 */
CompanyAccounts GatherCompanyAccounts(CompanyID company, StockQueryBasis basis)
{
	return GatherCompanyAccounts(company, GatherCompanyFundamentals(company, basis));
}

/**
 * The calendar of the game for the models: the first day of the month a number of months after the
 * month of a date. Economy months follow upstream's timekeeping setting.
 * @param date The date.
 * @param months Months ahead; zero for the first of the date's own month.
 * @return The date.
 */
static TimerGameEconomy::Date GetGameMonthStart(TimerGameEconomy::Date date, uint months)
{
	const TimerGameEconomy::YearMonthDay ymd = TimerGameEconomy::ConvertDateToYMD(date);
	const uint month = ymd.month + months;
	return TimerGameEconomy::ConvertYMDToDate(ymd.year + static_cast<int32_t>(month / 12), static_cast<TimerGameEconomy::Month>(month % 12), 1);
}

/**
 * Get what the banks need from the climate and the settings.
 * @return The base rate, the credit appetite, upstream's interest setting, today and the length of this month.
 */
CreditContext GetCreditContext()
{
	CreditContext context;
	context.base_rate = GetBaseInterestRate();
	context.credit_appetite = GetCreditAppetite();
	context.interest_setting = _settings_game.difficulty.initial_interest;
	context.today = TimerGameEconomy::date;
	context.days_in_month = static_cast<uint>((GetBankMonthStart(1) - GetBankMonthStart(0)).base());
	context.month_start = GetGameMonthStart;
	return context;
}

/**
 * Check whether a company may deal with the banks at all.
 * @param company The company.
 * @return BankRefusal::None, or why it may not.
 */
BankRefusal CheckBankActor(CompanyID company)
{
	if (!IsBankingEnabled()) return BankRefusal::BankingDisabled;
	if (!Company::IsValidID(company) || !_credit_market.HasCompany(company)) return BankRefusal::InvalidCompany;
	return BankRefusal::None;
}

/**
 * Gather a draw or a repayment with the company's current figures.
 * @param company The company.
 * @param lender The bank.
 * @param action Draw or repay.
 * @param amount The principal.
 * @param basis Whether to walk the vehicles now or take their value at the last valuation.
 * @return The request for the model.
 */
BankRequest MakeBankRequest(CompanyID company, Lender lender, BankAction action, Money amount, StockQueryBasis basis)
{
	BankRequest request;
	request.company = company;
	request.lender = lender;
	request.action = action;
	request.amount = amount;
	request.context = GetCreditContext();
	if (Company::IsValidID(company)) request.accounts = GatherCompanyAccounts(company, basis);
	return request;
}

/* Diagnostics. */

/**
 * Get the name of a credit event, for the log.
 * @param kind The event.
 * @return Its name.
 */
static std::string_view GetCreditEventName(CreditEventKind kind)
{
	static constexpr std::array<std::string_view, to_underlying(CreditEventKind::End)> NAMES{
		"draws", "repays", "line opened", "line reviewed", "line cut", "loan called", "payment missed", "arrears", "default", "arrears cured", "rating changed", "debt written off",
	};
	return to_underlying(kind) < NAMES.size() ? NAMES[to_underlying(kind)] : "invalid";
}

/**
 * Describe a facility in a few words, for the log.
 * @param company The company.
 * @param lender The bank.
 * @return Principal, line, deadline and arrears.
 */
static std::string DescribeFacility(CompanyID company, Lender lender)
{
	if (!_credit_market.HasCompany(company) || !Company::IsValidID(company)) return {};
	const BankFacility &facility = _credit_market.Get(company).facilities[to_underlying(lender)];
	const Money drawn = GetLenderProfile(lender).basis == LenderLimitBasis::UpstreamMaxLoan ? Company::Get(company)->current_loan : facility.drawn;
	std::string text = fmt::format("owes {} at {}", FormatLogMoney(drawn), FormatLogPercent(facility.rate));
	if (facility.review_months > 0) text += fmt::format(", line {} (review in {} months)", FormatLogMoney(facility.line), facility.review_months);
	if (facility.due > 0) text += fmt::format(", {} due in {} months", FormatLogMoney(facility.due), facility.due_months);
	if (facility.called) text += ", called";
	if (facility.arrears > 0) text += fmt::format(", {} overdue", FormatLogMoney(facility.arrears));
	return text;
}

/**
 * Log a credit event at debug level 1: draws, repayments, line reviews and cuts, calls, missed
 * payments, arrears, defaults, cures, rating changes and write-offs.
 * @param event The event.
 */
static void LogCreditEvent(const CreditEvent &event)
{
	if (event.kind == CreditEventKind::RatingChanged) {
		const int score = _credit_market.HasCompany(event.company) ? _credit_market.Get(event.company).record.score : 0;
		Debug(corporate, 1, "Credit: company {} rated {} (was {}), score {}", event.company, GetCreditGradeName(event.after), GetCreditGradeName(event.before), score);
		return;
	}
	const std::string bank = event.lender == Lender::End ? std::string{} : fmt::format(" {}", GetLenderName(event.lender));
	const std::string state = event.lender == Lender::End ? std::string{} : fmt::format("; {}", DescribeFacility(event.company, event.lender));
	Debug(corporate, 1, "Bank: company {}{}: {} {}{}, total debt {}, arrears {}", event.company, bank, GetCreditEventName(event.kind), FormatLogMoney(event.amount), state,
			FormatLogMoney(GetCompanyTotalDebt(event.company)), FormatLogMoney(GetCompanyArrears(event.company)));
}

/**
 * Report a broken invariant of the credit market; only a bug or a damaged savegame causes one.
 * @param when What just happened, for the message.
 */
static void CheckBankConsistency(std::string_view when)
{
	const std::optional<std::string> problem = _credit_market.FindInconsistency();
	if (problem.has_value()) Debug(corporate, 0, "Bank: inconsistent credit market {}: {}", when, *problem);
}

/**
 * Describe every saved field of a company's credit in one line, to compare the state before saving
 * and after loading, and between the server and the clients of a network game.
 * @param company The company; must be registered.
 * @return The description.
 */
static std::string DumpCompanyCredit(CompanyID company)
{
	const CompanyCredit &credit = _credit_market.Get(company);
	std::string facilities;
	for (const BankFacility &f : credit.facilities) {
		facilities += fmt::format(" [{} {} {} {} {} {} {} {} {}]", f.drawn, f.arrears, f.line, f.review_months, f.due, f.due_months, f.called, f.balance_days, f.rate.base());
	}
	std::string interest;
	for (Money amount : credit.interest_paid) interest += fmt::format(" {}", amount);
	const CreditRecord &r = credit.record;
	std::string components;
	for (size_t i = 0; i < CREDIT_COMPONENT_COUNT; i++) components += fmt::format(" {}:{}:{}", r.values[i], r.points[i], to_underlying(r.measures[i]));
	return fmt::format("Bank loaded: company {} facilities{} overdraft {} interest{} rating {} score {} components{} reviewed {} arrears {}/{}/{}/{} court {} ceiling {}",
			company, facilities, credit.overdraft_balance_days, interest, to_underlying(r.grade), r.score, components, r.reviewed, r.months_since_arrears, r.arrears_months, r.arrears_since, r.in_arrears,
			to_underlying(r.court), to_underlying(r.grade_ceiling));
}

/**
 * Describe the whole state of the banks, one line per company, for the comparisons of the
 * determinism and multiplayer checks.
 * @param lines The lines to append to.
 */
static void DumpBanks(std::vector<std::string> &lines)
{
	for (const Company *c : Company::Iterate()) {
		if (_credit_market.HasCompany(c->index)) lines.push_back(DumpCompanyCredit(c->index));
	}
}

/**
 * Format a component's measure for the log, in its unit.
 * @param component The component.
 * @param value The measure (basis points of its unit).
 * @return E.g. "23.40%", "5.2x", "3.1 months", "12 quarters".
 */
static std::string FormatCreditMeasure(CreditComponent component, int64_t value)
{
	const BasisPoints clamped{static_cast<int32_t>(std::clamp<int64_t>(value, std::numeric_limits<int32_t>::min(), std::numeric_limits<int32_t>::max()))};
	switch (component) {
		case CreditComponent::InterestCover: return FormatLogMultiple(clamped);
		case CreditComponent::Liquidity: return fmt::format("{}.{} months", value / BASIS_POINTS_PER_UNIT, std::abs(value) % BASIS_POINTS_PER_UNIT / 1'000);
		case CreditComponent::TrackRecord: return fmt::format("{} quarters", value / BASIS_POINTS_PER_UNIT);
		default: return FormatLogPercent(clamped);
	}
}

/** Yearly: one line per company with its rating, the score's components, the debt by bank, the interest paid and the arrears. */
static void LogBanksYear()
{
	for (const Company *c : Company::Iterate()) {
		if (!_credit_market.HasCompany(c->index)) continue;
		const CompanyCredit &credit = _credit_market.Get(c->index);
		const CreditRecord &record = credit.record;
		std::string components;
		for (size_t i = 0; i < CREDIT_COMPONENT_COUNT; i++) {
			const CreditComponent component = static_cast<CreditComponent>(i);
			components += fmt::format("{}{} {}/{} ({})", i == 0 ? "" : ", ", GetCreditComponentName(component), record.points[i], GetCreditComponentRules(component).max_points,
					FormatCreditMeasure(component, record.values[i]));
		}
		std::string debts;
		for (Lender lender = Lender::CrownSavings; lender != Lender::End; lender = static_cast<Lender>(to_underlying(lender) + 1)) {
			const Money drawn = GetLenderProfile(lender).basis == LenderLimitBasis::UpstreamMaxLoan ? c->current_loan : credit.facilities[to_underlying(lender)].drawn;
			debts += fmt::format("{}{} {} at {}", debts.empty() ? "" : ", ", GetLenderProfile(lender).save_key, FormatLogMoney(drawn), FormatLogPercent(credit.facilities[to_underlying(lender)].rate));
		}
		Money interest = 0;
		for (size_t quarter = 1; quarter <= CREDIT_PROFIT_QUARTERS / 2; quarter++) interest += credit.interest_paid[quarter];
		const Money arrears = _credit_market.GetArrears(c->index);
		Debug(corporate, 1, "Credit {}: company {} {} score {} ({}); debt {}, total {}; interest paid last 4 quarters {}; arrears {}{}",
				TimerGameEconomy::year, c->index, GetCreditGradeName(record.grade), record.score, components, debts, FormatLogMoney(GetCompanyTotalDebt(c->index)),
				FormatLogMoney(interest), arrears > 0 ? FormatLogMoney(arrears) : "none", arrears > 0 ? fmt::format(" for {} months", record.arrears_months) : std::string{});
	}
}

/* Settlements. */

/** Whether the banks themselves are moving a Crown loan (MoveCrownLoan()): their settlement reviewed the company already. */
static bool _crown_loan_moved_by_bank = false;

/**
 * Move the Crown Savings Bank's principal: it is upstream's loan, so upstream's own loan commands
 * move it, exactly as the finance window's buttons and the scripts do. The credit market's quote
 * applies upstream's rules, so the command cannot fail.
 * @param company The company.
 * @param amount Positive to borrow, negative to repay.
 */
static void MoveCrownLoan(CompanyID company, Money amount)
{
	AutoRestoreBackup cur_company(_current_company, company);
	AutoRestoreBackup moving(_crown_loan_moved_by_bank, true);
	const DoCommandFlags execute{DoCommandFlag::Execute};
	const CommandCost result = amount > 0 ? CmdIncreaseLoan(execute, LoanCommand::Amount, amount) : CmdDecreaseLoan(execute, LoanCommand::Amount, -amount);
	if (result.Failed()) Debug(corporate, 0, "Bank: upstream's loan command failed for company {} after the Crown quote allowed {}", company, amount);
}

/**
 * Review a company's rating after a draw on its Crown loan through upstream's loan command (the
 * finance window, the banking window's Crown order, a script), as every other draw is reviewed: a
 * borrowing review only ever lowers the grade, so repaying before a quarterly review and borrowing
 * back after it gains nothing (M2 review). Draws the banks make themselves (MoveCrownLoan()) were
 * reviewed with their settlement.
 * @param company The company.
 */
void ReviewCrownBorrowing(CompanyID company)
{
	if (_crown_loan_moved_by_bank || !IsBankingEnabled() || !_credit_market.HasCompany(company)) return;
	ApplyBankSettlement(_credit_market.Rate(company, GatherCompanyAccounts(company, StockQueryBasis::Now), GetCreditContext(), CreditReviewKind::Borrowing));
}

/**
 * Tell the windows that show credit figures (banks, bonds, the court, the balance sheet) that they
 * changed: upstream's finance window (the Crown rate), the banking windows, the balance sheets and an
 * open order dialog. Display only. The windows coalesce what they are told within a frame.
 * @param data What changed (#CorporateInvalidation): CI_CHANGED after any operation, CI_DAY for a day's accrual.
 */
void InvalidateCreditWindows(int data)
{
	SetWindowClassesDirty(WC_FINANCES);
	InvalidateWindowClassesData(WC_BANKING, data);
	InvalidateWindowClassesData(WC_BALANCE_SHEET, data);
	InvalidateWindowClassesData(WC_CORPORATE_ORDER, data);
	InvalidateWindowClassesData(WC_COMPANY_LOANS, data);
	InvalidateWindowClassesData(WC_AUCTIONS, data);
}

/**
 * Tell the windows that show one company's credit figures that its upstream loan moved: its own
 * banking window and balance sheet, and the local company's dialogs when it is that company. A script
 * AI moves its loan often; every other company's windows need not query again. Display only.
 * @param company The company.
 */
void InvalidateCompanyCreditWindows(CompanyID company)
{
	InvalidateWindowData(WC_BANKING, company, CI_CHANGED);
	InvalidateWindowData(WC_BALANCE_SHEET, company, CI_CHANGED);
	if (company != _local_company) return;
	InvalidateWindowClassesData(WC_CORPORATE_ORDER, CI_CHANGED);
	InvalidateWindowClassesData(WC_COMPANY_LOANS, CI_CHANGED);
	InvalidateWindowClassesData(WC_AUCTIONS, CI_CHANGED);
}

/**
 * Apply a settlement: book the interest as upstream's loan interest and the other banks' principal
 * through the ledger, move the Crown principal through upstream's loan commands, log and announce the
 * credit events.
 * @param settlement The settlement.
 */
void ApplyBankSettlement(const BankSettlement &settlement)
{
	for (const BankCashFlow &flow : settlement.flows) {
		if (flow.kind == BankFlowKind::Interest) {
			BookCorporateLoanInterest(flow.company, -flow.amount);
		} else if (GetLenderProfile(flow.lender).basis == LenderLimitBasis::UpstreamMaxLoan) {
			MoveCrownLoan(flow.company, flow.amount);
		} else {
			BookCorporateCashFlow(flow.company, LedgerCategory::BankLoans, flow.amount);
		}
	}
	for (const CreditEvent &event : settlement.events) {
		LogCreditEvent(event);
		AnnounceCreditEvent(event);
	}
	if (!settlement.flows.empty() || !settlement.events.empty()) InvalidateCreditWindows(CI_CHANGED);
}

/**
 * Execute a draw or a repayment; the command has checked it.
 * @param company The company.
 * @param lender The bank.
 * @param action Draw or repay.
 * @param amount The principal.
 */
void ExecuteBankAction(CompanyID company, Lender lender, BankAction action, Money amount)
{
	ApplyBankSettlement(_credit_market.Execute(MakeBankRequest(company, lender, action, amount, StockQueryBasis::Now)));
	CheckBankConsistency("after a draw or repayment");
}

/* Lifecycle. */

/** Drop every company's credit before a new game or a savegame load. */
static void ResetBanks()
{
	_credit_market.Clear();
}

/**
 * Rate a company that has no rating yet (a new company, or one of a savegame without banking) and
 * price its facilities: priced at the default grade first, so the interest cover sees the debt's
 * cost, then rated, then priced at its grade.
 * @param company The company; must be registered.
 * @param accounts Its figures.
 */
static void RateUnratedCompany(CompanyID company, const CompanyAccounts &accounts)
{
	const CreditContext context = GetCreditContext();
	_credit_market.Reprice(company, context);
	_credit_market.Rate(company, accounts, context, CreditReviewKind::Initial);
	_credit_market.Reprice(company, context);
	const CreditRecord &record = _credit_market.Get(company).record;
	Debug(corporate, 1, "Credit: company {} first rated {}, score {}", company, GetCreditGradeName(record.grade), record.score);
}

/**
 * Register a new company with the banks and rate it.
 * @param company The new company.
 */
static void AddBankCompany(CompanyID company)
{
	_credit_market.AddCompany(company);
	if (IsBankingEnabled()) RateUnratedCompany(company, GatherCompanyAccounts(company, StockQueryBasis::Now));
}

/**
 * A company is being bought through upstream's acquisition. The stock exchange's merger moved its
 * debts to the acquirer already (TransferCompanyDebts()); in a bankruptcy sale (and upstream's hostile
 * takeover, whose price includes the debts) they are written off, as upstream's loan is.
 * @param absorbed The company bought.
 * @param acquirer The buyer.
 */
static void SettleBankAcquisition(CompanyID absorbed, [[maybe_unused]] CompanyID acquirer)
{
	for (const CreditEvent &event : _credit_market.WriteOff(absorbed).events) LogCreditEvent(event);
}

/**
 * A company is being deleted: its bank debts are written off.
 * @param company The company.
 */
static void RemoveBankCompany(CompanyID company)
{
	for (const CreditEvent &event : _credit_market.WriteOff(company).events) LogCreditEvent(event);
	_credit_market.RemoveCompany(company);
	/* Its windows close themselves once it is gone; the others' figures may have changed with it. */
	InvalidateCreditWindows(CI_CHANGED);
}

/**
 * Estimate the interest record of a company from a savegame without one: the loan interest upstream
 * booked in the last two economy years, spread evenly over their quarters. Upstream's figures are
 * saved, so every client derives the same.
 * @param c The company.
 */
static void EstimateInterestRecord(const Company *c)
{
	CompanyCredit &credit = _credit_market.companies.Get(c->index);
	constexpr size_t quarters_per_year = CREDIT_PROFIT_QUARTERS / 2;
	for (size_t year = 1; year <= 2; year++) {
		const Money yearly = std::max<Money>(c->yearly_expenses[year][EXPENSES_LOAN_INTEREST], 0);
		for (size_t quarter = 0; quarter < quarters_per_year; quarter++) {
			credit.interest_paid[1 + (year - 1) * quarters_per_year + quarter] = MulDivSaturating(static_cast<int64_t>(yearly), 1, static_cast<int64_t>(quarters_per_year), Rounding::Down);
		}
	}
}

/**
 * Give every company the credit data the savegame did not contain: a stock or older fork savegame
 * keeps its loan as the Crown loan, has no other facilities, estimates the interest record and is
 * rated from the game state. A complete savegame loads unchanged: a joining client must end up with
 * exactly the server's state.
 */
static void AfterLoadBanks()
{
	std::vector<CompanyID> missing;
	for (const Company *c : Company::Iterate()) {
		if (!_credit_market.HasCompany(c->index)) missing.push_back(c->index);
	}
	const auto result = _credit_market.companies.Reconcile([](CompanyID company) { return Company::IsValidID(company); });
	if (result.dropped != 0) Debug(corporate, 0, "Bank: dropped the credit data of {} companies that do not exist", result.dropped);
	if (!missing.empty()) {
		for (CompanyID company : missing) {
			EstimateInterestRecord(Company::Get(company));
			if (IsBankingEnabled()) RateUnratedCompany(company, GatherCompanyAccounts(company, StockQueryBasis::Now));
		}
		Debug(corporate, 1, "Bank: {} companies without credit data keep their loan as the Crown loan and are rated now", missing.size());
	}
	if (IsCorporateSaveVersionBefore(CSV_DEBT_INSTRUMENTS)) {
		/* The record of arrears covers every creditor now; before, the banks were the only ones. */
		for (const Company *c : Company::Iterate()) {
			if (_credit_market.HasCompany(c->index)) _credit_market.companies.Get(c->index).record.in_arrears = _credit_market.IsInArrears(c->index);
		}
	}
	CheckBankConsistency("after load");

	if (_debug_corporate_level < 2) return;
	std::vector<std::string> lines;
	DumpBanks(lines);
	for (const std::string &line : lines) Debug(corporate, 2, "{}", line);
}

/* Periodic work. */

/** Daily: every balance accrues interest, the overdraft included. */
static void BanksEconomyDay()
{
	if (!IsBankingEnabled()) return;
	for (const Company *c : Company::Iterate()) {
		_credit_market.AccrueDay(c->index, c->current_loan, std::max<Money>(-GetAvailableMoney(c->index), 0));
	}
	/* Cash, accrued interest and what may be repaid move every day. */
	InvalidateCreditWindows(CI_DAY);
}

/*
 * Monthly: the banks' monthly work (interest, dues, arrears, rates, line reviews) is part of every
 * company's debt service, which the debt market runs over all its creditors in order of seniority
 * (debt.cpp, the next subsystem).
 */

/** Quarterly, after the dividends: review every company's rating and the covenants it carries. */
static void BanksEconomyQuarter()
{
	if (!IsBankingEnabled()) return;
	const CreditContext context = GetCreditContext();
	const CompanyFundamentalsTable fundamentals = GatherAllCompanyFundamentals();
	for (const Company *c : Company::Iterate()) {
		if (!_credit_market.HasCompany(c->index)) continue;
		const CreditGrade before = _credit_market.Get(c->index).record.grade;
		ApplyBankSettlement(_credit_market.RunQuarter(c->index, GatherCompanyAccounts(c->index, fundamentals[c->index]), context));
		const CreditRecord &record = _credit_market.Get(c->index).record;
		Debug(corporate, 2, "Credit: company {} reviewed: {} (was {}), score {}", c->index, GetCreditGradeName(record.grade), GetCreditGradeName(before), record.score);
	}
	InvalidateCreditWindows(CI_CHANGED);
	CheckBankConsistency("after the quarter");
}

/** Yearly: log every company's credit. */
static void BanksEconomyYear()
{
	if (IsBankingEnabled()) LogBanksYear();
}

extern const CorporateSubsystem _bank_subsystem{
	.name = "bank",
	.reset = ResetBanks,
	.company_created = AddBankCompany,
	.company_merged = SettleBankAcquisition,
	.company_removed = RemoveBankCompany,
	.after_load = AfterLoadBanks,
	.economy_day = BanksEconomyDay,
	.economy_quarter = BanksEconomyQuarter,
	.economy_year = BanksEconomyYear,
	.dump = DumpBanks,
};
