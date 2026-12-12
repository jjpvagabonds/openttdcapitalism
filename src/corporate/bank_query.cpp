/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file bank_query.cpp Queries of the banks for the GUI, the finance director and other systems (see bank_func.h). */

#include "../stdafx.h"
#include "bank_base.h"
#include "debt_func.h"

#include "../company_base.h"
#include "../company_func.h"
#include "../debug.h"
#include "../settings_type.h"
#include "../strings_func.h"
#include "../timer/timer_game_economy.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Get a company's total debt: upstream's loan (the Crown Savings Bank's), every other bank's, its
 * bonds and its loans from other companies. Every consumer of "the loan" (upstream's company value,
 * the stock exchange's book value, the finance directors' spare cash, the rating) reads this.
 * @param company The company.
 * @return The debt; zero for a company that does not exist.
 */
Money GetCompanyTotalDebt(CompanyID company)
{
	if (!Company::IsValidID(company)) return 0;
	return Company::Get(company)->current_loan + GetCompanyDebtBesidesLoan(company);
}

/**
 * Get what a company owes the banks other than the Crown Savings Bank, whose loan is upstream's
 * Company::current_loan.
 * @param company The company.
 * @return The debt; zero without banking.
 */
Money GetCompanyBankDebt(CompanyID company)
{
	return _credit_market.GetBankDebt(company);
}

/**
 * Get every debt of a company besides upstream's loan: the other banks', its bonds and its loans from
 * other companies. Upstream's company value, hostile takeover price and performance rating subtract
 * it besides their own loan.
 * @param company The company.
 * @return The debt; zero without banking.
 */
Money GetCompanyDebtBesidesLoan(CompanyID company)
{
	return _credit_market.GetBankDebt(company) + GetCompanyInstrumentDebt(company);
}

/**
 * Get the part of a company's overdraft the Crown Savings Bank's headroom does not cover, which is
 * overdue to the Crown (GetCrownOverdraftArrears()).
 * @param company The company.
 * @return The overdraft in arrears; zero without banking or for a company that does not exist.
 */
Money GetCompanyOverdraftArrears(CompanyID company)
{
	if (CheckBankActor(company) != BankRefusal::None) return 0;
	const Company *c = Company::Get(company);
	CompanyAccounts accounts;
	accounts.cash = c->money;
	accounts.available_cash = GetAvailableMoney(company);
	accounts.crown_loan = c->current_loan;
	accounts.crown_limit = c->GetMaxLoan();
	return GetCrownOverdraftArrears(accounts);
}

/**
 * Get what a company owes that is overdue, to any creditor: the banks (the Crown for an overdraft
 * beyond its headroom included), the bondholders, lending companies and the term loan of a restructuring.
 * @param company The company.
 * @return Its arrears; zero without banking.
 */
Money GetCompanyArrears(CompanyID company)
{
	return _credit_market.GetArrears(company) + GetCompanyInstrumentArrears(company) + GetCompanyOverdraftArrears(company);
}

/**
 * Check whether a company is in arrears with any creditor (a bank, its bondholders, a company): it
 * pays no dividends and borrows nothing but the Crown loan.
 * @param company The company.
 * @return True when anything is overdue.
 */
bool IsCompanyInArrears(CompanyID company)
{
	return GetCompanyArrears(company) > 0;
}

/**
 * Get the interest a company's debt costs a month at its current balances and this month's rates,
 * the overdraft included. Without banking: upstream's flat rate on its loan and overdraft.
 * @param company The company.
 * @return The interest; zero for a company that does not exist.
 */
Money GetCompanyMonthlyInterest(CompanyID company)
{
	if (!Company::IsValidID(company)) return 0;
	const Company *c = Company::Get(company);
	if (CheckBankActor(company) != BankRefusal::None) {
		const BasisPoints rate{_settings_game.difficulty.initial_interest * BASIS_POINTS_PER_PERCENT};
		return GetMonthlyInterest(c->current_loan + std::max<Money>(-GetAvailableMoney(company), 0), rate);
	}
	return _credit_market.GetMonthlyInterest(company, GatherCompanyAccounts(company, StockQueryBasis::LastValuation));
}

/**
 * Get the rate a bank charges a company this month; cheap, for windows that repaint often.
 * @param company The company.
 * @param lender The bank.
 * @return The rate per year; zero when the company does not deal with the banks.
 */
BasisPoints GetBankRateCharged(CompanyID company, Lender lender)
{
	if (CheckBankActor(company) != BankRefusal::None || !IsValidLender(lender)) return BASIS_POINTS_NONE;
	return _credit_market.Get(company).facilities[to_underlying(lender)].rate;
}

/**
 * Move a company's debts to the company that absorbs it in a merger (the stock exchange's merger,
 * which moves upstream's loan itself): every bank facility, and with them its bonds, its loans made
 * and taken, its liens and its place in auctions (TransferDebtInstruments()).
 * @param from The absorbed company.
 * @param to The acquirer.
 */
void TransferCompanyDebts(CompanyID from, CompanyID to)
{
	const Money debt = _credit_market.GetBankDebt(from);
	_credit_market.TransferDebts(from, to);
	if (debt > 0) Debug(corporate, 1, "Bank: company {} takes over the bank debt of company {}: {}", to, from, debt);
	TransferDebtInstruments(from, to);
}

/**
 * Get the first day of the month a number of months ahead: the banks' monthly work happens then.
 * @param months Months ahead; the next month is 1.
 * @return The date.
 */
TimerGameEconomy::Date GetBankMonthStart(uint months)
{
	const TimerGameEconomy::YearMonthDay today = TimerGameEconomy::ConvertDateToYMD(TimerGameEconomy::date);
	const uint month = today.month + months;
	return TimerGameEconomy::ConvertYMDToDate(today.year + static_cast<int32_t>(month / 12), static_cast<TimerGameEconomy::Month>(month % 12), 1);
}

/**
 * Describe a company's facility at a bank: whether it may draw and why not, the limit and how it
 * comes about, the rate and its parts, covenants and headroom, schedule (with dates) and arrears.
 * @param company The company.
 * @param lender The bank.
 * @param basis Whether to walk the vehicles now or take their value at the last valuation.
 * @return The terms; only BankFacilityTerms::draw_refusal is filled in when the company may not deal with the banks.
 */
BankFacilityTerms GetBankFacilityTerms(CompanyID company, Lender lender, StockQueryBasis basis)
{
	BankFacilityTerms terms;
	terms.lender = lender;
	terms.draw_refusal = CheckBankActor(company);
	if (terms.draw_refusal != BankRefusal::None) return terms;
	if (!IsValidLender(lender)) {
		terms.draw_refusal = BankRefusal::InvalidLender;
		return terms;
	}
	terms = _credit_market.GetFacilityTerms(company, lender, GatherCompanyAccounts(company, basis), GetCreditContext());
	if (terms.review_months > 0) terms.review_date = GetBankMonthStart(terms.review_months);
	if (terms.due > 0 || terms.called) terms.due_date = GetBankMonthStart(std::max<uint8_t>(terms.due_months, 1));
	return terms;
}

/**
 * Check the most basic conditions of a bank action: banking on, the company, the bank and the action.
 * @param company The company.
 * @param lender The bank.
 * @param action The action.
 * @return BankRefusal::None, or why the action is refused before it is priced.
 */
static BankRefusal CheckBankAction(CompanyID company, Lender lender, BankAction action)
{
	const BankRefusal actor = CheckBankActor(company);
	if (actor != BankRefusal::None) return actor;
	if (!IsValidLender(lender)) return BankRefusal::InvalidLender;
	if (action != BankAction::Draw && action != BankAction::Repay) return BankRefusal::InvalidAction;
	return BankRefusal::None;
}

/**
 * Quote a draw or a repayment exactly as #CMD_BANK_FACILITY would execute it now.
 * @param company The company.
 * @param lender The bank.
 * @param action Draw or repay.
 * @param amount The principal.
 * @param basis Whether to walk the vehicles now (commands, game logic) or take their value at the last valuation (windows).
 * @return The quote.
 */
BankQuote QuoteBankAction(CompanyID company, Lender lender, BankAction action, Money amount, StockQueryBasis basis)
{
	const BankRefusal refusal = CheckBankAction(company, lender, action);
	if (refusal != BankRefusal::None) return BankQuote::Refused(refusal);
	return _credit_market.Quote(MakeBankRequest(company, lender, action, amount, basis));
}

/**
 * Preview a draw or a repayment: its quote and what it would leave behind (principal, total debt,
 * monthly interest, the grade of the review it triggers, a call it would provoke).
 * @param company The company.
 * @param lender The bank.
 * @param action Draw or repay.
 * @param amount The principal.
 * @param basis Whether to walk the vehicles now or take their value at the last valuation.
 * @return The preview.
 */
BankPreview PreviewBankAction(CompanyID company, Lender lender, BankAction action, Money amount, StockQueryBasis basis)
{
	const BankRefusal refusal = CheckBankAction(company, lender, action);
	if (refusal != BankRefusal::None) {
		BankPreview preview;
		preview.quote = BankQuote::Refused(refusal);
		return preview;
	}
	return _credit_market.Preview(MakeBankRequest(company, lender, action, amount, basis));
}

/**
 * Get the amounts a bank action accepts now: from one step (LOAN_INTERVAL at the Crown Savings Bank,
 * otherwise one pound) to the most the bank lends or the company can repay, in whole steps.
 * @param company The company.
 * @param lender The bank.
 * @param action Draw or repay.
 * @param basis Whether to walk the vehicles now or take their value at the last valuation.
 * @return The range; empty, with the reason, when no amount is accepted.
 */
BankRange GetBankActionRange(CompanyID company, Lender lender, BankAction action, StockQueryBasis basis)
{
	BankRange range;
	range.refusal = CheckBankAction(company, lender, action);
	if (range.refusal != BankRefusal::None) return range;

	BankRequest request = MakeBankRequest(company, lender, action, 0, basis);
	const BankFacilityTerms terms = _credit_market.GetFacilityTerms(company, lender, request.accounts, request.context);
	const int64_t step = GetLenderProfile(lender).basis == LenderLimitBasis::UpstreamMaxLoan ? LOAN_INTERVAL : 1;
	const Money most = action == BankAction::Draw ? terms.available : std::min(terms.drawn, std::max<Money>(request.accounts.available_cash, 0));
	auto refusal_of = [&](int64_t steps) {
		request.amount = Money{steps * step};
		return _credit_market.Quote(request).refusal;
	};

	/* The accepted amounts are a prefix of the steps: the smallest one says why there is none. */
	int64_t lo = 1;
	int64_t hi = static_cast<int64_t>(most) / step;
	range.refusal = refusal_of(lo);
	if (range.refusal != BankRefusal::None) return range;
	if (hi < lo) {
		range.refusal = BankRefusal::AboveLimit;
		return range;
	}
	if (refusal_of(hi) != BankRefusal::None) {
		while (hi - lo > 1) {
			const int64_t mid = lo + (hi - lo) / 2;
			if (refusal_of(mid) == BankRefusal::None) {
				lo = mid;
			} else {
				hi = mid;
			}
		}
		hi = lo;
	}
	range.min = Money{step};
	range.max = Money{hi * step};
	return range;
}

/**
 * Get the name of a bank for a window or the newspaper.
 * @param lender The bank.
 * @return The name.
 */
StringID GetLenderNameString(Lender lender)
{
	switch (lender) {
		case Lender::CrownSavings: return STR_BANK_NAME_CROWN_SAVINGS;
		case Lender::UnionCommercial: return STR_BANK_NAME_UNION_COMMERCIAL;
		case Lender::MeridianCapital: return STR_BANK_NAME_MERIDIAN_CAPITAL;
		default: return STR_CORPORATE_NOT_APPLICABLE;
	}
}

/**
 * Get a bank's character in a sentence, with its own rules filled in: whom it lends to and how much,
 * what it charges, what it watches and what it does when a company falls short.
 * @param lender The bank.
 * @return The sentence.
 */
std::string GetLenderCharacter(Lender lender)
{
	if (!IsValidLender(lender)) return {};
	const LenderProfile &profile = GetLenderProfile(lender);
	const std::string lowest{GetCreditGradeName(GetLenderMinimumGrade(lender))};
	switch (lender) {
		case Lender::CrownSavings: return GetString(STR_BANK_CHARACTER_CROWN);
		case Lender::UnionCommercial:
			return GetString(STR_BANK_CHARACTER_UNION, profile.advance.base() / BASIS_POINTS_PER_PERCENT, lowest, profile.review_months, profile.excess_months);
		default:
			return GetString(STR_BANK_CHARACTER_MERIDIAN, profile.advance.base() / BASIS_POINTS_PER_PERCENT, lowest, std::string{GetCreditGradeName(profile.covenant_min_grade)},
					profile.covenant_max_leverage / BASIS_POINTS_PER_PERCENT, profile.call_notice_months);
	}
}

/**
 * Get what the banks would still lend a company now, all of them together: the Crown Savings Bank's
 * headroom and the most the other banks lend (they share one ceiling on the total debt, so their
 * figures do not add up). The liquidity of the rating counts it.
 * @param company The company.
 * @param basis Whether to walk the vehicles now or take their value at the last valuation.
 * @return The amount; zero while banking is off.
 */
Money GetCompanyBorrowingCapacity(CompanyID company, StockQueryBasis basis)
{
	if (CheckBankActor(company) != BankRefusal::None) return 0;
	return _credit_market.GetAssessmentInputs(company, GatherCompanyAccounts(company, basis), GetCreditContext()).borrowing_capacity;
}

/**
 * Get the name of a bank for the log and the console.
 * @param lender The bank.
 * @return The name.
 */
std::string_view GetLenderName(Lender lender)
{
	return IsValidLender(lender) ? GetLenderProfile(lender).name : "invalid bank";
}

/**
 * Get the error message of a refused bank action, for #CMD_BANK_FACILITY.
 * @param refusal The refusal.
 * @return The message.
 */
StringID GetBankRefusalMessage(BankRefusal refusal)
{
	switch (refusal) {
		case BankRefusal::BankingDisabled: return STR_ERROR_BANK_DISABLED;
		case BankRefusal::InvalidCompany: return STR_ERROR_BANK_INVALID_COMPANY;
		case BankRefusal::InvalidLender: return STR_ERROR_BANK_INVALID_LENDER;
		case BankRefusal::InvalidAmount: return STR_ERROR_BANK_INVALID_AMOUNT;
		case BankRefusal::LoanStep: return STR_ERROR_BANK_LOAN_STEP;
		case BankRefusal::MaximumLoan: return STR_ERROR_MAXIMUM_PERMITTED_LOAN;
		case BankRefusal::GradeTooLow: return STR_ERROR_BANK_GRADE_TOO_LOW;
		case BankRefusal::InArrears: return STR_ERROR_BANK_IN_ARREARS;
		case BankRefusal::LoanCalled: return STR_ERROR_BANK_LOAN_CALLED;
		case BankRefusal::NoAssetValue: return STR_ERROR_BANK_NO_ASSET_VALUE;
		case BankRefusal::AboveLimit: return STR_ERROR_BANK_ABOVE_LIMIT;
		case BankRefusal::BreachesCovenant: return STR_ERROR_BANK_BREACHES_COVENANT;
		case BankRefusal::NothingToRepay: return STR_ERROR_BANK_NOTHING_TO_REPAY;
		case BankRefusal::RepayTooMuch: return STR_ERROR_BANK_REPAY_TOO_MUCH;
		case BankRefusal::NotEnoughCash: return STR_ERROR_CURRENCY_REQUIRED;
		case BankRefusal::TooMuchCash: return STR_ERROR_BANK_TOO_MUCH_CASH;
		case BankRefusal::CourtOrder: return STR_ERROR_INSOLVENCY_COURT_ORDER;
		default: return STR_ERROR_BANK_INVALID_ACTION;
	}
}

/**
 * Get the lowest grade a bank lends to.
 * @param lender The bank.
 * @return The worst grade with a positive grade factor.
 */
CreditGrade GetLenderMinimumGrade(Lender lender)
{
	const LenderProfile &profile = GetLenderProfile(lender);
	CreditGrade lowest = CreditGrade::AAA;
	for (size_t i = 0; i < CREDIT_GRADE_COUNT; i++) {
		if (profile.grade_factor[i] > 0) lowest = static_cast<CreditGrade>(i);
	}
	return lowest;
}

/**
 * Get a refusal as a sentence for a window or tooltip, with the bank's own rules filled in.
 * @param refusal The refusal; not BankRefusal::None.
 * @param lender The bank concerned.
 * @return The sentence.
 */
std::string GetBankRefusalReason(BankRefusal refusal, Lender lender)
{
	const StringID bank = GetLenderNameString(lender);
	switch (refusal) {
		case BankRefusal::BankingDisabled: return GetString(STR_BANK_REFUSAL_DISABLED);
		case BankRefusal::InvalidCompany: return GetString(STR_BANK_REFUSAL_INVALID_COMPANY);
		case BankRefusal::InvalidLender: return GetString(STR_BANK_REFUSAL_INVALID_LENDER);
		case BankRefusal::InvalidAmount: return GetString(STR_BANK_REFUSAL_INVALID_AMOUNT);
		case BankRefusal::LoanStep: return GetString(STR_BANK_REFUSAL_LOAN_STEP, bank, LOAN_INTERVAL);
		case BankRefusal::MaximumLoan: return GetString(STR_BANK_REFUSAL_MAXIMUM_LOAN, bank);
		case BankRefusal::GradeTooLow: return GetString(STR_BANK_REFUSAL_GRADE_TOO_LOW, bank, std::string{GetCreditGradeName(GetLenderMinimumGrade(lender))});
		case BankRefusal::InArrears: return GetString(STR_BANK_REFUSAL_IN_ARREARS, bank);
		case BankRefusal::LoanCalled: return GetString(STR_BANK_REFUSAL_LOAN_CALLED, bank);
		case BankRefusal::NoAssetValue: return GetString(STR_BANK_REFUSAL_NO_ASSET_VALUE, bank);
		case BankRefusal::AboveLimit: return GetString(STR_BANK_REFUSAL_ABOVE_LIMIT, bank);
		case BankRefusal::BreachesCovenant: {
			const CreditGrade minimum = IsValidLender(lender) ? GetLenderProfile(lender).covenant_min_grade : CreditGrade::End;
			return GetString(STR_BANK_REFUSAL_BREACHES_COVENANT, std::string{GetCreditGradeName(minimum)}, bank);
		}
		case BankRefusal::NothingToRepay: return GetString(STR_BANK_REFUSAL_NOTHING_TO_REPAY, bank);
		case BankRefusal::RepayTooMuch: return GetString(STR_BANK_REFUSAL_REPAY_TOO_MUCH, bank);
		case BankRefusal::NotEnoughCash: return GetString(STR_BANK_REFUSAL_NOT_ENOUGH_CASH);
		case BankRefusal::TooMuchCash: return GetString(STR_BANK_REFUSAL_TOO_MUCH_CASH);
		case BankRefusal::CourtOrder: return GetString(STR_INSOLVENCY_REFUSAL_COURT_ORDER_BANK);
		default: return GetString(STR_BANK_REFUSAL_INVALID_ACTION);
	}
}

/**
 * Get the name of a refusal, for debug output and the console.
 * @param refusal The refusal.
 * @return Its name.
 */
std::string_view GetBankRefusalName(BankRefusal refusal)
{
	static constexpr std::array<std::string_view, to_underlying(BankRefusal::End)> NAMES{
		"allowed", "banking disabled", "invalid company", "invalid bank", "invalid action", "invalid amount", "loan step", "maximum loan",
		"grade too low", "in arrears", "loan called", "no asset value", "above limit", "breaches covenant", "nothing to repay", "repay too much",
		"not enough cash", "too much cash", "court order",
	};
	return to_underlying(refusal) < NAMES.size() ? NAMES[to_underlying(refusal)] : "invalid";
}
