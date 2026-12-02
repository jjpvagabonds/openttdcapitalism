/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file finance_director_shell.h The shell of the finance directors, shared by its files: the markets as
 * the game answers them, the snapshot gathered from the systems' queries, and the execution of actions.
 * Only the shell includes it.
 */

#ifndef FINANCE_DIRECTOR_SHELL_H
#define FINANCE_DIRECTOR_SHELL_H

#include "../command_type.h"
#include "finance_director_type.h"
#include "stock_func.h"

struct Company;

/**
 * The markets as a director of the game asks them: the systems' own quotes and previews for the director's
 * company, in the tick of the review (stock_func.h, bank_func.h, debt_func.h, tender_func.h).
 */
class GameDirectorMarkets : public DirectorMarkets {
public:
	explicit GameDirectorMarkets(CompanyID company);

	StockQuote QuoteTrade(StockTradeAction action, CompanyID issuer, ShareCount shares) const override;
	StockOrderPreview PreviewCapital(StockCapitalAction action, int64_t amount) const override;
	BankPreview PreviewBank(Lender lender, BankAction action, Money amount) const override;
	BondPreview PreviewBondIssue(uint8_t years, Money face) const override;
	CompanyLoanQuote QuoteLoan(CompanyLoanAction action, CompanyID counterparty, uint32_t subject, const CompanyLoanTerms &terms) const override;
	CollateralPreview PreviewPledge(Lender lender, CompanyID issuer, ShareCount shares) const override;
	TenderPreview PreviewTender(const TenderRequest &request) const override;

	/**
	 * Get the quotes of the company's capital actions.
	 * @return The quotes.
	 */
	const StockCapitalQuotes &GetCapitalQuotes() const { return this->capital; }

private:
	CompanyID company; ///< The director's company.
	StockCapitalQuotes capital; ///< The exchange's quotes of its capital actions.
};

DirectorOwnCompany GatherDirectorOwnCompany(const Company *c, const StockCapitalQuotes &capital);
DirectorCredit GatherDirectorCredit(const Company *c);
DirectorSnapshot BuildDirectorSnapshot(const Company *c, const DirectorState &state, const GameDirectorMarkets &markets);

std::string GetDirectorActionRefusal(CompanyID company, const DirectorAction &action);
CommandCost ExecuteDirectorAction(CompanyID company, const DirectorAction &action);

#endif /* FINANCE_DIRECTOR_SHELL_H */
