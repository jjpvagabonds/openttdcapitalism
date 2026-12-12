/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file debt_base.h State of the debt instruments and the shell around the debt market.
 *
 * Only the debt instruments' own files (shell, commands, queries, console, newspaper, savegame) use
 * this header; other systems use debt_func.h. The shell gathers what the model reads of the game
 * through a #GameDebtEnvironment and applies the model's settlements: cash flows through the ledger,
 * the banks' part through the banks' shell, asset transfers through the stock exchange, the events in
 * the log and the newspaper (debt_news.cpp).
 */

#ifndef DEBT_BASE_H
#define DEBT_BASE_H

#include "bank_base.h"
#include "debt_func.h"
#include "debt_market.h"

/** The debt instruments of the game. */
extern DebtMarket _debt_market;

/** Lifecycle and periodic callbacks of the debt instruments. */
extern const CorporateSubsystem _debt_subsystem;

/** The game as the debt market reads it: companies, their figures (from a given debt market and credit market) and the assets. */
class GameDebtEnvironment : public DebtEnvironment {
public:
	/**
	 * Read the game for the debt market of the game.
	 * @param basis Whether to walk the vehicles now (commands, game logic) or take their value at the last valuation (windows).
	 */
	explicit GameDebtEnvironment(StockQueryBasis basis) : GameDebtEnvironment(basis, _debt_market, _credit_market) {}

	/**
	 * Read the game for copies of the markets (a preview).
	 * @param basis Whether to walk the vehicles now or take their value at the last valuation.
	 * @param debt The debt market whose instruments the figures include.
	 * @param banks The credit market that values the loans to companies.
	 */
	GameDebtEnvironment(StockQueryBasis basis, const DebtMarket &debt, const CreditMarket &banks) : basis(basis), debt(debt), banks(banks) {}

	bool IsCompany(CompanyID company) const override;
	bool IsListed(CompanyID company) const override;
	Money GetAvailableCash(CompanyID company) const override;
	CompanyAccounts GetAccounts(CompanyID company) const override;
	const PledgeAssets &GetAssets() const override;
	CourtRestriction GetCourt(CompanyID company) const override;

private:
	StockQueryBasis basis; ///< Whether to walk the vehicles.
	const DebtMarket &debt; ///< The debt market whose instruments the figures include.
	const CreditMarket &banks; ///< The credit market.
};

const PledgeAssets &GetPledgeAssets();
DebtRefusal CheckDebtActor(CompanyID company);
void ApplyDebtSettlement(const DebtSettlement &settlement);
void ExecuteBondAction(CompanyID company, BondAction action, uint32_t subject, Money amount);
void ExecuteCompanyLoanAction(CompanyID company, CompanyLoanAction action, CompanyID counterparty, uint32_t subject, const CompanyLoanTerms &terms);
void ExecuteCollateralAction(CompanyID company, CollateralAction action, uint32_t subject, Lender lender, const AssetRef &asset, Money amount);
std::string_view GetDebtEventName(DebtEventKind kind);

void RegisterDebtConsoleCommands();

/* The newspaper (debt_news.cpp): local display, nothing of it is saved. */
void AnnounceDebtEvent(const DebtEvent &event);
void AdviseDebtMaturities(CompanyID company);
void RemindLoanOffersLapsing();

#endif /* DEBT_BASE_H */
