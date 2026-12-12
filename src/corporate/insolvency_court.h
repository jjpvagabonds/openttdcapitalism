/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file insolvency_court.h The insolvency court as a self-contained domain model: the rungs of the
 * ladder after the arrears (GAME_PLAN.md §5.3).
 *
 * #InsolvencyCourt keeps every company's standing (#InsolvencyRecord) and acts on the other models —
 * the banks' credit market, the debt market and the stock exchange — which it is given (#InsolvencyModels):
 * - restructuring: proceedings open (on a filing or at a default; every lien is seized, dividends the
 *   founder banked in the last year are taken back up to the creditors' shortfall), and on the
 *   settlement day every claim is settled at once (PlanRestructuring(): cash, a term loan, new shares,
 *   a loss), followed by three years of probation;
 * - liquidation: the company is offered as a whole, then its assets are auctioned, then its estate is
 *   paid out in order of seniority (Dissolve()) and the shareholders get what is left; a sale of the
 *   whole company pays its price out the same way (SellCompany()).
 * It knows nothing of the game: what it reads comes through an #InsolvencyEnvironment, the climate and
 * the date in a #CreditContext. Every operation returns an #InsolvencySettlement that the caller applies:
 * the instruments' and banks' part, the exchange's part (whose shares and fortunes the model applied),
 * the court's own cash flows and the orders on upstream's loan.
 */

#ifndef INSOLVENCY_COURT_H
#define INSOLVENCY_COURT_H

#include "corporate_company_state.h"
#include "debt_market.h"
#include "insolvency_calc.h"
#include "stock_market.h"

/** What the court reads of the game besides what the debt market reads. */
class InsolvencyEnvironment : public DebtEnvironment {
public:
	/**
	 * Get a company's fundamentals, to value its equity as the stock exchange does.
	 * @param company The company.
	 * @return Its fundamentals now.
	 */
	virtual CompanyFundamentals GetFundamentals(CompanyID company) const = 0;

	/**
	 * Get the market's price/earnings multiple.
	 * @return The multiple.
	 */
	virtual BasisPoints GetMarketMultiple() const = 0;

	/**
	 * Check whether the stock exchange is open, so that shares can be issued.
	 * @return True when it is.
	 */
	virtual bool IsExchangeOpen() const = 0;

	/**
	 * Get upstream's maximum loan of a company as it is set for the company (Company::max_loan), which
	 * the court freezes and restores.
	 * @param company The company.
	 * @return The value, the default marker included.
	 */
	virtual Money GetOwnMaxLoan(CompanyID company) const = 0;
};

/** The models the court acts on. */
struct InsolvencyModels {
	CreditMarket &banks; ///< The banks: facilities, ratings, court orders.
	DebtMarket &debt; ///< Bonds, loans between companies, liens, auctions, restructured loans.
	StockMarket &stock; ///< Shares and fortunes.
};

/** One claim before the court. */
struct CourtClaim {
	DebtRef debt{}; ///< The debt.
	Creditor creditor{}; ///< Who is owed.
	DebtSeniority seniority = DebtSeniority::Senior; ///< Its rank.
	Money owed = 0; ///< What is owed (the Crown's claim includes the overdraft).
	Money collateral_value = 0; ///< What the assets still pledged for it are worth now.
};

/** A restructuring as the court would settle it if the company filed today (or, in proceedings, on the settlement day). */
struct RestructuringForecast {
	std::vector<CourtClaim> claims{}; ///< The claims settled, after the collateral (estimated at its reserve while still pledged).
	RestructuringPlan plan{}; ///< The settlement of these claims.
	Money clawback = 0; ///< What the court would take back from the founder's fortune at the opening.
	Money collateral_proceeds = 0; ///< What the collateral still pledged is expected to bring (its auctions' reserves).
	RestructuredLoanTerms terms{}; ///< The restructured loan's terms.
	RestructuringInputs inputs{}; ///< What the settlement was computed from; a filing is settled on its equity, capacity and rate.
};

/** The insolvency court. */
class InsolvencyCourt {
public:
	CompanyStateTable<InsolvencyRecord> records; ///< Every company. Change only through the operations below; the savegame code loads it directly.

	void Clear();
	void AddCompany(CompanyID company);
	bool HasCompany(CompanyID company) const;
	const InsolvencyRecord &Get(CompanyID company) const;
	void RemoveCompany(CompanyID company);

	/* Rules and forecasts. */
	bool MayRestructure(CompanyID company, const CreditContext &context) const;
	Money GetDueSoon(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context) const;
	bool IsInDistress(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context) const;
	InsolvencyRefusal CheckFiling(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context) const;
	std::vector<CourtClaim> GatherClaims(CompanyID company, Money crown_loan, Money overdraft, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context) const;
	RestructuringForecast Forecast(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context) const;
	Money GetEquity(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env) const;
	Money GetClawback(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env) const;
	Money GetSalePrice(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env) const;
	GoingConcernValue GetGoingConcernValue(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env) const;

	/* The ladder. */
	InsolvencySettlement OpenRestructuring(CompanyID company, bool voluntary, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context);
	InsolvencySettlement Settle(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context, const RestructuringForecast *filed = nullptr);
	InsolvencySettlement ReviewProbation(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context);
	InsolvencySettlement OpenLiquidation(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context);
	InsolvencySettlement StartAuctions(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context);
	InsolvencySettlement Dissolve(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context);
	InsolvencySettlement SellCompany(CompanyID company, CompanyID buyer, Money price, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context);

	/* Bookkeeping. */
	void BeginDissolution(CompanyID company);
	void RecordFounderDividend(CompanyID company, Money amount);
	void StartQuarter();
	std::optional<std::string> FindInconsistency() const;

private:
	InsolvencyRecord &GetMutable(CompanyID company);
	CompanyAccounts GetAccountsAfter(CompanyID company, const InsolvencyEnvironment &env, const InsolvencySettlement &settlement) const;
	RestructuringInputs MakeInputs(CompanyID company, const std::vector<CourtClaim> &claims, const CompanyAccounts &accounts, Money cash, Money extra_equity, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context) const;
	void FreezeCrownLoan(CompanyID company, Money limit, const InsolvencyEnvironment &env, InsolvencySettlement &settlement);
	void TakeClawback(CompanyID company, LedgerCategory category, const InsolvencyModels &models, const InsolvencyEnvironment &env, InsolvencySettlement &settlement);
	void FundOverdraft(CompanyID company, Money cash, LedgerCategory category, InsolvencySettlement &settlement);
	Money PayClaim(CompanyID company, const CourtClaim &claim, Money amount, LedgerCategory category, const InsolvencyModels &models, InsolvencySettlement &settlement);
	void EndClaims(CompanyID company, const std::vector<CourtClaim> &claims, Money crown_loan, const InsolvencyModels &models, InsolvencySettlement &settlement);
	void CloseAuctionsOf(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context, InsolvencySettlement &settlement);
	void SellHoldingsToPublic(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env, InsolvencySettlement &settlement);
	Money PayOut(CompanyID company, Money estate, Money overdraft, LedgerCategory category, InsolvencyEvent &event, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context, InsolvencySettlement &settlement);
};

void AppendDebtSettlement(DebtSettlement &settlement, const DebtSettlement &other);
void AppendStockSettlement(StockSettlement &settlement, const StockSettlement &other);

#endif /* INSOLVENCY_COURT_H */
