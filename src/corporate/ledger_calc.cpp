/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file ledger_calc.cpp Pure functions of the corporate ledger: classification and accumulation of cash flows. */

#include "../stdafx.h"
#include "ledger_calc.h"

#include "../safeguards.h"

/**
 * Add a cash flow to the current year of a ledger.
 * Accumulation uses #Money, so it saturates instead of overflowing.
 * @param book The ledger.
 * @param category The category of the flow; must be valid.
 * @param amount The flow; positive when the company receives money.
 */
void RecordLedgerFlow(LedgerBook &book, LedgerCategory category, Money amount)
{
	assert(IsValidLedgerCategory(category));
	book.years[0].amounts[to_underlying(category)] += amount;
}

/**
 * Start a new economy year in a ledger: every year moves one place back, the oldest year is
 * dropped and the current year starts empty. Mirrors the yearly shift of yearly_expenses.
 * @param book The ledger.
 */
void ShiftLedgerYear(LedgerBook &book)
{
	std::rotate(book.years.rbegin(), book.years.rbegin() + 1, book.years.rend());
	book.years[0] = {};
}

/**
 * Sum the categories of one ledger year by their effect on earnings.
 * @param year The ledger year.
 * @return The totals per #LedgerFlowClass.
 */
LedgerYearSummary SummariseLedgerYear(const LedgerYear &year)
{
	LedgerYearSummary summary;
	for (const LedgerCategoryInfo &info : _ledger_categories) {
		const Money amount = year.amounts[to_underlying(info.category)];
		switch (info.flow_class) {
			case LedgerFlowClass::OperatingIncome: summary.operating_income += amount; break;
			case LedgerFlowClass::OperatingExpense: summary.operating_expenses += amount; break;
			case LedgerFlowClass::Capital: summary.capital += amount; break;
		}
	}
	return summary;
}
