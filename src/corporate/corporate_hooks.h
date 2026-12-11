/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_hooks.h The only functions of the corporate layer that upstream code calls.
 *
 * Every call site is a single line tagged with a "MAGNATE:" comment; `git grep "MAGNATE:"` lists
 * them all. The periodic entry points are not called from upstream code: they are economy timers
 * in corporate_hooks.cpp with their own timer priority (see TimerGame::Priority::CORPORATE).
 */

#ifndef CORPORATE_HOOKS_H
#define CORPORATE_HOOKS_H

#include "../company_type.h"
#include "../economy_type.h"
#include "../strings_type.h"

struct SettingsContainer;

/** A new game is being set up or a savegame is about to be loaded: drop all fork state. Called from InitializeGame(). */
void CorporateOnInitializeGame();

/**
 * A new world has been generated: draw the random initial fork state. Called from _GenerateWorld()
 * once the map, companies' setup, engines and disasters are initialised; not called for savegames.
 */
void CorporateOnNewGame();

/**
 * Check whether the corporate layer decides when recessions happen. Called from
 * HandleEconomyFluctuations(), which then neither triggers nor ends recessions and posts no news.
 * @return True while the business cycle of the economic climate is simulated.
 */
bool CorporateOwnsEconomyFluctuations();

/**
 * A company has been founded. Called from DoStartupNewCompany() once the company is fully set up.
 * @param company The new company.
 */
void CorporateOnCompanyCreated(CompanyID company);

/**
 * A company is about to be merged into another one. Called from DoAcquireCompany() before any
 * upstream state is transferred; CorporateOnCompanyRemoved() follows for the absorbed company.
 * @param absorbed The company that disappears.
 * @param acquirer The company that takes it over.
 */
void CorporateOnCompanyMerged(CompanyID absorbed, CompanyID acquirer);

/**
 * A company is being deleted, for whatever reason. Called from the Company destructor, which is the
 * single point every removal path (bankruptcy, manual or automatic removal, merger, scenario editor
 * reset) goes through; it is not called while the whole pool is cleaned.
 * @param company The company being deleted.
 */
void CorporateOnCompanyRemoved(CompanyID company);

/**
 * A company is about to be deleted without a buyer. Called from ChangeOwnershipOfCompanyItems() when
 * the new owner is INVALID_OWNER (upstream's CCA_DELETE: bankruptcy, removal by hand or for inactivity;
 * the scenario editor's reset), before anything is removed and while the company's cash is still real:
 * the insolvency court winds up its estate (its creditors in order of seniority, then its shareholders).
 * @param company The company.
 */
void CorporateOnCompanyDissolving(CompanyID company);

/**
 * Check whether the corporate layer replaces upstream's bankruptcy. Called from CompanyCheckBankrupt(),
 * which then does nothing: no countdown, no "company in trouble" news, no sale and no deletion. The
 * insolvency ladder (arrears, restructuring, liquidation) takes its place and reuses upstream's sale of
 * a bankrupt company and its deletion for a liquidation.
 * @return True while banking is on.
 */
bool CorporateOwnsBankruptcy();

/**
 * Check whether a company may buy another one outside the stock exchange (upstream's CmdBuyCompany()).
 * @param buyer The buying company.
 * @return INVALID_STRING_ID when it may, otherwise the error: a company in arrears, in insolvency
 *         proceedings or on probation buys no company.
 */
StringID CorporateGetCompanyPurchaseRefusal(CompanyID buyer);

/**
 * Check whether a company may give money to another one (upstream's CmdGiveMoney()).
 * @param company The giving company.
 * @param amount What it would give.
 * @return INVALID_STRING_ID when it may, otherwise the error: only cash beyond every debt (not only
 *         upstream's loan) and the escrow of its tender offers may be given; a company in arrears or
 *         under an insolvency court order gives nothing away, its creditors come first.
 */
StringID CorporateGetGiveMoneyRefusal(CompanyID company, Money amount);

/**
 * Get the cash a company holds but may not spend: the escrow of its open tender offers (tender_func.h).
 * Called from upstream's GetAvailableMoney() and CheckCompanyHasMoney(), so nothing (building, vehicles,
 * the corporate layer's own actions, scripts) spends money that pays for an announced offer.
 * @param company The company.
 * @return The reserved cash; zero while the corporate layer is off.
 */
Money CorporateGetReservedMoney(CompanyID company);

/** All chunks of a savegame have been loaded. Called from AfterLoadGame() before scripts start and before a first company may be created. */
void CorporateOnAfterLoad();

/**
 * Get the value of a company's financial assets: the shares it holds in other companies at market
 * prices, and its loans to other companies at what they are worth. Called from
 * CalculateCompanyValue(), so upstream's company value (and with it the bankruptcy sale price) counts
 * them as assets. Prices and ratings are stored state, so cross-holdings do not recurse.
 * @param company The company.
 * @return The value; zero when the company holds no shares and lent nothing.
 */
Money CorporateGetFinancialAssetsValue(CompanyID company);

/**
 * Get every debt of a company besides upstream's loan (Company::current_loan, the Crown Savings
 * Bank's loan): the other banks', its bonds and its loans from other companies. Called from
 * CalculateCompanyValue(), CalculateHostileTakeoverValue() and UpdateCompanyRatingAndValue(), so
 * upstream's company value, takeover price and performance rating see the company's total debt.
 * @param company The company.
 * @return The debt; zero while banking is off.
 */
Money CorporateGetDebtBesidesLoan(CompanyID company);

/**
 * Check whether the corporate banks charge the interest of upstream's loan (and of an overdraft).
 * Called from CompaniesPayInterest(), which then charges none: the Crown Savings Bank charges it at
 * its variable rate, through upstream's "Loan Interest" expenses.
 * @return True while banking is on.
 */
bool CorporateOwnsLoanInterest();

/**
 * Get the text of the interest rate line of upstream's finance window while the banks charge the
 * loan's interest: the Crown Savings Bank's rate this month, which varies.
 * @param company The company the window shows.
 * @return The text.
 */
std::string CorporateGetLoanInterestRateText(CompanyID company);

/**
 * Check whether a company has a balance sheet to show: the corporate layer is on. Called from
 * upstream's finance window, which enables its "Balance sheet" button then.
 * @return True while the corporate layer is on.
 */
bool CorporateHasBalanceSheet();

/**
 * Open a company's balance sheet (corporate/balance_sheet_gui.cpp). Called from upstream's finance window.
 * @param company The company.
 */
void CorporateShowBalanceSheet(CompanyID company);

/**
 * Upstream's loan (the Crown Savings Bank's loan) of a company changed through upstream's loan
 * commands: a draw is borrowing, reviewed as a draw at the other banks is (the finance window, the
 * banking window's Crown order and scripts all post upstream's command), and the banking windows show
 * it. Called from the execution of CmdIncreaseLoan() and CmdDecreaseLoan().
 * @param company The company.
 * @param change The change of the loan: positive for a draw, negative for a repayment.
 */
void CorporateOnLoanChanged(CompanyID company, Money change);

/**
 * Check whether upstream's hostile takeover (buying an AI company outright) is blocked. Called from
 * CmdBuyCompany(); bankruptcy sales stay possible.
 * @return True while the stock exchange is open: control is then bought through shares.
 */
bool CorporateBlocksHostileTakeover();

/** Register the developer console commands of the corporate layer. Called from IConsoleStdLibRegister(). */
void CorporateRegisterConsoleCommands();

/**
 * The game loop has done its work and restored the current company it started with. Called from
 * StateGameLoop() just before it checks that the current company is the local company: after a
 * takeover of the local player's company inside the game loop, the local company changed (the
 * player became a spectator), so the current company is set to it again. With desync debugging on,
 * the digest of the corporate state of each new day is written to the desync log here.
 */
void CorporateOnStateGameLoopEnd();

/**
 * Check whether a loaded single-player game keeps the local player a spectator: their company was
 * taken over on the stock exchange before the game was saved. Called from AfterLoadGame(), which
 * then founds no company for the player, and from OnStartGame(), which then makes the player a
 * spectator instead of giving them the first playable company.
 * @return True for a single-player savegame of a retired founder.
 */
bool CorporateKeepsLocalPlayerSpectator();

/**
 * Add the "Corporate economy" page to the settings tree. Called from GetSettingsTree().
 * @param main The top level of the settings tree.
 */
void AddCorporateSettingsPage(SettingsContainer &main);

#endif /* CORPORATE_HOOKS_H */
