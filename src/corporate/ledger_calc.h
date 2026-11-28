/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file ledger_calc.h Pure functions of the corporate ledger: classification and accumulation of cash flows. */

#ifndef LEDGER_CALC_H
#define LEDGER_CALC_H

#include "ledger_type.h"

/**
 * Check whether a value is a real ledger category.
 * @param category The value to check.
 * @return True when \a category is a category other than LedgerCategory::End.
 */
constexpr bool IsValidLedgerCategory(LedgerCategory category)
{
	return to_underlying(category) < LEDGER_CATEGORY_COUNT;
}

/**
 * Get the static description of a ledger category.
 * @param category The category; must be valid.
 * @return The description.
 */
constexpr const LedgerCategoryInfo &GetLedgerCategoryInfo(LedgerCategory category)
{
	assert(IsValidLedgerCategory(category));
	return _ledger_categories[to_underlying(category)];
}

/**
 * Check whether a ledger category counts towards earnings.
 * @param category The category; must be valid.
 * @return True for operating income and expense categories, false for capital categories.
 */
constexpr bool IsOperatingLedgerCategory(LedgerCategory category)
{
	return GetLedgerCategoryInfo(category).flow_class != LedgerFlowClass::Capital;
}

/**
 * Compute how a cash flow changes a company's quarterly income and expenses.
 * The routing is by category, as upstream routes by expense type: an operating income category
 * always changes the income and an operating expense category always changes the expenses, whatever
 * the sign of the amount (a refund of an expense reduces the expenses).
 * @param category The category of the flow; must be valid.
 * @param amount The flow; positive when the company receives money.
 * @return The change of CompanyEconomyEntry::income and CompanyEconomyEntry::expenses.
 */
constexpr EarningsDelta GetEarningsDelta(LedgerCategory category, Money amount)
{
	switch (GetLedgerCategoryInfo(category).flow_class) {
		case LedgerFlowClass::OperatingIncome: return {amount, 0};
		case LedgerFlowClass::OperatingExpense: return {0, amount};
		case LedgerFlowClass::Capital: return {0, 0};
	}
	NOT_REACHED();
}

void RecordLedgerFlow(LedgerBook &book, LedgerCategory category, Money amount);
void ShiftLedgerYear(LedgerBook &book);
LedgerYearSummary SummariseLedgerYear(const LedgerYear &year);

#endif /* LEDGER_CALC_H */
