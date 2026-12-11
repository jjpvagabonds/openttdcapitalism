/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file credit_market.cpp The banks and the credit ratings as a self-contained domain model. */

#include "../stdafx.h"
#include "credit_market.h"

#include "../safeguards.h"

/**
 * Check whether a bank's loan is upstream's loan, whose principal the game keeps (Company::current_loan).
 * @param lender The bank.
 * @return True for the Crown Savings Bank.
 */
static bool IsUpstreamLoan(Lender lender)
{
	return GetLenderProfile(lender).basis == LenderLimitBasis::UpstreamMaxLoan;
}

/**
 * Check whether a facility has a committed line open: a review is scheduled.
 * @param facility The facility.
 * @return True while the bank reviews a line.
 */
static bool IsLineOpen(const BankFacility &facility)
{
	return facility.review_months > 0;
}

/**
 * Add up a company's overdue amounts.
 * @param credit The company.
 * @return Its arrears at every bank.
 */
static Money SumArrears(const CompanyCredit &credit)
{
	Money total = 0;
	for (const BankFacility &facility : credit.facilities) total += facility.arrears;
	return total;
}

/**
 * Check whether a company is in arrears with a bank.
 * @param credit The company.
 * @return True when anything is overdue to a bank.
 */
static bool HasArrears(const CompanyCredit &credit)
{
	return SumArrears(credit) > 0;
}

/**
 * Add up what a company owes its other creditors (bondholders, companies) that is overdue.
 * @param accounts Its figures, with the other debts (CompanyAccounts::other_debts).
 * @return The overdue amounts.
 */
static Money SumOtherArrears(const CompanyAccounts &accounts)
{
	Money total = 0;
	for (const DebtPosition &debt : accounts.other_debts) total += debt.arrears;
	return total;
}

/**
 * Check whether a company is in arrears with any creditor: a bank, its bondholders, a company, the
 * term loan of a restructuring, or the Crown Savings Bank for an overdraft beyond what the Crown loan
 * could still draw (GetCrownOverdraftArrears(): what drove upstream's bankruptcy countdown). One record
 * of arrears covers them all: the grade, the grace period and the default.
 * @param credit The company.
 * @param accounts Its figures, with the other debts.
 * @return True when anything is overdue.
 */
static bool IsInArrearsWithAnyone(const CompanyCredit &credit, const CompanyAccounts &accounts)
{
	return HasArrears(credit) || SumOtherArrears(accounts) > 0 || GetCrownOverdraftArrears(accounts) > 0;
}

/**
 * Get a bank's covenant status for a company. Debt the collateral pledged to the bank secures (up to
 * its lending value) is not counted against the leverage covenant: the bank lends against it.
 * @param profile The bank.
 * @param lender The bank, for its collateral.
 * @param grade The company's grade.
 * @param sheet The company's balance sheet.
 * @return The covenants and the headroom.
 */
static BankCovenantStatus GetCovenantStatus(const LenderProfile &profile, Lender lender, CreditGrade grade, const CompanyBalanceSheet &sheet)
{
	const Money asset_value = GetAssetValue(sheet);
	const Money net_debt = std::max<Money>(GetNetDebt(sheet) - sheet.collateral[to_underlying(lender)], 0);
	return GetLenderCovenantStatus(profile, grade, GetLeverageOf(net_debt, asset_value), net_debt, asset_value);
}

/**
 * Add a cash flow to a settlement.
 * @param settlement The settlement.
 * @param company The company.
 * @param lender The bank.
 * @param kind Interest or principal.
 * @param amount Positive when the company receives money; nothing is added for zero.
 */
static void AddFlow(BankSettlement &settlement, CompanyID company, Lender lender, BankFlowKind kind, Money amount)
{
	if (amount == 0) return;
	settlement.flows.push_back({company, lender, kind, amount});
}

/**
 * Add a credit event to a settlement.
 * @param settlement The settlement.
 * @param kind What happened.
 * @param company The company.
 * @param lender The bank, or Lender::End.
 * @param amount The money concerned.
 */
static void AddEvent(BankSettlement &settlement, CreditEventKind kind, CompanyID company, Lender lender, Money amount)
{
	settlement.events.push_back({kind, company, lender, amount, CreditGrade::End, CreditGrade::End});
}

/**
 * Change a company's figures by a cash flow of the banks, so later steps of the same operation see it.
 * @param accounts The figures.
 * @param amount Positive when the company receives money.
 */
static void ApplyCashToAccounts(CompanyAccounts &accounts, Money amount)
{
	accounts.cash += amount;
	accounts.available_cash += amount;
}

/**
 * Get a company's figures as they will be after a draw or a repayment.
 * @param request The draw or repayment.
 * @param quote Its quote (the interest a repayment in full settles).
 * @return The figures afterwards.
 */
static CompanyAccounts GetAccountsAfter(const BankRequest &request, const BankQuote &quote)
{
	CompanyAccounts after = request.accounts;
	const Money change = request.action == BankAction::Draw ? request.amount : -request.amount;
	ApplyCashToAccounts(after, change - quote.interest);
	if (IsUpstreamLoan(request.lender)) after.crown_loan += change;
	return after;
}

/** Drop the whole market. */
void CreditMarket::Clear()
{
	this->companies.ResetAll();
}

/**
 * Register a newly founded company: no facilities, the default grade until it is rated (Rate()).
 * @param company The company; it must not be registered yet.
 */
void CreditMarket::AddCompany(CompanyID company)
{
	this->companies.Create(company);
}

/**
 * Check whether a company is registered.
 * @param company The company.
 * @return True when the market knows it.
 */
bool CreditMarket::HasCompany(CompanyID company) const
{
	return this->companies.Has(company);
}

/**
 * Get a registered company.
 * @param company The company; must be registered.
 * @return Its state.
 */
const CompanyCredit &CreditMarket::Get(CompanyID company) const
{
	return this->companies.Get(company);
}

/**
 * Get a registered company for changing it.
 * @param company The company; must be registered.
 * @return Its state.
 */
CompanyCredit &CreditMarket::GetMutable(CompanyID company)
{
	return this->companies.Get(company);
}

/**
 * Assemble a company's balance sheet: its figures from the game, every bank's debt (the Crown
 * Savings Bank's is upstream's loan) with this month's rates, and the interest paid per quarter.
 * @param company The company; an unregistered company has only its Crown loan.
 * @param accounts Its figures.
 * @return The balance sheet.
 */
CompanyBalanceSheet CreditMarket::GetBalanceSheet(CompanyID company, const CompanyAccounts &accounts) const
{
	CompanyBalanceSheet sheet;
	sheet.cash = accounts.cash;
	sheet.vehicles = accounts.vehicles;
	sheet.shareholdings = accounts.shareholdings;
	sheet.receivables = accounts.receivables;
	sheet.collateral = accounts.collateral;
	sheet.retained_earnings = accounts.retained_earnings;
	sheet.quarterly_profit = accounts.quarterly_profit;
	sheet.quarters = accounts.quarters;
	sheet.quarterly_costs = accounts.quarterly_costs;

	const CompanyCredit *credit = this->HasCompany(company) ? &this->Get(company) : nullptr;
	for (Lender lender = Lender::CrownSavings; lender != Lender::End; lender = static_cast<Lender>(to_underlying(lender) + 1)) {
		DebtPosition debt;
		debt.kind = DebtKind::BankLoan;
		debt.lender = lender;
		if (IsUpstreamLoan(lender)) debt.principal = accounts.crown_loan;
		if (credit != nullptr) {
			const BankFacility &facility = credit->facilities[to_underlying(lender)];
			if (!IsUpstreamLoan(lender)) debt.principal = facility.drawn;
			debt.arrears = facility.arrears;
			debt.rate = facility.rate;
			if (IsUpstreamLoan(lender)) sheet.overdraft_rate = facility.rate;
		}
		sheet.debts.push_back(debt);
	}
	sheet.debts.insert(sheet.debts.end(), accounts.other_debts.begin(), accounts.other_debts.end());
	if (credit != nullptr) {
		for (size_t quarter = 0; quarter < CREDIT_PROFIT_QUARTERS; quarter++) sheet.quarterly_interest[quarter] = credit->interest_paid[quarter + 1];
	}
	return sheet;
}

/**
 * Get how a bank's limit for a company comes about.
 * - Crown Savings Bank: upstream's maximum loan, for its own loan.
 * - Asset-based banks: the company's total debt may reach the asset value times the bank's advance,
 *   the appetite factor and the grade factor, plus what collateral pledged to the bank adds (the
 *   ceiling); the bank's own loan may grow into what the other debt (banks, bonds, companies)
 *   leaves of it. A bank with lines also stops at the committed line.
 * @param credit The company.
 * @param lender The bank.
 * @param sheet The company's balance sheet.
 * @param accounts Its figures.
 * @param context The climate.
 * @return The limit and its parts.
 */
BankLimit CreditMarket::GetLimit(const CompanyCredit &credit, Lender lender, const CompanyBalanceSheet &sheet, const CompanyAccounts &accounts, const CreditContext &context) const
{
	const LenderProfile &profile = GetLenderProfile(lender);
	BankLimit limit;
	if (profile.basis == LenderLimitBasis::UpstreamMaxLoan) {
		limit.grade_factor = GetLenderGradeFactor(profile, credit.record.grade);
		limit.ceiling = std::max<Money>(accounts.crown_limit, 0);
		limit.limit = limit.ceiling;
		return limit;
	}

	const BankFacility &facility = credit.facilities[to_underlying(lender)];
	limit.asset_value = GetAssetValue(sheet);
	limit.advance = profile.advance;
	limit.appetite_factor = GetAppetiteFactor(context.credit_appetite, profile.appetite_sensitivity);
	limit.grade_factor = GetLenderGradeFactor(profile, credit.record.grade);
	limit.collateral = sheet.collateral[to_underlying(lender)];
	limit.secured_extension = GetLenderSecuredExtension(profile, limit.asset_value, context.credit_appetite, credit.record.grade, limit.collateral);
	limit.ceiling = GetLenderCeiling(profile, limit.asset_value, context.credit_appetite, credit.record.grade) + limit.secured_extension;
	limit.other_debt = GetTotalDebt(sheet) - facility.drawn;
	const Money room = std::max<Money>(limit.ceiling - limit.other_debt, 0);
	if (IsLineOpen(facility)) {
		limit.line = facility.line;
		limit.limit = std::min(facility.line, room);
	} else {
		limit.limit = room;
	}
	return limit;
}

/**
 * Check whether a bank lends to a company at all now, whatever the amount.
 * @param credit The company.
 * @param lender The bank.
 * @param limit The bank's limit for it.
 * @param accounts Its figures.
 * @return BankRefusal::None, or why the bank does not lend.
 */
BankRefusal CreditMarket::GetDrawEligibility(const CompanyCredit &credit, Lender lender, const BankLimit &limit, const CompanyAccounts &accounts) const
{
	const LenderProfile &profile = GetLenderProfile(lender);
	/* In proceedings the court decides; on probation only the Crown's working line is left (insolvency_court.h). */
	if (credit.record.court == CourtRestriction::Proceedings) return BankRefusal::CourtOrder;
	if (credit.record.court == CourtRestriction::Probation && !IsUpstreamLoan(lender)) return BankRefusal::CourtOrder;
	if (!profile.lends_in_arrears && IsInArrearsWithAnyone(credit, accounts)) return BankRefusal::InArrears;
	if (credit.facilities[to_underlying(lender)].called) return BankRefusal::LoanCalled;
	if (GetLenderGradeFactor(profile, credit.record.grade) <= 0) return BankRefusal::GradeTooLow;
	if (profile.basis == LenderLimitBasis::AssetValue && limit.asset_value <= 0) return BankRefusal::NoAssetValue;
	if (profile.basis == LenderLimitBasis::UpstreamMaxLoan && accounts.crown_loan >= accounts.crown_limit) return BankRefusal::MaximumLoan;
	return BankRefusal::None;
}

/**
 * Get what the banks would still lend a company now: the Crown Savings Bank's headroom, and the most
 * the other banks would lend together. Those share the total debt their ceilings apply to, so they
 * are filled in order of their ceilings, the lowest first (which lends the most in total), each up to
 * its own line. A draw from any bank lowers this by at least the amount drawn, so a draw never adds
 * to the liquidity the rating counts.
 * @param company The company; must be registered.
 * @param sheet Its balance sheet.
 * @param accounts Its figures.
 * @param context The climate.
 * @return The borrowing capacity; zero or more.
 */
Money CreditMarket::GetBorrowingCapacity(CompanyID company, const CompanyBalanceSheet &sheet, const CompanyAccounts &accounts, const CreditContext &context) const
{
	const CompanyCredit &credit = this->Get(company);
	Money capacity = 0;

	struct Candidate {
		Money ceiling; ///< The bank's ceiling on the total debt.
		Money headroom; ///< What its own line leaves; the ceiling for a bank without a line.
		Lender lender; ///< The bank, to order equal ceilings.
	};
	std::vector<Candidate> candidates;
	for (Lender lender = Lender::CrownSavings; lender != Lender::End; lender = static_cast<Lender>(to_underlying(lender) + 1)) {
		const BankLimit limit = this->GetLimit(credit, lender, sheet, accounts, context);
		if (this->GetDrawEligibility(credit, lender, limit, accounts) != BankRefusal::None) continue;
		if (IsUpstreamLoan(lender)) {
			capacity += std::max<Money>(limit.limit - accounts.crown_loan, 0);
			continue;
		}
		const BankFacility &facility = credit.facilities[to_underlying(lender)];
		const Money headroom = IsLineOpen(facility) ? std::max<Money>(facility.line - facility.drawn, 0) : limit.ceiling;
		candidates.push_back({limit.ceiling, headroom, lender});
	}
	std::ranges::sort(candidates, [](const Candidate &a, const Candidate &b) { return a.ceiling != b.ceiling ? a.ceiling < b.ceiling : a.lender < b.lender; });

	Money total_debt = GetTotalDebt(sheet);
	for (const Candidate &candidate : candidates) {
		const Money draw = std::max<Money>(std::min(candidate.headroom, candidate.ceiling - total_debt), 0);
		capacity += draw;
		total_debt += draw;
	}
	return capacity;
}

/**
 * Gather what a rating of a company needs.
 * @param company The company; must be registered.
 * @param accounts Its figures.
 * @param context The climate.
 * @return The inputs of AssessCredit().
 */
CreditAssessmentInputs CreditMarket::GetAssessmentInputs(CompanyID company, const CompanyAccounts &accounts, const CreditContext &context) const
{
	const CompanyCredit &credit = this->Get(company);
	CreditAssessmentInputs inputs;
	inputs.sheet = this->GetBalanceSheet(company, accounts);
	inputs.borrowing_capacity = this->GetBorrowingCapacity(company, inputs.sheet, accounts, context);
	inputs.in_arrears = IsInArrearsWithAnyone(credit, accounts);
	inputs.months_since_arrears = credit.record.months_since_arrears;
	return inputs;
}

/**
 * Get what a company owes the banks other than the Crown Savings Bank, whose loan is upstream's.
 * @param company The company.
 * @return The principal; zero for an unregistered company.
 */
Money CreditMarket::GetBankDebt(CompanyID company) const
{
	if (!this->HasCompany(company)) return 0;
	Money debt = 0;
	for (const BankFacility &facility : this->Get(company).facilities) debt += facility.drawn;
	return debt;
}

/**
 * Get a company's overdue amounts at the banks; its other creditors' are in the debt market.
 * @param company The company.
 * @return The arrears at every bank; zero for an unregistered company.
 */
Money CreditMarket::GetArrears(CompanyID company) const
{
	return this->HasCompany(company) ? SumArrears(this->Get(company)) : Money{0};
}

/**
 * Check whether a company is in arrears with a bank.
 * @param company The company.
 * @return True when anything is overdue to a bank.
 */
bool CreditMarket::IsInArrears(CompanyID company) const
{
	return this->GetArrears(company) > 0;
}

/**
 * Add interest a company paid to another creditor (a bond's coupon, a loan from a company) to its
 * interest record, so the earnings before interest add it back as they add back the banks' interest.
 * @param company The company; nothing happens for an unregistered one.
 * @param amount The interest paid; positive.
 */
void CreditMarket::RecordInterestPaid(CompanyID company, Money amount)
{
	if (!this->HasCompany(company) || amount <= 0) return;
	this->GetMutable(company).interest_paid[0] += amount;
}

/**
 * Get the interest a company pays for a month at its current balances and this month's rates,
 * including the interest on an overdraft.
 * @param company The company; must be registered.
 * @param accounts Its figures.
 * @return The interest.
 */
Money CreditMarket::GetMonthlyInterest(CompanyID company, const CompanyAccounts &accounts) const
{
	const CompanyBalanceSheet sheet = this->GetBalanceSheet(company, accounts);
	Money interest = ::GetMonthlyInterest(std::max<Money>(-accounts.available_cash, 0), sheet.overdraft_rate);
	for (const DebtPosition &debt : sheet.debts) interest += ::GetMonthlyInterest(debt.principal, debt.rate);
	return interest;
}

/**
 * Describe a company's facility at a bank: eligibility, the limit and how it comes about, the rate
 * and its parts, the covenants and their headroom, the schedule and the arrears.
 * @param company The company; must be registered.
 * @param lender The bank; must be valid.
 * @param accounts The company's figures.
 * @param context The climate.
 * @return The terms.
 */
BankFacilityTerms CreditMarket::GetFacilityTerms(CompanyID company, Lender lender, const CompanyAccounts &accounts, const CreditContext &context) const
{
	const CompanyCredit &credit = this->Get(company);
	const BankFacility &facility = credit.facilities[to_underlying(lender)];
	const LenderProfile &profile = GetLenderProfile(lender);
	const CompanyBalanceSheet sheet = this->GetBalanceSheet(company, accounts);

	BankFacilityTerms terms;
	terms.lender = lender;
	terms.limit = this->GetLimit(credit, lender, sheet, accounts, context);
	terms.drawn = IsUpstreamLoan(lender) ? accounts.crown_loan : facility.drawn;
	terms.available = std::max<Money>(terms.limit.limit - terms.drawn, 0);
	terms.arrears = facility.arrears;
	terms.rate_now = GetLenderRate(profile, context.base_rate, credit.record.grade, context.interest_setting);
	terms.rate_charged = facility.rate;
	terms.monthly_interest = ::GetMonthlyInterest(terms.drawn, facility.rate);
	terms.covenants = GetCovenantStatus(profile, lender, credit.record.grade, sheet);
	terms.review_months = facility.review_months;
	terms.due = facility.due;
	terms.due_months = facility.due_months;
	terms.called = facility.called;
	terms.draw_refusal = this->GetDrawEligibility(credit, lender, terms.limit, accounts);
	if (terms.draw_refusal == BankRefusal::None && terms.available <= 0) terms.draw_refusal = BankRefusal::AboveLimit;
	return terms;
}

/**
 * Check and price a draw or a repayment.
 * @param request The request.
 * @return The quote.
 */
BankQuote CreditMarket::Quote(const BankRequest &request) const
{
	if (!this->HasCompany(request.company)) return BankQuote::Refused(BankRefusal::InvalidCompany);
	if (!IsValidLender(request.lender)) return BankQuote::Refused(BankRefusal::InvalidLender);
	if (request.amount <= 0) return BankQuote::Refused(BankRefusal::InvalidAmount);
	switch (request.action) {
		case BankAction::Draw: return this->QuoteDraw(request);
		case BankAction::Repay: return this->QuoteRepay(request);
		default: return BankQuote::Refused(BankRefusal::InvalidAction);
	}
}

/**
 * Quote a draw. The Crown Savings Bank applies upstream's rules for its loan exactly
 * (CmdIncreaseLoan(): steps of LOAN_INTERVAL, upstream's maximum loan), so its quote predicts
 * upstream's command. A bank with a grade covenant also refuses a draw after which the company's
 * review would break it: lending only to call the loan at once would be a trap.
 * @param request The draw.
 * @return The quote; BankQuote::limit is the most the facility may reach now.
 */
BankQuote CreditMarket::QuoteDraw(const BankRequest &request) const
{
	const CompanyCredit &credit = this->Get(request.company);
	const BankFacility &facility = credit.facilities[to_underlying(request.lender)];
	const LenderProfile &profile = GetLenderProfile(request.lender);
	const CompanyBalanceSheet sheet = this->GetBalanceSheet(request.company, request.accounts);
	const BankLimit limit = this->GetLimit(credit, request.lender, sheet, request.accounts, request.context);

	const BankRefusal eligibility = this->GetDrawEligibility(credit, request.lender, limit, request.accounts);
	if (eligibility != BankRefusal::None) return BankQuote::Refused(eligibility);

	const bool upstream = IsUpstreamLoan(request.lender);
	const Money drawn = upstream ? request.accounts.crown_loan : facility.drawn;
	BankQuote quote;
	quote.amount = request.amount;
	quote.cash = request.amount;
	quote.limit = limit.limit;
	quote.rate = facility.rate;
	if (upstream && (request.amount < LOAN_INTERVAL || request.amount % LOAN_INTERVAL != 0)) {
		quote.refusal = BankRefusal::LoanStep;
	} else if (request.amount > limit.limit - drawn) {
		quote.refusal = BankRefusal::AboveLimit;
	} else if (request.accounts.cash > Money::max() - request.amount) {
		quote.refusal = BankRefusal::TooMuchCash;
	} else if (profile.covenant_min_grade != CreditGrade::End) {
		CreditMarket after = *this;
		const BankSettlement settlement = after.Apply(request, quote);
		for (const CreditEvent &event : settlement.events) {
			if (event.kind == CreditEventKind::Call && event.lender == request.lender) quote.refusal = BankRefusal::BreachesCovenant;
		}
	}
	return quote;
}

/**
 * Quote a repayment. Overdue amounts are repaid first. A repayment in full to a bank that does not
 * charge into an overdraft settles the interest accrued this month with it, so a loan repaid in full
 * leaves nothing owing that could fall into arrears at the month's end. The Crown Savings Bank
 * applies upstream's rules (CmdDecreaseLoan()) and charges its interest monthly, as upstream did.
 * @param request The repayment.
 * @return The quote; BankQuote::limit is what is owed.
 */
BankQuote CreditMarket::QuoteRepay(const BankRequest &request) const
{
	const CompanyCredit &credit = this->Get(request.company);
	const BankFacility &facility = credit.facilities[to_underlying(request.lender)];
	const bool upstream = IsUpstreamLoan(request.lender);
	const Money owed = upstream ? request.accounts.crown_loan : facility.drawn;
	/* In proceedings no creditor is paid ahead of the others: the court pays them all at once. */
	if (credit.record.court == CourtRestriction::Proceedings) return BankQuote::Refused(BankRefusal::CourtOrder);
	if (owed <= 0) return BankQuote::Refused(BankRefusal::NothingToRepay);
	if (upstream && (request.amount < LOAN_INTERVAL || request.amount % LOAN_INTERVAL != 0)) return BankQuote::Refused(BankRefusal::LoanStep);
	if (request.amount > owed) return BankQuote::Refused(BankRefusal::RepayTooMuch);

	BankQuote quote;
	quote.amount = request.amount;
	quote.limit = owed;
	quote.rate = facility.rate;
	quote.arrears_paid = std::min(facility.arrears, request.amount);
	if (request.amount == owed && !GetLenderProfile(request.lender).charges_into_overdraft) {
		quote.interest = GetMonthInterest(facility.balance_days, facility.rate, request.context.days_in_month);
	}
	quote.cash = -(request.amount + quote.interest);
	if (request.accounts.available_cash < request.amount + quote.interest) quote.refusal = BankRefusal::NotEnoughCash;
	return quote;
}

/**
 * Execute a draw or a repayment exactly as quoted, then review the rating: a draw can only lower
 * the grade (CreditReviewKind::Borrowing), a repayment is reviewed as a credit event (it may cure
 * arrears). A review may make a bank call its loan.
 * @param request The request; it must be allowed.
 * @return The cash flow (the Crown Savings Bank's principal is upstream's loan: the caller moves it
 * through upstream's loan commands) and the credit events.
 */
BankSettlement CreditMarket::Execute(const BankRequest &request)
{
	const BankQuote quote = this->Quote(request);
	assert(quote.IsAllowed());
	if (!quote.IsAllowed()) return {}; // Asserts are off in release builds; never execute a refused action.
	return this->Apply(request, quote);
}

/**
 * Apply a draw or a repayment that was quoted, without checking it again.
 * @param request The request.
 * @param quote Its quote; must be allowed.
 * @return The settlement.
 */
BankSettlement CreditMarket::Apply(const BankRequest &request, const BankQuote &quote)
{
	CompanyCredit &credit = this->GetMutable(request.company);
	BankFacility &facility = credit.facilities[to_underlying(request.lender)];
	const LenderProfile &profile = GetLenderProfile(request.lender);
	const bool upstream = IsUpstreamLoan(request.lender);
	const CompanyAccounts after = GetAccountsAfter(request, quote);

	BankSettlement settlement;
	if (request.action == BankAction::Draw) {
		if (!upstream) {
			if (profile.review_months > 0 && !IsLineOpen(facility)) {
				/* The first draw opens a line at what the bank offers now; it is reviewed in a year. */
				facility.line = quote.limit;
				facility.review_months = profile.review_months;
				AddEvent(settlement, CreditEventKind::LineOpened, request.company, request.lender, facility.line);
			}
			facility.drawn += quote.amount;
		}
		AddFlow(settlement, request.company, request.lender, BankFlowKind::Principal, quote.amount);
		AddEvent(settlement, CreditEventKind::Draw, request.company, request.lender, quote.amount);
		this->Review(request.company, after, request.context, CreditReviewKind::Borrowing, settlement);
		return settlement;
	}

	if (quote.interest > 0) {
		AddFlow(settlement, request.company, request.lender, BankFlowKind::Interest, -quote.interest);
		credit.interest_paid[0] += quote.interest;
		facility.balance_days = 0;
	}
	if (!upstream) {
		facility.arrears -= quote.arrears_paid;
		facility.drawn -= quote.amount;
		facility.due = std::max<Money>(facility.due - (quote.amount - quote.arrears_paid), 0);
		if (facility.drawn <= 0) {
			/* Repaid in full: a called loan is settled. */
			facility.called = false;
			facility.due = 0;
			facility.due_months = 0;
		}
	}
	AddFlow(settlement, request.company, request.lender, BankFlowKind::Principal, -quote.amount);
	AddEvent(settlement, CreditEventKind::Repay, request.company, request.lender, quote.amount);
	this->UpdateArrears(request.company, IsInArrearsWithAnyone(credit, after), false, true, request.context, settlement);
	this->Review(request.company, after, request.context, CreditReviewKind::Event, settlement);
	return settlement;
}

/**
 * Apply what the sale of collateral recovered for a bank: the company (whose asset was sold, and who
 * received the proceeds) pays it to the bank, overdue amounts first, without the checks of a
 * repayment (the money is earmarked). The caller brings the arrears up to date afterwards
 * (ReviewArrears()), once every creditor of the sale has been paid.
 * @param company The company; must be registered.
 * @param lender The bank; not the Crown Savings Bank, which takes no pledges.
 * @param amount What the sale brought for the bank; at most what is owed to it is taken.
 * @return The principal repaid (flow) and the event.
 */
BankSettlement CreditMarket::Recover(CompanyID company, Lender lender, Money amount)
{
	assert(!IsUpstreamLoan(lender));
	BankSettlement settlement;
	CompanyCredit &credit = this->GetMutable(company);
	BankFacility &facility = credit.facilities[to_underlying(lender)];
	const Money paid = std::min(std::max<Money>(amount, 0), facility.drawn);
	if (paid > 0) {
		const Money arrears_paid = std::min(facility.arrears, paid);
		facility.arrears -= arrears_paid;
		facility.drawn -= paid;
		facility.due = std::max<Money>(facility.due - (paid - arrears_paid), 0);
		if (facility.drawn <= 0) {
			facility.called = false;
			facility.due = 0;
			facility.due_months = 0;
		}
		AddFlow(settlement, company, lender, BankFlowKind::Principal, -paid);
		AddEvent(settlement, CreditEventKind::Repay, company, lender, paid);
	}
	return settlement;
}

/**
 * Bring a company's arrears record up to date after a payment to any of its creditors (a repayment
 * to a bank, a bond redeemed, a loan from a company repaid, collateral sold), and review the rating
 * if the arrears began or ended: a repayment is a credit event.
 * @param company The company; nothing happens for an unregistered one.
 * @param accounts Its figures after the payment, with its other debts.
 * @param context The climate and the date.
 * @param settlement The settlement to add events to.
 */
void CreditMarket::ReviewArrears(CompanyID company, const CompanyAccounts &accounts, const CreditContext &context, BankSettlement &settlement)
{
	if (!this->HasCompany(company)) return;
	if (this->UpdateArrears(company, IsInArrearsWithAnyone(this->Get(company), accounts), false, true, context, settlement)) {
		this->Review(company, accounts, context, CreditReviewKind::Event, settlement);
	}
}

/**
 * Preview a draw or a repayment: its quote and what it would leave behind, from an execution on a
 * copy of the market, so the preview is exactly what the execution does.
 * @param request The request.
 * @return The preview; only the quote for a refused request.
 */
BankPreview CreditMarket::Preview(const BankRequest &request) const
{
	BankPreview preview;
	preview.quote = this->Quote(request);
	if (!preview.quote.IsAllowed()) return preview;

	CreditMarket after = *this;
	const BankSettlement settlement = after.Apply(request, preview.quote);
	const CompanyAccounts accounts = GetAccountsAfter(request, preview.quote);
	const BankFacilityTerms terms = after.GetFacilityTerms(request.company, request.lender, accounts, request.context);
	preview.drawn_after = terms.drawn;
	preview.available_after = terms.available;
	preview.total_debt_after = GetTotalDebt(after.GetBalanceSheet(request.company, accounts));
	preview.monthly_interest_after = after.GetMonthlyInterest(request.company, accounts);
	preview.grade_after = after.Get(request.company).record.grade;
	preview.score_after = after.Get(request.company).record.score;
	preview.arrears_after = after.GetArrears(request.company);
	for (Lender lender = Lender::CrownSavings; lender != Lender::End; lender = static_cast<Lender>(to_underlying(lender) + 1)) {
		preview.covenants_after[to_underlying(lender)] = after.GetFacilityTerms(request.company, lender, accounts, request.context).covenants;
	}
	for (const CreditEvent &event : settlement.events) {
		if (event.kind == CreditEventKind::Call) preview.loan_called = true;
	}
	return preview;
}

/**
 * Add a day's balances to the interest accrual of the month: every facility's principal (the Crown
 * Savings Bank's is upstream's loan) and the overdraft. Interest is charged on the average daily
 * balance, so borrowing within a month is not free.
 * @param company The company; nothing happens for an unregistered one.
 * @param crown_loan Upstream's loan at the start of the day.
 * @param overdraft The overdraft (negative available cash, as a positive amount) at the start of the day.
 */
void CreditMarket::AccrueDay(CompanyID company, Money crown_loan, Money overdraft)
{
	if (!this->HasCompany(company)) return;
	CompanyCredit &credit = this->GetMutable(company);
	/* The court's stay: nothing accrues while the company is before the court; its claims stand as they were when the proceedings opened. */
	if (credit.record.court == CourtRestriction::Proceedings) return;
	for (Lender lender = Lender::CrownSavings; lender != Lender::End; lender = static_cast<Lender>(to_underlying(lender) + 1)) {
		BankFacility &facility = credit.facilities[to_underlying(lender)];
		facility.balance_days += IsUpstreamLoan(lender) ? std::max<Money>(crown_loan, 0) : facility.drawn;
	}
	credit.overdraft_balance_days += std::max<Money>(overdraft, 0);
}

/**
 * Charge the interest of the month that ended: the average daily balance at the month's rate. A bank
 * that charges into an overdraft (the Crown Savings Bank, as upstream did) is paid in full; the others
 * are paid what the available cash covers, and the rest is added to the loan and is overdue.
 * @param company The company.
 * @param accounts Its figures; the payments are taken off them.
 * @param days_in_month Days of the month that ended.
 * @param settlement The settlement to add to.
 */
void CreditMarket::ChargeInterest(CompanyID company, CompanyAccounts &accounts, uint days_in_month, BankSettlement &settlement)
{
	CompanyCredit &credit = this->GetMutable(company);
	for (Lender lender = Lender::CrownSavings; lender != Lender::End; lender = static_cast<Lender>(to_underlying(lender) + 1)) {
		BankFacility &facility = credit.facilities[to_underlying(lender)];
		const LenderProfile &profile = GetLenderProfile(lender);
		Money interest = GetMonthInterest(facility.balance_days, facility.rate, days_in_month);
		facility.balance_days = 0;
		if (IsUpstreamLoan(lender)) {
			interest += GetMonthInterest(credit.overdraft_balance_days, facility.rate, days_in_month);
			credit.overdraft_balance_days = 0;
		}
		if (interest <= 0) continue;

		const Money paid = profile.charges_into_overdraft ? interest : std::min(interest, std::max<Money>(accounts.available_cash, 0));
		if (paid > 0) {
			AddFlow(settlement, company, lender, BankFlowKind::Interest, -paid);
			ApplyCashToAccounts(accounts, -paid);
			credit.interest_paid[0] += paid;
		}
		const Money missed = interest - paid;
		if (missed > 0) {
			/* Upstream's loan is never in arrears: its bank charges into the overdraft. */
			assert(!IsUpstreamLoan(lender));
			facility.drawn += missed;
			facility.arrears += missed;
			AddEvent(settlement, CreditEventKind::PaymentMissed, company, lender, missed);
		}
	}
}

/**
 * Collect what is due: principal whose deadline has come (the excess over a cut line, a called loan),
 * then every overdue amount, as far as the available cash covers it. What is not paid at its
 * deadline is overdue from then on.
 * @param company The company.
 * @param accounts Its figures; the payments are taken off them.
 * @param settlement The settlement to add to.
 */
void CreditMarket::CollectDue(CompanyID company, CompanyAccounts &accounts, BankSettlement &settlement)
{
	CompanyCredit &credit = this->GetMutable(company);
	for (Lender lender = Lender::CrownSavings; lender != Lender::End; lender = static_cast<Lender>(to_underlying(lender) + 1)) {
		if (IsUpstreamLoan(lender)) continue;
		BankFacility &facility = credit.facilities[to_underlying(lender)];

		if (facility.due > 0 || facility.called) {
			if (facility.due_months > 0) facility.due_months--;
			if (facility.due_months == 0) {
				const Money not_overdue = facility.drawn - facility.arrears;
				const Money required = facility.called ? not_overdue : std::min(facility.due, not_overdue);
				const Money paid = std::min(required, std::max<Money>(accounts.available_cash, 0));
				if (paid > 0) {
					AddFlow(settlement, company, lender, BankFlowKind::Principal, -paid);
					ApplyCashToAccounts(accounts, -paid);
					facility.drawn -= paid;
				}
				if (required > paid) {
					facility.arrears += required - paid;
					AddEvent(settlement, CreditEventKind::PaymentMissed, company, lender, required - paid);
				}
				facility.due = 0;
			}
		}

		if (facility.arrears > 0) {
			const Money paid = std::min(facility.arrears, std::max<Money>(accounts.available_cash, 0));
			if (paid > 0) {
				AddFlow(settlement, company, lender, BankFlowKind::Principal, -paid);
				ApplyCashToAccounts(accounts, -paid);
				facility.drawn -= paid;
				facility.arrears -= paid;
			}
		}
		if (facility.drawn <= 0 && facility.called) facility.called = false;
	}
}

/**
 * Bring a company's arrears record up to date after payments: arrears that began or were cured, and
 * at a month's end the months they have lasted (default after the grace period) or the months since
 * the last arrears. The record covers every creditor: it compares with whether the company was in
 * arrears at the last update (CreditRecord::in_arrears).
 * @param company The company.
 * @param in_arrears Whether it is in arrears with any creditor now.
 * @param new_month Whether a month has passed.
 * @param material Whether the overdue amounts are material (GetMaterialArrearsThreshold()): trivial arrears never reach the default.
 * @param context The date.
 * @param settlement The settlement to add events to.
 * @return Whether the arrears began, were cured or turned into a default: the rating is reviewed then.
 */
bool CreditMarket::UpdateArrears(CompanyID company, bool in_arrears, bool new_month, bool material, const CreditContext &context, BankSettlement &settlement)
{
	CompanyCredit &credit = this->GetMutable(company);
	CreditRecord &record = credit.record;
	const bool was_in_arrears = record.in_arrears;
	record.in_arrears = in_arrears;
	if (in_arrears && !was_in_arrears) {
		record.arrears_since = context.today;
		record.arrears_months = 0;
		record.months_since_arrears = 0;
		AddEvent(settlement, CreditEventKind::ArrearsStarted, company, Lender::End, SumArrears(credit));
		return true;
	}
	if (!in_arrears && was_in_arrears) {
		record.arrears_months = 0;
		record.months_since_arrears = 0;
		AddEvent(settlement, CreditEventKind::ArrearsCured, company, Lender::End, 0);
		return true;
	}
	if (!new_month) return false;
	if (in_arrears) {
		/* Trivial arrears never turn into a default: a default must be material. */
		if (!material && record.arrears_months + 1 >= CREDIT_DEFAULT_GRACE_MONTHS) return false;
		if (record.arrears_months < UINT8_MAX) record.arrears_months++;
		if (record.arrears_months == CREDIT_DEFAULT_GRACE_MONTHS) {
			AddEvent(settlement, CreditEventKind::Default, company, Lender::End, SumArrears(credit));
			return true;
		}
		return false;
	}
	if (record.months_since_arrears < UINT8_MAX) record.months_since_arrears++;
	return false;
}

/**
 * Review the committed lines whose review is due: the line becomes what the bank offers now (its
 * share of the ceiling the other debt leaves), so a fallen grade, a shrunk business or a timid
 * market cut it. What is drawn above a cut line must be repaid within the bank's excess period.
 * @param company The company.
 * @param accounts Its figures.
 * @param context The climate.
 * @param settlement The settlement to add events to.
 */
void CreditMarket::ReviewLines(CompanyID company, const CompanyAccounts &accounts, const CreditContext &context, BankSettlement &settlement)
{
	CompanyCredit &credit = this->GetMutable(company);
	const CompanyBalanceSheet sheet = this->GetBalanceSheet(company, accounts);
	for (Lender lender = Lender::CrownSavings; lender != Lender::End; lender = static_cast<Lender>(to_underlying(lender) + 1)) {
		const LenderProfile &profile = GetLenderProfile(lender);
		BankFacility &facility = credit.facilities[to_underlying(lender)];
		if (profile.review_months == 0 || !IsLineOpen(facility)) continue;
		if (--facility.review_months > 0) continue;

		/* With the review due the line is closed for a moment: the limit is the bank's offer now. */
		const Money old_line = facility.line;
		facility.line = this->GetLimit(credit, lender, sheet, accounts, context).limit;
		if (facility.line <= 0 && facility.drawn <= 0) {
			facility.line = 0;
			AddEvent(settlement, CreditEventKind::LineCut, company, lender, 0);
			continue;
		}
		facility.review_months = profile.review_months;
		AddEvent(settlement, facility.line < old_line ? CreditEventKind::LineCut : CreditEventKind::LineReviewed, company, lender, facility.line);
		if (facility.drawn > facility.line) {
			const bool pending = facility.due > 0;
			facility.due = facility.drawn - facility.line;
			facility.due_months = pending ? std::min(facility.due_months, profile.excess_months) : profile.excess_months;
		} else if (!facility.called) {
			facility.due = 0;
			facility.due_months = 0;
		}
	}
}

/**
 * Review a company's rating, and with it the covenants of its banks.
 * @param company The company.
 * @param accounts Its figures.
 * @param context The climate.
 * @param kind Why it is reviewed.
 * @param settlement The settlement to add events to.
 */
void CreditMarket::Review(CompanyID company, const CompanyAccounts &accounts, const CreditContext &context, CreditReviewKind kind, BankSettlement &settlement)
{
	const CreditAssessmentInputs inputs = this->GetAssessmentInputs(company, accounts, context);
	const CreditAssessment assessment = AssessCredit(inputs);
	CreditRecord &record = this->GetMutable(company).record;

	CreditGrade grade = ReviewCreditGrade(kind == CreditReviewKind::Initial ? CreditGrade::End : record.grade, assessment.score, kind);
	/* The record decides the cap: arrears that began since its last update are not arrears yet (UpdateArrears() reviews again then). */
	grade = CapCreditGradeForArrears(grade, record.in_arrears, record.arrears_months);
	grade = CapCreditGradeForCourt(grade, record.grade_ceiling);
	record.score = static_cast<int16_t>(assessment.score);
	for (size_t i = 0; i < CREDIT_COMPONENT_COUNT; i++) {
		record.values[i] = assessment.components[i].value;
		record.points[i] = static_cast<int16_t>(assessment.components[i].points);
		record.measures[i] = assessment.components[i].measure;
	}
	record.reviewed = context.today;
	if (grade != record.grade) {
		if (kind != CreditReviewKind::Initial) settlement.events.push_back({CreditEventKind::RatingChanged, company, Lender::End, 0, record.grade, grade});
		record.grade = grade;
	}
	if (kind != CreditReviewKind::Initial) this->CheckCovenants(company, inputs.sheet, settlement);
}

/**
 * Let every bank with covenants check them; a breach calls the loan: the whole of it is due after the
 * bank's notice, and the bank lends no more until it is repaid.
 * @param company The company.
 * @param sheet Its balance sheet.
 * @param settlement The settlement to add events to.
 */
void CreditMarket::CheckCovenants(CompanyID company, const CompanyBalanceSheet &sheet, BankSettlement &settlement)
{
	CompanyCredit &credit = this->GetMutable(company);
	for (Lender lender = Lender::CrownSavings; lender != Lender::End; lender = static_cast<Lender>(to_underlying(lender) + 1)) {
		BankFacility &facility = credit.facilities[to_underlying(lender)];
		if (facility.drawn <= 0 || facility.called) continue;
		const LenderProfile &profile = GetLenderProfile(lender);
		if (!GetCovenantStatus(profile, lender, credit.record.grade, sheet).breached) continue;
		facility.called = true;
		facility.due = facility.drawn;
		facility.due_months = profile.call_notice_months;
		AddEvent(settlement, CreditEventKind::Call, company, lender, facility.drawn);
	}
}

/**
 * Set every facility's rate for the month that begins: the base rate, the bank's margin and the
 * spread of the company's current grade. Rates change only here, once a month.
 * @param company The company; nothing happens for an unregistered one.
 * @param context The climate.
 */
void CreditMarket::Reprice(CompanyID company, const CreditContext &context)
{
	if (!this->HasCompany(company)) return;
	CompanyCredit &credit = this->GetMutable(company);
	for (Lender lender = Lender::CrownSavings; lender != Lender::End; lender = static_cast<Lender>(to_underlying(lender) + 1)) {
		credit.facilities[to_underlying(lender)].rate = GetLenderRate(GetLenderProfile(lender), context.base_rate, credit.record.grade, context.interest_setting).total;
	}
}

/**
 * The monthly work for one company, on the first day of a month: charge the month's interest, collect
 * what is due, update the arrears (reviewing the rating when they begin, end or turn into a default),
 * set the new month's rates, and review the lines whose year is up. A company with other creditors
 * is served by the debt market instead, which runs ServiceMonth(), serves the bonds and the loans
 * from companies, and then CloseMonth().
 * @param company The company; nothing happens for an unregistered one.
 * @param accounts Its figures at the start of the work; the payments are taken off a copy.
 * @param context The climate (already the new month's) and the date.
 * @param days_in_month Days of the month that ended.
 * @param new_quarter Whether a quarter begins: the interest record starts a new quarter first, as upstream's accounts have.
 * @return The cash flows and the credit events.
 */
BankSettlement CreditMarket::RunMonth(CompanyID company, CompanyAccounts accounts, const CreditContext &context, uint days_in_month, bool new_quarter)
{
	BankSettlement settlement;
	this->ServiceMonth(company, accounts, days_in_month, new_quarter, settlement);
	this->CloseMonth(company, accounts, context, settlement);
	return settlement;
}

/**
 * The banks' part of a company's monthly debt service, first of all its creditors: charge the
 * month's interest and collect what is due, from the available cash.
 * @param company The company; nothing happens for an unregistered one.
 * @param accounts Its figures; the payments are taken off them, so later creditors see what is left.
 * @param days_in_month Days of the month that ended.
 * @param new_quarter Whether a quarter begins: the interest record starts a new quarter first, as upstream's accounts have.
 * @param settlement The settlement to add to.
 */
void CreditMarket::ServiceMonth(CompanyID company, CompanyAccounts &accounts, uint days_in_month, bool new_quarter, BankSettlement &settlement)
{
	if (!this->HasCompany(company)) return;
	CompanyCredit &credit = this->GetMutable(company);
	if (new_quarter) {
		std::copy_backward(credit.interest_paid.begin(), credit.interest_paid.end() - 1, credit.interest_paid.end());
		credit.interest_paid[0] = 0;
	}
	this->ChargeInterest(company, accounts, days_in_month, settlement);
	this->CollectDue(company, accounts, settlement);
}

/**
 * Close a company's month once every creditor was served: update the arrears with every creditor
 * (reviewing the rating when they begin, end or turn into a default), set the new month's rates and
 * review the lines whose year is up.
 * @param company The company; nothing happens for an unregistered one.
 * @param accounts Its figures after the month's payments, with its other debts as they are now.
 * @param context The climate (already the new month's) and the date.
 * @param settlement The settlement to add to.
 */
void CreditMarket::CloseMonth(CompanyID company, const CompanyAccounts &accounts, const CreditContext &context, BankSettlement &settlement)
{
	if (!this->HasCompany(company)) return;
	const CompanyCredit &credit = this->Get(company);
	const bool material = SumArrears(credit) + SumOtherArrears(accounts) + GetCrownOverdraftArrears(accounts) > GetMaterialArrearsThreshold(accounts);
	if (this->UpdateArrears(company, IsInArrearsWithAnyone(credit, accounts), true, material, context, settlement)) this->Review(company, accounts, context, CreditReviewKind::Event, settlement);
	this->Reprice(company, context);
	this->ReviewLines(company, accounts, context, settlement);
}

/**
 * The quarterly review of a company's rating (and the covenants it carries).
 * @param company The company; nothing happens for an unregistered one.
 * @param accounts Its figures.
 * @param context The climate.
 * @return The credit events.
 */
BankSettlement CreditMarket::RunQuarter(CompanyID company, const CompanyAccounts &accounts, const CreditContext &context)
{
	return this->Rate(company, accounts, context, CreditReviewKind::Quarterly);
}

/**
 * Rate a company.
 * @param company The company; nothing happens for an unregistered one.
 * @param accounts Its figures.
 * @param context The climate.
 * @param kind Why it is rated; CreditReviewKind::Initial for a company without a rating.
 * @return The credit events.
 */
BankSettlement CreditMarket::Rate(CompanyID company, const CompanyAccounts &accounts, const CreditContext &context, CreditReviewKind kind)
{
	BankSettlement settlement;
	if (this->HasCompany(company)) this->Review(company, accounts, context, kind, settlement);
	return settlement;
}

/**
 * Move a company's bank debts to the company that absorbs it in a merger: every facility with its
 * principal, arrears, line, deadlines and accrual, the interest record, and the arrears record. A
 * called loan stays called. Upstream's loan is moved by the caller with Company::current_loan.
 * @param from The absorbed company.
 * @param to The acquirer.
 */
void CreditMarket::TransferDebts(CompanyID from, CompanyID to)
{
	if (!this->HasCompany(from) || !this->HasCompany(to) || from == to) return;
	CompanyCredit &target = this->GetMutable(from);
	CompanyCredit &acquirer = this->GetMutable(to);
	const bool target_in_arrears = target.record.in_arrears;
	const bool acquirer_in_arrears = acquirer.record.in_arrears;

	for (size_t i = 0; i < LENDER_COUNT; i++) {
		BankFacility &mine = acquirer.facilities[i];
		const BankFacility &theirs = target.facilities[i];
		if (IsLineOpen(theirs)) mine.review_months = IsLineOpen(mine) ? std::min(mine.review_months, theirs.review_months) : theirs.review_months;
		if (theirs.due > 0 || theirs.called) mine.due_months = (mine.due > 0 || mine.called) ? std::min(mine.due_months, theirs.due_months) : theirs.due_months;
		mine.drawn += theirs.drawn;
		mine.arrears += theirs.arrears;
		mine.line += theirs.line;
		mine.due += theirs.due;
		mine.called = mine.called || theirs.called;
		mine.balance_days += theirs.balance_days;
	}
	acquirer.overdraft_balance_days += target.overdraft_balance_days;
	for (size_t quarter = 0; quarter < acquirer.interest_paid.size(); quarter++) acquirer.interest_paid[quarter] += target.interest_paid[quarter];

	CreditRecord &record = acquirer.record;
	if (target_in_arrears) {
		record.arrears_since = acquirer_in_arrears ? std::min(record.arrears_since, target.record.arrears_since) : target.record.arrears_since;
		record.arrears_months = acquirer_in_arrears ? std::max(record.arrears_months, target.record.arrears_months) : target.record.arrears_months;
	}
	record.months_since_arrears = std::min(record.months_since_arrears, target.record.months_since_arrears);
	record.in_arrears = acquirer_in_arrears || target_in_arrears;
	record.grade = CapCreditGradeForArrears(record.grade, record.in_arrears, record.arrears_months);

	target.facilities = {};
	target.overdraft_balance_days = 0;
}

/**
 * Write off a company's debts to the banks (it was sold in a bankruptcy sale or closed): the banks
 * lose them, as upstream's loan is lost with the company.
 * @param company The company.
 * @return An event per bank with the amount written off.
 */
BankSettlement CreditMarket::WriteOff(CompanyID company)
{
	BankSettlement settlement;
	if (!this->HasCompany(company)) return settlement;
	CompanyCredit &credit = this->GetMutable(company);
	for (Lender lender = Lender::CrownSavings; lender != Lender::End; lender = static_cast<Lender>(to_underlying(lender) + 1)) {
		BankFacility &facility = credit.facilities[to_underlying(lender)];
		if (facility.drawn > 0) AddEvent(settlement, CreditEventKind::DebtWrittenOff, company, lender, facility.drawn);
		facility = {};
	}
	return settlement;
}

/**
 * Drop a company.
 * @param company The company.
 */
void CreditMarket::RemoveCompany(CompanyID company)
{
	this->companies.Remove(company);
}

/**
 * End a company's facility at a bank because an insolvency court settled the bank's claim (a
 * restructuring, a sale or a liquidation paid, converted or wrote off what was owed): the principal,
 * the arrears, the line, any deadline or call and this month's accrual are gone. The Crown Savings
 * Bank's principal is upstream's loan, which the caller settles; its accrual and the overdraft's end here.
 * @param company The company; nothing happens for an unregistered one.
 * @param lender The bank.
 * @return What was owed to the bank (zero for the Crown Savings Bank, whose principal is upstream's).
 */
Money CreditMarket::EndFacility(CompanyID company, Lender lender)
{
	if (!this->HasCompany(company) || !IsValidLender(lender)) return 0;
	CompanyCredit &credit = this->GetMutable(company);
	BankFacility &facility = credit.facilities[to_underlying(lender)];
	const Money owed = facility.drawn;
	const BasisPoints rate = facility.rate;
	facility = {};
	facility.rate = rate;
	if (IsUpstreamLoan(lender)) credit.overdraft_balance_days = 0;
	return owed;
}

/**
 * Set the court order a company is under (insolvency_court.h): its restriction and the best grade it
 * may be rated while on probation. The rating is reviewed at once, so a lower ceiling takes effect now
 * and a lifted one lets the score speak again.
 * @param company The company; nothing happens for an unregistered one.
 * @param court The restriction.
 * @param ceiling The best grade allowed; CreditGrade::End for none.
 * @param accounts Its figures.
 * @param context The climate and the date.
 * @param settlement The settlement to add a rating change to.
 */
void CreditMarket::SetCourtOrder(CompanyID company, CourtRestriction court, CreditGrade ceiling, const CompanyAccounts &accounts, const CreditContext &context, BankSettlement &settlement)
{
	if (!this->HasCompany(company)) return;
	CreditRecord &record = this->GetMutable(company).record;
	if (record.court == court && record.grade_ceiling == ceiling) return;
	record.court = court;
	record.grade_ceiling = ceiling;
	this->Review(company, accounts, context, CreditReviewKind::Event, settlement);
}

/**
 * Restart a company's record of arrears after a restructuring settled every claim: the company is no
 * longer in arrears (whatever the record said), and its track record starts again from the settlement.
 * The rating is reviewed (with the court's ceiling).
 * @param company The company; nothing happens for an unregistered one.
 * @param accounts Its figures after the settlement.
 * @param context The climate and the date.
 * @param settlement The settlement to add events to.
 */
void CreditMarket::RestartRecord(CompanyID company, const CompanyAccounts &accounts, const CreditContext &context, BankSettlement &settlement)
{
	if (!this->HasCompany(company)) return;
	this->UpdateArrears(company, IsInArrearsWithAnyone(this->Get(company), accounts), false, true, context, settlement);
	CreditRecord &record = this->GetMutable(company).record;
	record.months_since_arrears = 0;
	if (!record.in_arrears) record.arrears_months = 0;
	this->Review(company, accounts, context, CreditReviewKind::Event, settlement);
}

/**
 * Check every invariant of the market: principals and arrears not negative, arrears within the
 * principal, upstream's loan kept upstream, lines, deadlines and calls only where a bank has them,
 * valid grades.
 * @return A description of the first broken invariant, or std::nullopt.
 */
std::optional<std::string> CreditMarket::FindInconsistency() const
{
	for (CompanyID company = CompanyID::Begin(); company < MAX_COMPANIES; ++company) {
		if (!this->HasCompany(company)) continue;
		const CompanyCredit &credit = this->Get(company);
		if (!IsValidCreditGrade(credit.record.grade)) return fmt::format("company {} has an invalid grade", company);
		if (to_underlying(credit.record.court) >= to_underlying(CourtRestriction::End)) return fmt::format("company {} has an invalid court order", company);
		if (credit.record.grade_ceiling != CreditGrade::End && !IsValidCreditGrade(credit.record.grade_ceiling)) return fmt::format("company {} has an invalid grade ceiling", company);
		for (Lender lender = Lender::CrownSavings; lender != Lender::End; lender = static_cast<Lender>(to_underlying(lender) + 1)) {
			const BankFacility &facility = credit.facilities[to_underlying(lender)];
			const LenderProfile &profile = GetLenderProfile(lender);
			if (facility.drawn < 0 || facility.arrears < 0 || facility.arrears > facility.drawn) return fmt::format("company {} at {}: principal {} with arrears {}", company, profile.name, facility.drawn, facility.arrears);
			if (facility.line < 0 || facility.due < 0) return fmt::format("company {} at {}: line {}, due {}", company, profile.name, facility.line, facility.due);
			if (IsUpstreamLoan(lender) && (facility.drawn != 0 || facility.line != 0 || facility.called)) return fmt::format("company {}: the Crown loan is kept by the market", company);
			if (profile.review_months == 0 && (facility.line != 0 || facility.review_months != 0)) return fmt::format("company {} at {}: a line at a bank without lines", company, profile.name);
			if (profile.call_notice_months == 0 && facility.called) return fmt::format("company {} at {}: a call by a bank that never calls", company, profile.name);
		}
	}
	return std::nullopt;
}
