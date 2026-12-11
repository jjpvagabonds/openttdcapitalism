/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file insolvency_query.cpp Queries of the insolvency ladder (see insolvency_func.h). */

#include "../stdafx.h"
#include "bank_base.h"
#include "credit_func.h"
#include "insolvency_base.h"
#include "insolvency_calc.h"
#include "stock_base.h"
#include "tender_func.h"

#include "../company_base.h"
#include "../company_func.h"
#include "../group.h"
#include "../strings_func.h"
#include "../timer/timer_game_economy.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Count the months from the month of one date to the month of another.
 * @param from The earlier date.
 * @param to The later date.
 * @return The months; zero when \a to is not later.
 */
static uint8_t GetMonthsUntil(TimerGameEconomy::Date from, TimerGameEconomy::Date to)
{
	if (to <= from) return 0;
	const TimerGameEconomy::YearMonthDay a = TimerGameEconomy::ConvertDateToYMD(from);
	const TimerGameEconomy::YearMonthDay b = TimerGameEconomy::ConvertDateToYMD(to);
	return static_cast<uint8_t>(std::clamp<int32_t>((b.year.base() - a.year.base()) * 12 + b.month - a.month, 0, UINT8_MAX));
}

/**
 * Check whether the court knows a company and the ladder runs.
 * @param company The company.
 * @return True when the queries can answer for it.
 */
static bool IsCourtCompany(CompanyID company)
{
	return IsInsolvencyLadderActive() && Company::IsValidID(company) && _insolvency_court.HasCompany(company) && _credit_market.HasCompany(company);
}

/**
 * Tell where a company stands on the insolvency ladder: its rung, the deadline of the current step and
 * what happens then, what it must pay to get off, whether it may file, and the restrictions in force.
 * @param company The company.
 * @param basis StockQueryBasis::Now for game logic (the finance directors), LastValuation for windows.
 * @return The status; InsolvencyStatus::active is false without a ladder.
 */
InsolvencyStatus GetInsolvencyStatus(CompanyID company, StockQueryBasis basis)
{
	InsolvencyStatus status;
	if (!IsCourtCompany(company)) return status;
	status.active = true;
	const InsolvencyRecord &record = _insolvency_court.Get(company);
	const CreditRecord &credit = _credit_market.Get(company).record;
	const CreditContext context = GetCreditContext();
	const GameInsolvencyEnvironment env(basis);
	const InsolvencyModels models = GetInsolvencyModels();

	status.stage = record.stage;
	status.phase = record.phase;
	status.voluntary = record.voluntary;
	status.arrears = GetCompanyArrears(company);
	status.arrears_months = credit.arrears_months;
	status.may_restructure = _insolvency_court.MayRestructure(company, context);
	if (!status.may_restructure && record.restructured != TimerGameEconomy::Date{}) status.restructure_again = context.month_start(record.restructured, INSOLVENCY_RESTRUCTURING_INTERVAL_MONTHS);
	status.court = credit.court;
	status.grade_ceiling = credit.grade_ceiling;
	status.sale_price = record.sale_price;
	status.clawed_back = record.clawed_back;
	status.restructured_debt = _debt_market.restructured.GetOwed(company);

	/* The default comes at the month's work that counts the arrears' grace full; arrears not yet on the record start counting at the next one. */
	const TimerGameEconomy::Date start = credit.in_arrears ? credit.arrears_since : context.month_start(context.today, 1);
	const TimerGameEconomy::Date default_day = context.month_start(start, CREDIT_DEFAULT_GRACE_MONTHS);
	const bool in_arrears = credit.in_arrears || status.arrears > 0;
	switch (record.stage) {
		case InsolvencyStage::None:
			status.rung = in_arrears ? InsolvencyRung::Arrears : InsolvencyRung::Solvent;
			if (in_arrears) {
				status.deadline = default_day;
				status.next = status.may_restructure ? InsolvencyRung::Restructuring : InsolvencyRung::Liquidation;
			}
			break;
		case InsolvencyStage::Restructuring:
			status.rung = InsolvencyRung::Restructuring;
			status.deadline = record.deadline;
			status.next = InsolvencyRung::Probation;
			break;
		case InsolvencyStage::Probation:
			status.rung = InsolvencyRung::Probation;
			status.deadline = record.probation_until;
			status.next = InsolvencyRung::Solvent;
			status.restrictions_until = record.probation_until;
			if (in_arrears && default_day < record.probation_until) {
				status.deadline = default_day;
				status.next = InsolvencyRung::Liquidation;
			}
			break;
		case InsolvencyStage::Liquidation:
			status.rung = InsolvencyRung::Liquidation;
			status.deadline = record.deadline;
			status.next = InsolvencyRung::Liquidation;
			break;
		default: break;
	}
	status.months_to_deadline = GetMonthsUntil(context.today, status.deadline);
	if (record.stage == InsolvencyStage::Probation) {
		/* The ceiling rises with a clean record, step by step, while the probation lasts. */
		const uint clean = GetProbationCleanMonths(GetMonthsUntil(record.restructured, context.today), credit.months_since_arrears);
		const std::optional<uint> rise = GetProbationCeilingMonthsToRise(clean);
		if (rise.has_value()) {
			const TimerGameEconomy::Date when = context.month_start(context.today, *rise);
			if (when < record.probation_until) {
				status.next_grade_ceiling = GetProbationCeiling(clean + *rise);
				status.grade_ceiling_rises = when;
			}
		}
	}
	status.dividends_barred = in_arrears || status.court != CourtRestriction::None;
	status.buybacks_barred = status.court != CourtRestriction::None;
	status.mergers_barred = in_arrears || status.court != CourtRestriction::None;
	status.borrowing_barred = status.court != CourtRestriction::None;
	status.trading_suspended = status.court == CourtRestriction::Proceedings;
	status.file_refusal = _insolvency_court.CheckFiling(company, models, env, context);
	status.due_soon = _insolvency_court.GetDueSoon(company, models, env, context);
	status.in_distress = _insolvency_court.IsInDistress(company, models, env, context);
	return status;
}

/**
 * Preview a restructuring: what the court would do with every claim if the company filed now (or, in
 * proceedings, on its settlement day as things stand): the cash sweep, the restructured loan and its
 * schedule, the new shares and who receives them, the losses, the founder's share before and after, who
 * would control the company, the claw-back and the probation. A filing is settled at once on exactly
 * these terms (collateral pledged is sold to the market at its auction's reserve); the settlement after
 * a default comes a month later, on the figures of that day and the auctions' real prices.
 * @param company The company.
 * @return The preview; RestructuringPreview::refusal says why the company may not file now.
 */
RestructuringPreview PreviewRestructuring(CompanyID company)
{
	RestructuringPreview preview;
	if (!IsCourtCompany(company)) {
		preview.refusal = IsInsolvencyLadderActive() ? InsolvencyRefusal::InvalidCompany : InsolvencyRefusal::BankingDisabled;
		return preview;
	}
	const InsolvencyRecord &record = _insolvency_court.Get(company);
	const CreditContext context = GetCreditContext();
	/* The settlement of a filing is this preview, so it walks the vehicles as the command does: call it on demand, not per repaint. */
	const GameInsolvencyEnvironment env(StockQueryBasis::Now);
	const InsolvencyModels models = GetInsolvencyModels();

	const bool in_proceedings = record.stage == InsolvencyStage::Restructuring;
	preview.refusal = in_proceedings ? InsolvencyRefusal::None : _insolvency_court.CheckFiling(company, models, env, context);
	preview.settlement = in_proceedings ? record.deadline : context.today;
	const RestructuringForecast forecast = _insolvency_court.Forecast(company, models, env, context);
	for (size_t i = 0; i < forecast.claims.size(); i++) {
		preview.claims.push_back({forecast.claims[i].debt, forecast.claims[i].creditor, forecast.claims[i].seniority, forecast.plan.claims[i]});
	}
	preview.plan = forecast.plan;
	preview.clawback = forecast.clawback;
	preview.collateral_proceeds = forecast.collateral_proceeds;
	preview.rate = forecast.terms.rate;
	if (forecast.plan.termed > 0) {
		preview.first_payment = context.month_start(preview.settlement, INSOLVENCY_PAYMENT_HOLIDAY_MONTHS + 1);
		preview.maturity = context.month_start(preview.settlement, INSOLVENCY_PAYMENT_HOLIDAY_MONTHS + forecast.plan.installments);
	}
	preview.probation_until = context.month_start(preview.settlement, INSOLVENCY_PROBATION_MONTHS);

	/* Every company's stake afterwards: its holding and what the conversion gives it. */
	if (_stock_market.HasCompany(company)) {
		const StockIssuer &issuer = _stock_market.Get(company);
		const ShareCount total_after = issuer.total_shares + forecast.plan.new_shares;
		for (CompanyID holder = CompanyID::Begin(); holder < MAX_COMPANIES; ++holder) {
			ShareCount shares = issuer.holdings[holder];
			for (size_t i = 0; i < forecast.claims.size(); i++) {
				const Creditor &creditor = forecast.claims[i].creditor;
				if (creditor.kind == CreditorKind::Company && creditor.company == holder) shares += forecast.plan.claims[i].shares;
			}
			if (shares <= 0 || total_after <= 0) continue;
			const BasisPoints stake = ToBasisPoints(shares.base(), total_after.base(), Rounding::Down);
			preview.stakes_after.emplace_back(holder, stake);
			if (HasMergerControl(shares, total_after)) preview.controller_after = holder;
		}
	}
	return preview;
}

/**
 * List the companies in liquidation that are offered as a whole now, as a possible buyer sees them.
 * @param viewer The possible buyer.
 * @return The companies, in company order.
 */
std::vector<CompanyForSale> GetCompaniesForSale(CompanyID viewer)
{
	std::vector<CompanyForSale> list;
	if (!IsInsolvencyLadderActive()) return list;
	for (const Company *c : Company::Iterate()) {
		if (!IsCourtCompany(c->index)) continue;
		const InsolvencyRecord &record = _insolvency_court.Get(c->index);
		if (record.stage != InsolvencyStage::Liquidation || record.phase != LiquidationPhase::Sale) continue;
		CompanyForSale sale;
		sale.company = c->index;
		sale.price = record.sale_price;
		sale.until = record.deadline;
		sale.asked = Company::IsValidID(viewer) && viewer != c->index && c->bankrupt_asked.Test(viewer);
		if (!Company::IsValidID(viewer) || viewer == c->index) {
			sale.refusal = STR_ERROR_INSOLVENCY_NOT_ASKED;
		} else if (StringID refusal = GetCompanyPurchaseRefusal(viewer); refusal != INVALID_STRING_ID) {
			sale.refusal = refusal;
		} else if (!sale.asked) {
			sale.refusal = STR_ERROR_INSOLVENCY_NOT_ASKED;
		}
		list.push_back(sale);
	}
	return list;
}

/**
 * Get what a buyer of a company in liquidation pays and takes over: the price fixed at the liquidation's
 * opening, what the business is worth now part by part (vehicles, loans to others, shareholdings, earnings)
 * and what the court would ask for it now, how many vehicles it runs; the cash and the debts that stay
 * with the estate (the price pays the creditors; the buyer takes the business free of debts).
 * @param company The company.
 * @return The terms; zeros for a company that is not for sale.
 */
CompanySaleTerms GetCompanySaleTerms(CompanyID company)
{
	CompanySaleTerms terms;
	if (!IsInsolvencyLadderActive() || !IsCourtCompany(company)) return terms;
	const InsolvencyRecord &record = _insolvency_court.Get(company);
	terms.price = record.sale_price;
	terms.until = record.deadline;
	terms.value = _insolvency_court.GetGoingConcernValue(company, GetInsolvencyModels(), GameInsolvencyEnvironment(StockQueryBasis::LastValuation));
	terms.price_now = GetGoingConcernPrice(terms.value.GetTotal());
	const Company *c = Company::Get(company);
	for (const GroupStatistics &stats : c->group_all) terms.vehicles += stats.num_vehicle;
	terms.cash = c->money;
	terms.debts = GetCompanyTotalDebt(company);
	terms.grade = GetCompanyCreditGrade(company);
	return terms;
}

/**
 * Describe a restructured loan as a company sees it: what is owed, its share, the next installment.
 * @param loan The loan.
 * @param company The company that looks at it (its debtor or a creditor).
 * @param context The date.
 * @return The description.
 */
static RestructuredLoanInfo DescribeRestructuredLoan(const RestructuredLoan &loan, CompanyID company, const CreditContext &context)
{
	RestructuredLoanInfo info;
	info.loan = loan;
	info.owed = loan.GetPrincipal();
	for (const RestructuredShare &share : loan.shares) {
		if (share.creditor.kind == CreditorKind::Company && share.creditor.company == company) info.owed_to_viewer += share.principal;
	}
	info.next_payment = std::max(context.month_start(context.today, 1), loan.first_payment);
	const uint left = GetRestructuredPaymentsLeft(info.next_payment, loan.maturity);
	for (const RestructuredShare &share : loan.shares) {
		info.next_installment += share.arrears + GetRestructuredInstallment(share.principal - share.arrears, left) + GetMonthlyInterest(share.principal, loan.rate);
	}
	return info;
}

/**
 * List the restructured loans a company owes or has a share in.
 * @param company The company.
 * @return The loans, in the order of their numbers.
 */
std::vector<RestructuredLoanInfo> GetRestructuredLoans(CompanyID company)
{
	std::vector<RestructuredLoanInfo> list;
	if (!IsCourtCompany(company)) return list;
	const CreditContext context = GetCreditContext();
	for (const RestructuredLoan &loan : _debt_market.restructured.loans) {
		RestructuredLoanInfo info = DescribeRestructuredLoan(loan, company, context);
		if (loan.debtor != company && info.owed_to_viewer <= 0) continue;
		list.push_back(std::move(info));
	}
	return list;
}

/**
 * Get the amounts an early repayment of a restructured loan accepts now: from one pound to what is
 * owed or what the cash covers, whichever is less.
 * @param company The debtor.
 * @param loan The loan.
 * @return The range; empty, with the reason, when no amount is accepted.
 */
RestructuredRepaymentRange GetRestructuredRepaymentRange(CompanyID company, uint32_t loan)
{
	RestructuredRepaymentRange range;
	auto refusal_of = [&](Money amount) {
		const InsolvencyActionQuote quote = QuoteInsolvencyAction(company, InsolvencyAction::RepayRestructured, loan, amount);
		if (quote.refusal == InsolvencyRefusal::BankingDisabled) return DebtRefusal::BankingDisabled;
		if (quote.refusal == InsolvencyRefusal::InvalidCompany) return DebtRefusal::InvalidCompany;
		return quote.repayment.refusal;
	};
	range.refusal = refusal_of(range.min);
	if (range.refusal != DebtRefusal::None) return range;
	/* The quote of the smallest amount tells what is owed; the cash bounds it too. */
	const RestructuredLoanQuote smallest = QuoteInsolvencyAction(company, InsolvencyAction::RepayRestructured, loan, range.min).repayment;
	const Money most = std::min(smallest.owed, GetAvailableMoney(company));
	if (most < range.min || refusal_of(most) != DebtRefusal::None) {
		range.refusal = DebtRefusal::NotEnoughCash;
		return range;
	}
	range.max = most;
	return range;
}

/**
 * Preview an early repayment of a restructured loan: its quote and what it leaves behind, from an
 * execution on copies of the debt market and the banks.
 * @param company The debtor.
 * @param loan The loan.
 * @param amount What to repay.
 * @return The preview; only the quote for a refused repayment.
 */
RestructuredRepaymentPreview PreviewRestructuredRepayment(CompanyID company, uint32_t loan, Money amount)
{
	RestructuredRepaymentPreview preview;
	const InsolvencyActionQuote quote = QuoteInsolvencyAction(company, InsolvencyAction::RepayRestructured, loan, amount);
	preview.quote = quote.repayment;
	if (quote.refusal == InsolvencyRefusal::BankingDisabled) preview.quote.refusal = DebtRefusal::BankingDisabled;
	if (quote.refusal == InsolvencyRefusal::InvalidCompany) preview.quote.refusal = DebtRefusal::InvalidCompany;
	if (!quote.IsAllowed()) return preview;

	DebtMarket debt = _debt_market;
	CreditMarket banks = _credit_market;
	const GameDebtEnvironment env(StockQueryBasis::LastValuation, debt, banks);
	const CreditContext context = GetCreditContext();
	const DebtSettlement settlement = debt.RepayRestructured(company, loan, amount, banks, env, context);
	const RestructuredLoan *after = debt.restructured.Find(loan);
	if (after != nullptr) {
		const RestructuredLoanInfo info = DescribeRestructuredLoan(*after, company, context);
		preview.owed_after = info.owed;
		preview.next_installment_after = info.next_installment;
	}
	CompanyAccounts accounts = env.GetAccounts(company);
	ApplyCashToCompanyAccounts(accounts, preview.quote.cash);
	const CompanyBalanceSheet sheet = banks.GetBalanceSheet(company, accounts);
	preview.total_debt_after = GetTotalDebt(sheet);
	preview.arrears_after = GetTotalArrears(sheet);
	return preview;
}

/**
 * Check an action before the court exactly as #CMD_INSOLVENCY would.
 * @param company The acting company.
 * @param action The action.
 * @param subject The restructured loan (repayment).
 * @param amount What to repay (repayment).
 * @return The quote.
 */
InsolvencyActionQuote QuoteInsolvencyAction(CompanyID company, InsolvencyAction action, uint32_t subject, Money amount)
{
	InsolvencyActionQuote quote;
	if (!IsInsolvencyLadderActive()) {
		quote.refusal = InsolvencyRefusal::BankingDisabled;
		return quote;
	}
	if (!IsCourtCompany(company)) {
		quote.refusal = InsolvencyRefusal::InvalidCompany;
		return quote;
	}
	switch (action) {
		case InsolvencyAction::File:
			quote.refusal = _insolvency_court.CheckFiling(company, GetInsolvencyModels(), GameInsolvencyEnvironment(StockQueryBasis::Now), GetCreditContext());
			break;
		case InsolvencyAction::RepayRestructured:
			quote.repayment = _debt_market.QuoteRestructuredRepayment(company, subject, amount, _credit_market, GameDebtEnvironment(StockQueryBasis::Now));
			if (!quote.repayment.IsAllowed()) quote.refusal = InsolvencyRefusal::Repayment;
			break;
		default:
			quote.refusal = InsolvencyRefusal::InvalidAction;
			break;
	}
	return quote;
}

/**
 * Check whether a company is in liquidation.
 * @param company The company.
 * @return True while the court winds it up.
 */
bool IsCompanyInLiquidation(CompanyID company)
{
	return IsCourtCompany(company) && _insolvency_court.Get(company).stage == InsolvencyStage::Liquidation;
}

/**
 * Remember a dividend a founder banked, for the court's claw-back if the company fails soon after.
 * @param company The company that paid it.
 * @param amount The founder's part.
 */
void RecordFounderDividend(CompanyID company, Money amount)
{
	if (IsCourtCompany(company)) _insolvency_court.RecordFounderDividend(company, amount);
}

/**
 * Check whether a company may buy another one outside the stock exchange.
 * @param buyer The buying company.
 * @return INVALID_STRING_ID when it may; otherwise the error.
 */
StringID GetCompanyPurchaseRefusal(CompanyID buyer)
{
	if (!IsInsolvencyLadderActive() || !Company::IsValidID(buyer)) return INVALID_STRING_ID;
	if (GetCompanyCourtRestriction(buyer) != CourtRestriction::None) return STR_ERROR_INSOLVENCY_COURT_ORDER;
	if (IsCompanyInArrears(buyer)) return STR_ERROR_INSOLVENCY_BUYER_IN_ARREARS;
	return INVALID_STRING_ID;
}

/**
 * Get what upstream's purchase of a company (CmdBuyCompany()) charges a buyer, which the court pays out:
 * the sale price (the court's, for a company in liquidation) when the company asked the buyer, upstream's
 * takeover price otherwise. The court's stage does not decide it: a company in liquidation may be taken
 * over by a company it never asked (while the exchange is closed), and a savegame may carry upstream's own
 * offer of a company the court never put up for sale.
 * @param company The company bought; must exist.
 * @param buyer The buyer.
 * @return The price.
 */
Money GetCompanyPurchasePrice(CompanyID company, CompanyID buyer)
{
	const Company *c = Company::Get(company);
	return c->bankrupt_asked.Test(buyer) ? c->bankrupt_value : CalculateHostileTakeoverValue(c);
}

/**
 * Check whether a company may give money away (upstream's give-money command). Only cash beyond every
 * debt and beyond the escrow of its tender offers is its own to give, as upstream gives only cash beyond
 * its own loan: borrowed money handed to a friend before a default would leave its lenders with the loss,
 * and escrow given away would leave an offer unpaid. Nothing at all while it is in arrears or under a
 * court order, when its cash is its creditors' first.
 * @param company The giving company.
 * @param amount What it would give.
 * @return INVALID_STRING_ID when it may; otherwise the error.
 */
StringID GetGiveMoneyRefusal(CompanyID company, Money amount)
{
	if (!_settings_game.corporate.enabled || !Company::IsValidID(company)) return INVALID_STRING_ID;
	if (Company::Get(company)->money - GetTenderEscrow(company) - GetCompanyTotalDebt(company) < amount) return STR_ERROR_INSUFFICIENT_FUNDS;
	if (!IsInsolvencyLadderActive()) return INVALID_STRING_ID;
	if (GetCompanyCourtRestriction(company) != CourtRestriction::None) return STR_ERROR_INSOLVENCY_COURT_ORDER;
	if (IsCompanyInArrears(company)) return STR_ERROR_INSOLVENCY_GIFT_IN_ARREARS;
	return INVALID_STRING_ID;
}

/* Words. */

/**
 * Get the error message of a refused action, for the command.
 * @param refusal The refusal.
 * @return The message.
 */
StringID GetInsolvencyRefusalMessage(InsolvencyRefusal refusal)
{
	switch (refusal) {
		case InsolvencyRefusal::BankingDisabled: return STR_ERROR_INSOLVENCY_DISABLED;
		case InsolvencyRefusal::InvalidCompany: return STR_ERROR_INSOLVENCY_INVALID_COMPANY;
		case InsolvencyRefusal::InProceedings: return STR_ERROR_INSOLVENCY_IN_PROCEEDINGS;
		case InsolvencyRefusal::OnProbation: return STR_ERROR_INSOLVENCY_ON_PROBATION;
		case InsolvencyRefusal::RestructuredRecently: return STR_ERROR_INSOLVENCY_RESTRUCTURED_RECENTLY;
		case InsolvencyRefusal::NotInDistress: return STR_ERROR_INSOLVENCY_NOT_IN_DISTRESS;
		case InsolvencyRefusal::NothingToRestructure: return STR_ERROR_INSOLVENCY_NOTHING_OWED;
		default: return STR_ERROR_INSOLVENCY_INVALID_ACTION;
	}
}

/**
 * Get a refusal as a sentence for a window or tooltip.
 * @param refusal The refusal; not InsolvencyRefusal::None.
 * @return The sentence.
 */
std::string GetInsolvencyRefusalReason(InsolvencyRefusal refusal)
{
	switch (refusal) {
		case InsolvencyRefusal::BankingDisabled: return GetString(STR_INSOLVENCY_REFUSAL_DISABLED);
		case InsolvencyRefusal::InvalidCompany: return GetString(STR_INSOLVENCY_REFUSAL_INVALID_COMPANY);
		case InsolvencyRefusal::InProceedings: return GetString(STR_INSOLVENCY_REFUSAL_IN_PROCEEDINGS);
		case InsolvencyRefusal::OnProbation: return GetString(STR_INSOLVENCY_REFUSAL_ON_PROBATION);
		case InsolvencyRefusal::RestructuredRecently: return GetString(STR_INSOLVENCY_REFUSAL_RESTRUCTURED_RECENTLY, INSOLVENCY_RESTRUCTURING_INTERVAL_MONTHS / 12);
		case InsolvencyRefusal::NotInDistress: return GetString(STR_INSOLVENCY_REFUSAL_NOT_IN_DISTRESS, INSOLVENCY_DISTRESS_HORIZON_MONTHS);
		case InsolvencyRefusal::NothingToRestructure: return GetString(STR_INSOLVENCY_REFUSAL_NOTHING_OWED);
		default: return GetString(STR_INSOLVENCY_REFUSAL_INVALID_ACTION);
	}
}

/**
 * Get the name of a refusal, for debug output and the console.
 * @param refusal The refusal.
 * @return Its name.
 */
std::string_view GetInsolvencyRefusalName(InsolvencyRefusal refusal)
{
	static constexpr std::array<std::string_view, to_underlying(InsolvencyRefusal::End)> NAMES{
		"allowed", "banking disabled", "invalid company", "invalid action", "in proceedings", "on probation", "restructured within a decade", "not in distress",
		"nothing to restructure", "repayment refused",
	};
	return to_underlying(refusal) < NAMES.size() ? NAMES[to_underlying(refusal)] : "invalid";
}

/**
 * Get the name of a rung, for debug output and the console.
 * @param rung The rung.
 * @return Its name.
 */
std::string_view GetInsolvencyRungName(InsolvencyRung rung)
{
	switch (rung) {
		case InsolvencyRung::Solvent: return "solvent";
		case InsolvencyRung::Arrears: return "arrears";
		case InsolvencyRung::Restructuring: return "restructuring";
		case InsolvencyRung::Probation: return "probation";
		case InsolvencyRung::Liquidation: return "liquidation";
		default: return "invalid";
	}
}
