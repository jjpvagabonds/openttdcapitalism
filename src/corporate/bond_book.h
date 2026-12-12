/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file bond_book.h Every bond outstanding, as a self-contained model.
 *
 * The book knows nothing of the game: the issuer's rating, debt and asset value, the date and the
 * calendar come in with the request (the debt market gathers them). Issue and redemption are
 * quote/execute pairs; the monthly service pays coupons and principal from the available cash and
 * turns what the cash does not cover into overdue amounts, which the credit market's one record of
 * arrears sees through the issuer's balance sheet.
 */

#ifndef BOND_BOOK_H
#define BOND_BOOK_H

#include "bond_calc.h"

/** The bonds of every company. */
class BondBook {
public:
	std::vector<Bond> bonds; ///< Every bond outstanding, in the order of their numbers. Change only through the operations below; the savegame code loads it directly.
	uint32_t next_id = DEBT_FIRST_ID; ///< Number of the next bond.

	void Clear();
	const Bond *Find(uint32_t id) const;
	size_t CountOf(CompanyID issuer) const;
	Money GetDebt(CompanyID issuer) const;
	Money GetArrears(CompanyID issuer) const;
	void AddPositions(CompanyID issuer, std::vector<DebtPosition> &positions) const;

	BondQuote QuoteIssue(const BondIssueRequest &request) const;
	uint32_t ExecuteIssue(const BondIssueRequest &request, DebtSettlement &settlement);
	BondQuote QuoteRedemption(const BondRedeemRequest &request) const;
	Money ExecuteRedemption(const BondRedeemRequest &request, DebtSettlement &settlement);

	Money ServiceMonth(CompanyID issuer, CompanyAccounts &accounts, const CreditContext &context, DebtSettlement &settlement);
	void TransferIssuer(CompanyID from, CompanyID to);
	void WriteOff(CompanyID issuer, DebtSettlement &settlement);
	Money Recover(uint32_t id, Money amount, DebtSettlement &settlement);
	Money Remove(uint32_t id);

	std::optional<std::string> FindInconsistency() const;

private:
	Bond *FindMutable(uint32_t id);
	Money ServeBond(Bond &bond, CompanyAccounts &accounts, const CreditContext &context, DebtSettlement &settlement);
};

#endif /* BOND_BOOK_H */
