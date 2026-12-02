/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file ledger.cpp The corporate ledger: per-company state, lifecycle and the single gateway for fork money movements. */

#include "../stdafx.h"
#include "ledger_base.h"
#include "ledger_calc.h"
#include "ledger_func.h"

#include "../command_type.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../core/backup_type.hpp"
#include "../debug.h"

#include "../safeguards.h"

static_assert(LEDGER_YEARS == std::tuple_size_v<decltype(CompanyProperties::yearly_expenses)>, "the ledger keeps as many years as upstream's yearly expenses");

CompanyStateTable<LedgerBook> _corporate_ledgers;

/**
 * Book a cash flow of the corporate layer for a company. This is the single gateway for fork
 * money movements:
 * - the cash moves through upstream's normal money path as #EXPENSES_OTHER, so the money cheat,
 *   the bankruptcy check and the finance window ("Other") see it like any other cost;
 * - the amount is recorded under \a category in the current year of the company's ledger;
 * - for operating categories CompanyProperties::cur_economy income or expenses change as well, so
 *   the flow counts towards quarterly profit and the performance rating.
 *
 * This function does not check that the company can afford a payment: commands must do that
 * before calling it (e.g. with CheckCompanyHasMoney()); periodic payments may drive cash negative,
 * exactly as upstream's loan interest does.
 * @param company The company; must exist.
 * @param category The category of the flow; must be valid.
 * @param amount The flow; positive when the company receives money, negative when it pays.
 */
void BookCorporateCashFlow(CompanyID company, LedgerCategory category, Money amount)
{
	assert(IsValidLedgerCategory(category));
	assert(Company::IsValidID(company));
	if (amount == 0) return;
	Company *c = Company::Get(company);

	{
		AutoRestoreBackup cur_company(_current_company, company);
		SubtractMoneyFromCompany(CommandCost(EXPENSES_OTHER, -amount));
	}

	RecordLedgerFlow(_corporate_ledgers.Get(company), category, amount);

	const EarningsDelta delta = GetEarningsDelta(category, amount);
	c->cur_economy.income += delta.income;
	c->cur_economy.expenses += delta.expenses;

	Debug(corporate, 4, "Ledger: company {} {} {}", company, GetLedgerCategoryInfo(category).save_key, amount);
}

/**
 * Move money from one company to another, booking both sides in the ledger.
 * The total amount of money is conserved exactly (unless a balance saturates at the limits of #Money).
 * @param payer The company paying; must exist.
 * @param payer_category Ledger category of the payment for the payer.
 * @param payee The company receiving; must exist and differ from \a payer.
 * @param payee_category Ledger category of the payment for the payee.
 * @param amount The amount paid; must not be negative.
 */
void TransferCorporateCash(CompanyID payer, LedgerCategory payer_category, CompanyID payee, LedgerCategory payee_category, Money amount)
{
	assert(payer != payee);
	assert(amount >= 0);
	BookCorporateCashFlow(payer, payer_category, -amount);
	BookCorporateCashFlow(payee, payee_category, amount);
}

/**
 * Book interest a company pays on its bank debt (all lenders, the Crown loan and the overdraft
 * included). It goes through upstream's money path as #EXPENSES_LOAN_INTEREST, exactly as upstream
 * charged its loan interest: the finance window shows it in its "Loan Interest" row, and upstream
 * itself adds it to the quarter's expenses, so it lowers the quarterly profit exactly once. The
 * ledger records it under LedgerCategory::BankInterest. Like upstream's interest it is charged even
 * when the cash does not cover it; the banks decide beforehand what is paid and what goes into arrears.
 * @param company The company; must exist.
 * @param interest The interest paid; not negative.
 */
void BookCorporateLoanInterest(CompanyID company, Money interest)
{
	assert(Company::IsValidID(company));
	assert(interest >= 0);
	if (interest == 0) return;

	{
		AutoRestoreBackup cur_company(_current_company, company);
		SubtractMoneyFromCompany(CommandCost(EXPENSES_LOAN_INTEREST, interest));
	}
	RecordLedgerFlow(_corporate_ledgers.Get(company), LedgerCategory::BankInterest, -interest);

	Debug(corporate, 4, "Ledger: company {} {} {} (loan interest)", company, GetLedgerCategoryInfo(LedgerCategory::BankInterest).save_key, -interest);
}

/**
 * Get the corporate ledger of a company.
 * @param company The company; must exist.
 * @return The ledger.
 */
const LedgerBook &GetCompanyLedger(CompanyID company)
{
	return _corporate_ledgers.Get(company);
}

/** Drop all ledgers. */
static void ResetLedgers()
{
	_corporate_ledgers.ResetAll();
}

/**
 * Open an empty ledger for a new company.
 * @param company The new company.
 */
static void CreateLedger(CompanyID company)
{
	_corporate_ledgers.Create(company);
}

/**
 * Drop the ledger of a removed company.
 * @param company The company being removed.
 */
static void RemoveLedger(CompanyID company)
{
	_corporate_ledgers.Remove(company);
}

/**
 * Describe every company's ledger, one line per company and year with every category, for the
 * comparisons of the determinism and multiplayer checks.
 * @param lines The lines to append to.
 */
static void DumpLedgers(std::vector<std::string> &lines)
{
	for (const Company *c : Company::Iterate()) {
		if (!_corporate_ledgers.Has(c->index)) continue;
		const LedgerBook &book = _corporate_ledgers.Get(c->index);
		for (size_t year = 0; year < LEDGER_YEARS; year++) {
			const LedgerYearSummary summary = SummariseLedgerYear(book.years[year]);
			std::string amounts;
			for (Money amount : book.years[year].amounts) amounts += fmt::format(" {}", amount);
			lines.push_back(fmt::format("Ledger: company {} year -{}: operating income {}, operating expenses {}, capital {}; by category{}", c->index, year,
					summary.operating_income, summary.operating_expenses, summary.capital, amounts));
		}
	}
}

/**
 * Give every company an (empty) ledger that the savegame did not provide, and drop orphaned ones.
 * At debug level 2 the loaded ledgers are dumped, which makes save/load round trips checkable.
 */
static void AfterLoadLedgers()
{
	const auto result = _corporate_ledgers.Reconcile([](CompanyID company) { return Company::IsValidID(company); });
	if (result.created != 0) Debug(corporate, 1, "Ledger: opened empty ledgers for {} companies without corporate data", result.created);
	if (result.dropped != 0) Debug(corporate, 0, "Ledger: dropped {} ledgers of companies that do not exist", result.dropped);

	if (_debug_corporate_level < 2) return;
	std::vector<std::string> lines;
	DumpLedgers(lines);
	for (const std::string &line : lines) Debug(corporate, 2, "{}", line);
}

/** Start a new economy year in every ledger. */
static void ShiftLedgerYears()
{
	for (const Company *c : Company::Iterate()) {
		ShiftLedgerYear(_corporate_ledgers.Get(c->index));
	}
}

extern const CorporateSubsystem _ledger_subsystem{
	.name = "ledger",
	.reset = ResetLedgers,
	.company_created = CreateLedger,
	.company_removed = RemoveLedger,
	.after_load = AfterLoadLedgers,
	.economy_year = ShiftLedgerYears,
	.dump = DumpLedgers,
};
