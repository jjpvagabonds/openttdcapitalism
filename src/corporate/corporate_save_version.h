/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_save_version.h Savegame version of the fork's own chunks.
 *
 * Upstream's SaveLoadVersion is never bumped by the fork. Fork chunks are table chunks, so fields
 * can be added without a version bump; bump the corporate save version only when the meaning of
 * stored data changes and a migration in an after_load callback is needed.
 */

#ifndef CORPORATE_SAVE_VERSION_H
#define CORPORATE_SAVE_VERSION_H

/** Versions of the corporate savegame data, stored in the CPHD chunk. */
enum CorporateSaveVersion : uint16_t {
	CSV_NONE = 0, ///< No corporate data: a stock OpenTTD savegame, or the game was not loaded from a savegame.
	CSV_FOUNDATION, ///< 1  M0: header and ledger chunks.
	CSV_CLIMATE, ///< 2  M1: economic climate chunk (CPCL); older savegames derive the climate from upstream's recession state.
	CSV_STOCK_EXCHANGE, ///< 3  M1: stock exchange chunks (CPSM, CPSF); in older savegames every company starts unlisted with founder shares only.
	CSV_FINANCE_DIRECTOR, ///< 4  M1: finance director chunk (CPFD); trading volume counted per month instead of per day. Older savegames derive each company's personality from its saved president name.
	CSV_MARKET_SENTIMENT, ///< 5  M1-F: market sentiment, retained earnings, dividend record by payout ratio, price impact per trader, directors' holding periods. Older savegames estimate the retained earnings and start the sentiment neutral.
	CSV_BANKING, ///< 6  M2-A: banking chunk (CPBK: facilities, ratings, arrears, interest record) and the climate's credit appetite. Older savegames keep their loan as the Crown loan, have no other facilities, are rated from the game state, and start the appetite at the target of the current phase.
	CSV_DEBT_INSTRUMENTS, ///< 7  M2-B1: bonds, loans between companies, their offers, liens and auctions (CPDM, CPBO, CPCO, CPLO, CPLI, CPAU); the record of arrears covers every creditor (CPBK field in_arrears). Older savegames have none of the instruments and take the record's arrears from the banks.
	CSV_INSOLVENCY, ///< 8  M2-B2: the insolvency court (CPIN), restructured loans (CPRL, CPDM field next_restructured), court orders on the credit record (CPBK fields court, grade_ceiling), loans held by the public (CPCO lender invalid). Older savegames have no company in proceedings and none restructured.
	CSV_TENDER_OFFERS, ///< 9  M2-C1: tender offers (CPTB, CPTO, CPTC) and the market's reaction to them (CPSM fields bid_price, bid_weight). Older savegames have no offers.

	CSV_END, ///< Highest possible corporate save version + 1.
	CSV_CURRENT = CSV_END - 1, ///< The version written by this build.
};

/** Corporate save version of the savegame being loaded or last loaded; #CSV_NONE for new games and stock savegames. */
extern CorporateSaveVersion _corporate_sl_version;

/**
 * Check whether the corporate data of the savegame being loaded is older than a given version.
 * Only meaningful while loading and in after_load callbacks.
 * @param version The version to compare with.
 * @return True when the loaded corporate data predates \a version (always true for stock savegames).
 */
inline bool IsCorporateSaveVersionBefore(CorporateSaveVersion version)
{
	return _corporate_sl_version < version;
}

#endif /* CORPORATE_SAVE_VERSION_H */
