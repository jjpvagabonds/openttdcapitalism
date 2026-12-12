/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file insolvency_base.h The insolvency court of the game and the shell around it. */

#ifndef INSOLVENCY_BASE_H
#define INSOLVENCY_BASE_H

#include "corporate_subsystem.h"
#include "debt_base.h"
#include "insolvency_court.h"
#include "insolvency_func.h"

/** The insolvency court of the game. */
extern InsolvencyCourt _insolvency_court;

/** Lifecycle and periodic callbacks of the insolvency court. */
extern const CorporateSubsystem _insolvency_subsystem;

/** The game as the insolvency court reads it: the debt market's view, plus valuations and upstream's loan limit. */
class GameInsolvencyEnvironment : public InsolvencyEnvironment {
public:
	/**
	 * Read the game.
	 * @param basis Whether to walk the vehicles now (game logic) or take their value at the last valuation (windows).
	 */
	explicit GameInsolvencyEnvironment(StockQueryBasis basis) : basis(basis), debt_env(basis) {}

	bool IsCompany(CompanyID company) const override { return this->debt_env.IsCompany(company); }
	bool IsListed(CompanyID company) const override { return this->debt_env.IsListed(company); }
	Money GetAvailableCash(CompanyID company) const override { return this->debt_env.GetAvailableCash(company); }
	CompanyAccounts GetAccounts(CompanyID company) const override { return this->debt_env.GetAccounts(company); }
	const PledgeAssets &GetAssets() const override { return this->debt_env.GetAssets(); }
	CourtRestriction GetCourt(CompanyID company) const override { return this->debt_env.GetCourt(company); }
	CompanyFundamentals GetFundamentals(CompanyID company) const override;
	BasisPoints GetMarketMultiple() const override;
	bool IsExchangeOpen() const override;
	Money GetOwnMaxLoan(CompanyID company) const override;

private:
	StockQueryBasis basis; ///< Whether to walk the vehicles.
	GameDebtEnvironment debt_env; ///< The debt market's view of the game.
};

InsolvencyModels GetInsolvencyModels();
void ApplyInsolvencySettlement(const InsolvencySettlement &settlement);
void ExecuteInsolvencyAction(CompanyID company, InsolvencyAction action, uint32_t subject, Money amount);
std::string_view GetInsolvencyEventName(InsolvencyEventKind kind);

void RegisterInsolvencyConsoleCommands();

/* The newspaper (insolvency_news.cpp): local display, nothing of it is saved. */
void AnnounceInsolvencyEvent(const InsolvencyEvent &event);
void AdviseInsolvencyDeadline(CompanyID company);
void AdviseInsolvencyDistress(CompanyID company);
void AdviseRestructuredHolidayEnd(CompanyID company);
void ResetInsolvencyNews();

#endif /* INSOLVENCY_BASE_H */
