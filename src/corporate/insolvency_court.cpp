/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file insolvency_court.cpp The insolvency court as a self-contained domain model. */

#include "../stdafx.h"
#include "insolvency_court.h"
#include "auction_calc.h"
#include "bank_calc.h"
#include "credit_calc.h"
#include "stock_calc.h"

#include "../safeguards.h"

/** The Crown Savings Bank as a creditor. */
static constexpr Creditor CROWN_CREDITOR{CreditorKind::Bank, Lender::CrownSavings, CompanyID::Invalid()};

/**
 * Check whether a claim is the Crown Savings Bank's: upstream's loan and the overdraft, which the court
 * settles itself (the principal is upstream's Company::current_loan).
 * @param debt The debt.
 * @return True for the Crown's claim.
 */
static bool IsCrownClaim(const DebtRef &debt)
{
	return debt.kind == DebtKind::BankLoan && debt.lender == Lender::CrownSavings;
}

/**
 * Count the months from the month of one date to the month of another.
 * @param from The earlier date.
 * @param to The later date.
 * @return The months; zero when \a to is not later.
 */
static uint MonthsBetween(TimerGameEconomy::Date from, TimerGameEconomy::Date to)
{
	if (to <= from) return 0;
	const TimerGameEconomy::YearMonthDay a = TimerGameEconomy::ConvertDateToYMD(from);
	const TimerGameEconomy::YearMonthDay b = TimerGameEconomy::ConvertDateToYMD(to);
	return static_cast<uint>(std::max<int32_t>((b.year.base() - a.year.base()) * 12 + b.month - a.month, 0));
}

/**
 * Add one debt settlement to another.
 * @param settlement The settlement to add to.
 * @param other The settlement to add.
 */
void AppendDebtSettlement(DebtSettlement &settlement, const DebtSettlement &other)
{
	settlement.bank.flows.insert(settlement.bank.flows.end(), other.bank.flows.begin(), other.bank.flows.end());
	settlement.bank.events.insert(settlement.bank.events.end(), other.bank.events.begin(), other.bank.events.end());
	settlement.flows.insert(settlement.flows.end(), other.flows.begin(), other.flows.end());
	settlement.transfers.insert(settlement.transfers.end(), other.transfers.begin(), other.transfers.end());
	settlement.events.insert(settlement.events.end(), other.events.begin(), other.events.end());
}

/**
 * Add one stock settlement to another.
 * @param settlement The settlement to add to.
 * @param other The settlement to add.
 */
void AppendStockSettlement(StockSettlement &settlement, const StockSettlement &other)
{
	settlement.flows.insert(settlement.flows.end(), other.flows.begin(), other.flows.end());
	settlement.stake_changes.insert(settlement.stake_changes.end(), other.stake_changes.begin(), other.stake_changes.end());
}

/**
 * Add a cash flow of the court to a settlement; nothing for zero.
 * @param settlement The settlement.
 * @param party Who receives or pays.
 * @param company The company, for a company or a buyer.
 * @param category The ledger category, for a company.
 * @param amount Positive when the party receives money.
 */
static void AddCourtFlow(InsolvencySettlement &settlement, InsolvencyParty party, CompanyID company, LedgerCategory category, Money amount)
{
	if (amount == 0) return;
	settlement.flows.push_back({party, company, category, amount});
}

/** Drop every record. */
void InsolvencyCourt::Clear()
{
	this->records.ResetAll();
}

/**
 * Register a newly founded company: no proceedings, never restructured.
 * @param company The company; it must not be registered yet.
 */
void InsolvencyCourt::AddCompany(CompanyID company)
{
	this->records.Create(company);
}

/**
 * Check whether a company is registered.
 * @param company The company.
 * @return True when the court knows it.
 */
bool InsolvencyCourt::HasCompany(CompanyID company) const
{
	return this->records.Has(company);
}

/**
 * Get a registered company's record.
 * @param company The company; must be registered.
 * @return Its record.
 */
const InsolvencyRecord &InsolvencyCourt::Get(CompanyID company) const
{
	return this->records.Get(company);
}

/**
 * Get a registered company's record for changing it.
 * @param company The company; must be registered.
 * @return Its record.
 */
InsolvencyRecord &InsolvencyCourt::GetMutable(CompanyID company)
{
	return this->records.Get(company);
}

/**
 * Drop a company's record.
 * @param company The company.
 */
void InsolvencyCourt::RemoveCompany(CompanyID company)
{
	this->records.Remove(company);
}

/* Rules and forecasts. */

/**
 * Check whether a company may be restructured now: once per decade.
 * @param company The company.
 * @param context The date and the calendar.
 * @return True when its last settlement was long enough ago, or never.
 */
bool InsolvencyCourt::MayRestructure(CompanyID company, const CreditContext &context) const
{
	if (!this->HasCompany(company)) return false;
	assert(context.month_start != nullptr);
	return MayRestructureAgain(this->Get(company).restructured, context.today, context.month_start);
}

/**
 * Get a company's equity at the stock exchange's valuation, signed: negative when it owes more than it is worth.
 * @param company The company.
 * @param models The models.
 * @param env The game.
 * @return The equity; zero for a company the exchange does not know.
 */
Money InsolvencyCourt::GetEquity(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env) const
{
	if (!models.stock.HasCompany(company)) return 0;
	return models.stock.GetSignedFairEquity(company, env.GetFundamentals(company), env.GetMarketMultiple());
}

/**
 * Get what falls due from a company within #INSOLVENCY_DISTRESS_HORIZON_MONTHS: everything overdue,
 * every principal maturing, the next payment of every other claim, and the overdraft in arrears.
 * @param company The company.
 * @param models The models.
 * @param env The game.
 * @param context The date and the calendar.
 * @return The amount.
 */
Money InsolvencyCourt::GetDueSoon(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context) const
{
	const CompanyAccounts accounts = env.GetAccounts(company);
	assert(context.month_start != nullptr);
	const TimerGameEconomy::Date horizon = context.month_start(context.today, INSOLVENCY_DISTRESS_HORIZON_MONTHS);
	Money due = GetCrownOverdraftArrears(accounts);
	for (const DebtClaim &claim : models.debt.GetClaims(company, accounts.crown_loan, models.banks, env.GetAssets(), context)) {
		due += claim.overdue;
		if (claim.maturity != TimerGameEconomy::Date{} && claim.maturity <= horizon) {
			due += claim.principal - claim.overdue;
		} else if (claim.next_payment_amount > 0 && claim.next_payment <= horizon) {
			due += claim.next_payment_amount;
		}
	}
	return due;
}

/**
 * List every claim on a company before the court, with the Crown's overdraft added to its claim.
 * @param company The company.
 * @param crown_loan Upstream's loan.
 * @param overdraft The overdraft (negative cash, as a positive amount): the Crown funded it, so it is part of the Crown's claim.
 * @param models The models.
 * @param env The game.
 * @param context The date and the calendar.
 * @return The claims, in the order of collection.
 */
std::vector<CourtClaim> InsolvencyCourt::GatherClaims(CompanyID company, Money crown_loan, Money overdraft, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context) const
{
	std::vector<CourtClaim> claims;
	for (const DebtClaim &claim : models.debt.GetClaims(company, crown_loan, models.banks, env.GetAssets(), context)) {
		claims.push_back({claim.debt, claim.creditor, claim.seniority, claim.principal, claim.collateral_value});
	}
	if (overdraft > 0) {
		auto crown = std::ranges::find_if(claims, [](const CourtClaim &claim) { return IsCrownClaim(claim.debt); });
		if (crown != claims.end()) {
			crown->owed += overdraft;
		} else {
			claims.insert(claims.begin(), {{DebtKind::BankLoan, company, Lender::CrownSavings, 0}, CROWN_CREDITOR, DebtSeniority::Senior, overdraft, 0});
		}
	}
	return claims;
}

/**
 * Check whether a company may file for restructuring now: no proceedings and no probation, not
 * restructured within a decade, owing something, and in distress (in arrears, or what falls due soon
 * exceeds its cash and the Crown's headroom). Only the company itself files (the command checks that).
 * @param company The company.
 * @param models The models.
 * @param env The game.
 * @param context The date and the calendar.
 * @return InsolvencyRefusal::None, or why not.
 */
InsolvencyRefusal InsolvencyCourt::CheckFiling(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context) const
{
	if (!env.IsCompany(company) || !this->HasCompany(company) || !models.banks.HasCompany(company)) return InsolvencyRefusal::InvalidCompany;
	const InsolvencyRecord &record = this->Get(company);
	if (record.stage == InsolvencyStage::Restructuring || record.stage == InsolvencyStage::Liquidation) return InsolvencyRefusal::InProceedings;
	if (record.stage == InsolvencyStage::Probation) return InsolvencyRefusal::OnProbation;
	if (!this->MayRestructure(company, context)) return InsolvencyRefusal::RestructuredRecently;

	const CompanyAccounts accounts = env.GetAccounts(company);
	Money owed = 0;
	for (const CourtClaim &claim : this->GatherClaims(company, accounts.crown_loan, std::max<Money>(-accounts.cash, 0), models, env, context)) owed += claim.owed;
	if (owed <= 0) return InsolvencyRefusal::NothingToRestructure;
	if (!this->IsInDistress(company, models, env, context)) return InsolvencyRefusal::NotInDistress;
	return InsolvencyRefusal::None;
}

/**
 * Check whether a company is in distress: in arrears, or owing more within the distress horizon than
 * its cash and what the Crown Savings Bank still lends it (IsCompanyInDistress()).
 * @param company The company; must be known to the court and the banks.
 * @param models The models.
 * @param env The game.
 * @param context The climate and the date.
 * @return True in distress.
 */
bool InsolvencyCourt::IsInDistress(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context) const
{
	const CompanyAccounts accounts = env.GetAccounts(company);
	const bool in_arrears = models.banks.Get(company).record.in_arrears || models.debt.IsInArrears(company, models.banks) || GetCrownOverdraftArrears(accounts) > 0;
	const Money headroom = std::max<Money>(accounts.crown_limit - accounts.crown_loan, 0);
	return IsCompanyInDistress(in_arrears, this->GetDueSoon(company, models, env, context), accounts.available_cash, headroom);
}

/**
 * Get what the court would take back from a company's founder when proceedings open.
 * @param company The company.
 * @param models The models.
 * @param env The game.
 * @return The claw-back (GetDividendClawback()).
 */
Money InsolvencyCourt::GetClawback(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env) const
{
	if (!this->HasCompany(company) || !models.stock.HasCompany(company)) return 0;
	Money recent = 0;
	for (const Money &amount : this->Get(company).founder_dividends) recent += amount;
	return GetDividendClawback(models.stock.Get(company).fortune, recent, this->GetEquity(company, models, env));
}

/**
 * Get the price of a company offered as a whole (GetGoingConcernPrice()): its vehicles, its shareholdings
 * at the market, its loans to others at what they are worth, and its earnings value, less the discount
 * of a forced sale. Its cash and its debts stay with the estate.
 * @param company The company.
 * @param models The models.
 * @param env The game.
 * @return The price.
 */
Money InsolvencyCourt::GetSalePrice(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env) const
{
	return GetGoingConcernPrice(this->GetGoingConcernValue(company, models, env).GetTotal());
}

/**
 * Get what a company's business is worth as a whole, part by part (GetSalePrice() takes the discount of a
 * forced sale off it): its vehicles, its loans to others, its shareholdings at the market and the value of
 * its earnings.
 * @param company The company.
 * @param models The models.
 * @param env The game.
 * @return The parts.
 */
GoingConcernValue InsolvencyCourt::GetGoingConcernValue(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env) const
{
	GoingConcernValue value;
	const CompanyAccounts accounts = env.GetAccounts(company);
	value.vehicles = accounts.vehicles;
	value.receivables = accounts.receivables;
	if (models.stock.HasCompany(company)) {
		value.holdings = models.stock.GetHoldingsMarketValue(company);
		const Valuation valuation = models.stock.Value(company, env.GetFundamentals(company), env.GetMarketMultiple());
		value.annual_earnings = std::max<Money>(valuation.annual_earnings, 0);
		value.earnings_value = GetEarningsValue(value.annual_earnings, valuation.multiple);
	}
	return value;
}

/**
 * Forecast the restructuring of a company: the claims as the court would settle them, the settlement,
 * the claw-back and the restructured loan's terms. Collateral still pledged is expected to sell at its
 * auction's reserve (a contested auction may bring more). In proceedings it is the settlement as it
 * would be made if the settlement day were today.
 * @param company The company; must be registered.
 * @param models The models.
 * @param env The game.
 * @param context The climate, the date and the calendar.
 * @return The forecast.
 */
RestructuringForecast InsolvencyCourt::Forecast(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context) const
{
	RestructuringForecast forecast;
	const CompanyAccounts accounts = env.GetAccounts(company);
	if (this->Get(company).stage == InsolvencyStage::None) forecast.clawback = this->GetClawback(company, models, env);
	/* The claw-back is taken into the company's cash when the proceedings open: it reduces an overdraft. */
	const Money cash_now = accounts.cash + forecast.clawback;
	Money cash = std::max<Money>(cash_now, 0);
	Money equity_change = forecast.clawback;

	/* Collateral is sold as the settlement sells it: a lending company that keeps collateral takes shares
	 * worth what is owed, everything else goes to the market at its auction's reserve. The book value
	 * counted the shares at their fair value. */
	forecast.claims = this->GatherClaims(company, accounts.crown_loan, std::max<Money>(-cash_now, 0), models, env, context);
	const PledgeableAssetClass *shares = env.GetAssets().Get(AssetKind::Shares);
	for (CourtClaim &claim : forecast.claims) {
		if (claim.collateral_value <= 0 || shares == nullptr) continue;
		const CompanyLoan *loan = claim.debt.kind == DebtKind::CompanyLoan ? models.debt.loans.Find(claim.debt.id) : nullptr;
		for (uint32_t id : models.debt.liens.OnDebt(claim.debt)) {
			const Lien &lien = *models.debt.liens.Find(id);
			if (lien.asset.kind != AssetKind::Shares || !models.stock.HasCompany(lien.asset.issuer)) continue;
			const SharePrice fair = models.stock.Get(lien.asset.issuer).valuation.fair_value;
			if (loan != nullptr && loan->keep_collateral && shares->MayHold(loan->lender, lien.asset)) {
				AssetRef kept = lien.asset;
				kept.quantity = std::min(lien.asset.quantity, shares->GetQuantityWorth(lien.asset, claim.owed));
				const Money recovered = std::min(claim.owed, shares->GetValue(kept));
				claim.owed -= recovered;
				equity_change += recovered - GetSharesValue(ShareCount{kept.quantity}, fair, Rounding::Down);
				continue;
			}
			const Money proceeds = GetAuctionOutcome(CompanyID::Invalid(), GetAuctionReserve(shares->GetValue(lien.asset))).net;
			const Money recovered = std::min(claim.owed, proceeds);
			claim.owed -= recovered;
			cash += proceeds - recovered;
			forecast.collateral_proceeds += proceeds;
			equity_change += proceeds - GetSharesValue(ShareCount{lien.asset.quantity}, fair, Rounding::Down);
		}
	}
	forecast.inputs = this->MakeInputs(company, forecast.claims, accounts, cash, equity_change, models, env, context);
	forecast.plan = PlanRestructuring(forecast.inputs);
	forecast.terms = {forecast.inputs.term_rate, INSOLVENCY_PAYMENT_HOLIDAY_MONTHS, forecast.plan.installments};
	return forecast;
}

/**
 * Gather what the settlement of a company's claims needs.
 * @param company The company.
 * @param claims The claims to settle.
 * @param accounts Its figures (running costs, earnings).
 * @param cash The cash it has for the sweep (an overdraft funded: none).
 * @param extra_equity What adds to its equity besides the game's figures (a claw-back, the sale of collateral).
 * @param models The models.
 * @param env The game.
 * @param context The base rate.
 * @return The inputs of PlanRestructuring().
 */
RestructuringInputs InsolvencyCourt::MakeInputs(CompanyID company, const std::vector<CourtClaim> &claims, const CompanyAccounts &accounts, Money cash, Money extra_equity, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context) const
{
	RestructuringInputs inputs;
	for (const CourtClaim &claim : claims) inputs.claims.push_back({claim.seniority, claim.owed});
	inputs.cash = std::max<Money>(cash, 0);
	inputs.cash_reserve = GetCashReserve(accounts.quarterly_costs);
	inputs.equity = this->GetEquity(company, models, env) + extra_equity;
	const CreditEarnings earnings = GetCreditEarnings(models.banks.GetBalanceSheet(company, accounts));
	inputs.annual_capacity = ApplyBasisPoints(std::max<Money>(earnings.ebit, 0), INSOLVENCY_SERVICE_SHARE, Rounding::Down);
	inputs.term_rate = BasisPoints{context.base_rate.base() + INSOLVENCY_TERM_LOAN_MARGIN.base()};
	if (models.stock.HasCompany(company)) {
		const StockIssuer &issuer = models.stock.Get(company);
		inputs.total_shares = issuer.total_shares;
		inputs.founder_shares = issuer.founder_shares;
		inputs.listed = issuer.listed;
		/* The company as it will be (PlanRestructuring() prices the new shares on it): the claims' interest
		 * ends and the probation's first grade replaces the grade of the default. */
		CompanyFundamentals fundamentals = env.GetFundamentals(company);
		const Valuation before = models.stock.Value(company, fundamentals, env.GetMarketMultiple());
		fundamentals.credit_adjustment = GetCreditValuationAdjustment(INSOLVENCY_PROBATION_CEILINGS[0]);
		inputs.annual_earnings = before.annual_earnings;
		inputs.annual_interest = std::max<Money>(earnings.interest_paid, 0);
		inputs.multiple_before = before.multiple;
		inputs.multiple_after = models.stock.Value(company, fundamentals, env.GetMarketMultiple()).multiple;
	}
	inputs.exchange_open = env.IsExchangeOpen() && models.stock.HasCompany(company);
	return inputs;
}

/* Helpers of the operations. */

/**
 * Get a company's figures as they will be once a settlement is applied: the game's figures (the
 * models, already changed, are part of them) with the settlement's payments of the company and the
 * orders on upstream's loan.
 * @param company The company.
 * @param env The game.
 * @param settlement The settlement, not yet applied to the game.
 * @return The figures afterwards.
 */
CompanyAccounts InsolvencyCourt::GetAccountsAfter(CompanyID company, const InsolvencyEnvironment &env, const InsolvencySettlement &settlement) const
{
	CompanyAccounts accounts = env.GetAccounts(company);
	for (const DebtCashFlow &flow : settlement.debt.flows) {
		if (flow.party == DebtParty::Company && flow.company == company) ApplyCashToCompanyAccounts(accounts, flow.amount);
	}
	for (const BankCashFlow &flow : settlement.debt.bank.flows) {
		if (flow.company == company) ApplyCashToCompanyAccounts(accounts, flow.amount);
	}
	for (const StockCashFlow &flow : settlement.stock.flows) {
		if (flow.party == StockParty::Company && flow.company == company) ApplyCashToCompanyAccounts(accounts, flow.amount);
	}
	for (const InsolvencyCashFlow &flow : settlement.flows) {
		if (flow.party == InsolvencyParty::Company && flow.company == company) ApplyCashToCompanyAccounts(accounts, flow.amount);
	}
	for (const CrownLoanOrder &order : settlement.crown) {
		if (order.company != company) continue;
		accounts.crown_loan -= order.cancelled;
		if (order.max_loan.has_value()) accounts.crown_limit = *order.max_loan;
	}
	return accounts;
}

/**
 * Freeze or set upstream's maximum loan of a company: the first time the court does, it remembers the
 * value to restore when the court order ends.
 * @param company The company.
 * @param limit The maximum loan to set.
 * @param env The game.
 * @param settlement The settlement to add the order to.
 */
void InsolvencyCourt::FreezeCrownLoan(CompanyID company, Money limit, const InsolvencyEnvironment &env, InsolvencySettlement &settlement)
{
	InsolvencyRecord &record = this->GetMutable(company);
	if (!record.max_loan_frozen) {
		record.max_loan_before = env.GetOwnMaxLoan(company);
		record.max_loan_frozen = true;
	}
	settlement.crown.push_back({company, 0, std::max<Money>(limit, 0)});
}

/**
 * Take back the dividends the founder banked shortly before the proceedings opened (GetClawback()) into
 * the company's cash, for its creditors.
 * @param company The company.
 * @param category The ledger category of the company's receipt.
 * @param models The models.
 * @param env The game.
 * @param settlement The settlement to add to.
 */
void InsolvencyCourt::TakeClawback(CompanyID company, LedgerCategory category, const InsolvencyModels &models, const InsolvencyEnvironment &env, InsolvencySettlement &settlement)
{
	const Money amount = this->GetClawback(company, models, env);
	InsolvencyRecord &record = this->GetMutable(company);
	record.founder_dividends = {};
	record.clawed_back = amount;
	if (amount <= 0) return;
	AppendStockSettlement(settlement.stock, models.stock.TakeFromFortune(company, amount, category));
	InsolvencyEvent event;
	event.kind = InsolvencyEventKind::ClawedBack;
	event.company = company;
	event.amount = amount;
	settlement.events.push_back(event);
}

/**
 * Fund a company's overdraft: the Crown Savings Bank, whose claim includes it, pays it into the
 * company, which then holds no negative cash; the court settles the Crown's claim with the others.
 * @param company The company.
 * @param cash Its cash; nothing happens unless negative.
 * @param category The ledger category of the company's receipt.
 * @param settlement The settlement to add the flows to.
 */
void InsolvencyCourt::FundOverdraft(CompanyID company, Money cash, LedgerCategory category, InsolvencySettlement &settlement)
{
	if (cash >= 0) return;
	AddCourtFlow(settlement, InsolvencyParty::Company, company, category, -cash);
	AddCourtFlow(settlement, InsolvencyParty::Bank, CompanyID::Invalid(), LedgerCategory::End, cash);
}

/**
 * Pay a claim from the company's cash, as the court orders: the Crown's claim directly, every other
 * through its instrument (DebtMarket::Recover()), overdue amounts first.
 * @param company The debtor.
 * @param claim The claim.
 * @param amount What it is paid.
 * @param category The ledger category of a payment to the Crown.
 * @param models The models.
 * @param settlement The settlement to add the payment to.
 * @return What was paid.
 */
Money InsolvencyCourt::PayClaim(CompanyID company, const CourtClaim &claim, Money amount, LedgerCategory category, const InsolvencyModels &models, InsolvencySettlement &settlement)
{
	if (amount <= 0) return 0;
	if (IsCrownClaim(claim.debt)) {
		AddCourtFlow(settlement, InsolvencyParty::Company, company, category, -amount);
		AddCourtFlow(settlement, InsolvencyParty::Bank, CompanyID::Invalid(), LedgerCategory::End, amount);
		return amount;
	}
	return models.debt.Recover({claim.debt, claim.creditor}, amount, models.banks, settlement.debt);
}

/**
 * End every claim the court settled, and every lien the company still has: what was not paid, termed
 * out or converted is lost. The Crown's claim ends with an order to cancel upstream's loan.
 * @param company The debtor.
 * @param claims The claims.
 * @param crown_loan Upstream's loan, which the settlement cancels.
 * @param models The models.
 * @param settlement The settlement to add to.
 */
void InsolvencyCourt::EndClaims(CompanyID company, const std::vector<CourtClaim> &claims, Money crown_loan, const InsolvencyModels &models, InsolvencySettlement &settlement)
{
	for (const CourtClaim &claim : claims) {
		if (IsCrownClaim(claim.debt)) {
			AddDebtEvent(settlement.debt, {DebtEventKind::ClaimSettled, company, CompanyID::Invalid(), Lender::CrownSavings, 0, claim.owed, {}});
			continue;
		}
		models.debt.EndClaim(claim.debt, claim.creditor, models.banks, settlement.debt);
	}
	models.banks.EndFacility(company, Lender::CrownSavings);
	if (crown_loan > 0) settlement.crown.push_back({company, crown_loan, std::nullopt});
	std::vector<uint32_t> liens;
	for (const Lien &lien : models.debt.liens.liens) {
		if (lien.owner == company) liens.push_back(lien.id);
	}
	for (uint32_t id : liens) models.debt.EndLien(id, settlement.debt);
}

/**
 * Close at once every auction in which a company sells an asset (bids made so far count).
 * @param company The seller.
 * @param models The models.
 * @param env The game.
 * @param context The date.
 * @param settlement The settlement to add to.
 */
void InsolvencyCourt::CloseAuctionsOf(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context, InsolvencySettlement &settlement)
{
	std::vector<uint32_t> ids;
	for (const Auction &auction : models.debt.auctions.auctions) {
		if (auction.seller == company) ids.push_back(auction.id);
	}
	/* The settlement is applied afterwards: a winner's cash must not pay for two lots. */
	CompanyMoney committed{};
	for (uint32_t id : ids) AppendDebtSettlement(settlement.debt, models.debt.CloseAuction(id, models.banks, env, context, &committed));
}

/**
 * Sell every shareholding a company still has (and is not already passing on in the settlement) to
 * the public at its auctions' reserve: the company ceases to exist now, there is no time for auctions.
 * @param company The company.
 * @param models The models.
 * @param env The game.
 * @param settlement The settlement to add the transfers and the payments to.
 */
void InsolvencyCourt::SellHoldingsToPublic(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env, InsolvencySettlement &settlement)
{
	const PledgeableAssetClass *shares = env.GetAssets().Get(AssetKind::Shares);
	if (shares == nullptr) return;
	for (CompanyID issuer = CompanyID::Begin(); issuer < MAX_COMPANIES; ++issuer) {
		if (issuer == company || !models.stock.HasCompany(issuer)) continue;
		AssetRef asset{AssetKind::Shares, issuer, 0};
		int64_t held = shares->GetHolding(company, asset);
		for (const AssetTransfer &transfer : settlement.debt.transfers) {
			if (transfer.from == company && transfer.asset.kind == AssetKind::Shares && transfer.asset.issuer == issuer) held -= transfer.asset.quantity;
		}
		held -= models.debt.liens.GetPledged(company, asset);
		if (held <= 0) continue;
		asset.quantity = held;
		const Money price = GetAuctionReserve(shares->GetValue(asset));
		settlement.debt.transfers.push_back({asset, company, CompanyID::Invalid()});
		AddDebtEvent(settlement.debt, {DebtEventKind::SoldToPublic, company, CompanyID::Invalid(), Lender::End, 0, price, asset});
		AddCourtFlow(settlement, InsolvencyParty::Public, CompanyID::Invalid(), LedgerCategory::End, -price);
		AddCourtFlow(settlement, InsolvencyParty::Company, company, LedgerCategory::Liquidation, price);
	}
}

/**
 * Pay out an estate in order of seniority (PayInPriority()): every claim is paid what the estate covers
 * and ended, the shareholders receive what is left, every share alike, and a pledged holding of the
 * company's shares pays its debt from its part. The caller funded the overdraft (it is part of the
 * Crown's claim).
 * @param company The company.
 * @param estate What there is to pay out: its cash after every sale (and a buyer's price).
 * @param overdraft The overdraft the caller funded, which the Crown's claim includes.
 * @param category The ledger category of the payments.
 * @param event The event to fill in (paid, lost, residual).
 * @param models The models.
 * @param env The game.
 * @param context The date.
 * @param settlement The settlement to add to.
 * @return What the shareholders received.
 */
Money InsolvencyCourt::PayOut(CompanyID company, Money estate, Money overdraft, LedgerCategory category, InsolvencyEvent &event, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context, InsolvencySettlement &settlement)
{
	const CompanyAccounts accounts = this->GetAccountsAfter(company, env, settlement);
	const std::vector<CourtClaim> claims = this->GatherClaims(company, accounts.crown_loan, overdraft, models, env, context);

	std::vector<InsolvencyClaimInput> inputs;
	for (const CourtClaim &claim : claims) inputs.push_back({claim.seniority, claim.owed});
	const std::vector<Money> shares = PayInPriority(estate, inputs);
	Money paid = 0;
	for (size_t i = 0; i < claims.size(); i++) {
		const Money part = this->PayClaim(company, claims[i], shares[i], category, models, settlement);
		paid += part;
		event.lost += claims[i].owed - part;
	}
	event.paid += paid;
	this->EndClaims(company, claims, accounts.crown_loan, models, settlement);

	const Money residual = std::max<Money>(estate - paid, 0);
	event.residual = residual;
	if (models.stock.HasCompany(company)) {
		const StockIssuer &issuer = models.stock.Get(company);
		const SharePrice per_share{MulDivSaturating(static_cast<int64_t>(residual), SHARE_PRICE_SCALE, issuer.total_shares.base(), Rounding::Down)};
		AppendStockSettlement(settlement.stock, models.stock.PayResidual(company, residual, category));
		AppendDebtSettlement(settlement.debt, models.debt.SettleBoughtOutShares(company, per_share, models.banks, env, context));
	}
	return residual;
}

/* The ladder. */

/**
 * Open restructuring proceedings: on the company's own filing (CheckFiling()) or at a default of a
 * company that may restructure. The court seizes every asset pledged (its secured creditors are paid
 * from it first), takes back the founder's recent dividends up to the creditors' shortfall, freezes the
 * Crown loan where it is, and orders the company to do nothing on the capital markets until the
 * settlement: at once for a filing (the shell settles it in the same command, on the terms of the
 * preview), a month on for a default (GetSettlementDate()), so the collateral's auctions run and the
 * company and its rivals see what comes.
 * @param company The company; must be registered.
 * @param voluntary Whether it filed itself.
 * @param models The models.
 * @param env The game.
 * @param context The climate, the date and the calendar.
 * @return The settlement.
 */
InsolvencySettlement InsolvencyCourt::OpenRestructuring(CompanyID company, bool voluntary, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context)
{
	InsolvencySettlement settlement;
	assert(context.month_start != nullptr);
	const CompanyAccounts accounts = env.GetAccounts(company);
	Money owed = 0;
	for (const CourtClaim &claim : this->GatherClaims(company, accounts.crown_loan, std::max<Money>(-accounts.cash, 0), models, env, context)) owed += claim.owed;

	InsolvencyRecord &record = this->GetMutable(company);
	record.stage = InsolvencyStage::Restructuring;
	record.voluntary = voluntary;
	record.opened = context.today;
	/* A filing is settled at once, on the terms the company was shown; a default after a month of proceedings. */
	record.deadline = voluntary ? context.today : GetSettlementDate(context.today, context.month_start);

	this->TakeClawback(company, LedgerCategory::Restructuring, models, env, settlement);
	models.debt.SeizeAllLiens(company, models.banks, env, context, settlement.debt);
	this->FreezeCrownLoan(company, accounts.crown_loan, env, settlement);
	models.banks.SetCourtOrder(company, CourtRestriction::Proceedings, CreditGrade::End, this->GetAccountsAfter(company, env, settlement), context, settlement.debt.bank);

	InsolvencyEvent event;
	event.kind = voluntary ? InsolvencyEventKind::Filed : InsolvencyEventKind::ProceedingsOpened;
	event.company = company;
	event.amount = owed;
	event.date = this->Get(company).deadline;
	settlement.events.push_back(event);
	return settlement;
}

/**
 * Settle a restructuring on its day: collateral not yet sold is sold now, the overdraft is funded,
 * cash above the reserve pays the claims, part of what is still owed becomes one restructured loan,
 * the rest new shares (or a loss) as PlanRestructuring() computes; every claim ends. Then three years
 * of probation: the rating is held at a ceiling that rises with a clean record, the Crown lends only a
 * working line, and the company pays no dividends, buys back nothing, merges nothing and borrows
 * nothing unsecured.
 * @param company The company; must be in restructuring proceedings.
 * @param models The models.
 * @param env The game.
 * @param context The climate, the date and the calendar.
 * @param filed The forecast a voluntary filing was made on, settled at once: its equity, capacity and
 *              rate stand, so the settlement is exactly the preview the company saw. Without one (a
 *              settlement after a month of proceedings) every figure is taken as it is.
 * @return The settlement.
 */
InsolvencySettlement InsolvencyCourt::Settle(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context, const RestructuringForecast *filed)
{
	InsolvencySettlement settlement;
	assert(context.month_start != nullptr);
	const Money overdraft = std::max<Money>(-env.GetAccounts(company).cash, 0);
	this->FundOverdraft(company, -overdraft, LedgerCategory::Restructuring, settlement);
	/* Collateral not sold yet is sold now: what is left of the secured claims is settled with the rest. */
	models.debt.SeizeAllLiens(company, models.banks, env, context, settlement.debt);
	this->CloseAuctionsOf(company, models, env, context, settlement);

	const CompanyAccounts accounts = this->GetAccountsAfter(company, env, settlement);
	const std::vector<CourtClaim> claims = this->GatherClaims(company, accounts.crown_loan, overdraft, models, env, context);
	RestructuringInputs inputs = this->MakeInputs(company, claims, accounts, accounts.cash, 0, models, env, context);
	if (filed != nullptr) {
		inputs.equity = filed->inputs.equity;
		inputs.annual_capacity = filed->inputs.annual_capacity;
		inputs.term_rate = filed->inputs.term_rate;
		inputs.annual_earnings = filed->inputs.annual_earnings;
		inputs.annual_interest = filed->inputs.annual_interest;
		inputs.multiple_before = filed->inputs.multiple_before;
		inputs.multiple_after = filed->inputs.multiple_after;
	}
	const RestructuringPlan plan = PlanRestructuring(inputs);

	for (size_t i = 0; i < claims.size(); i++) this->PayClaim(company, claims[i], plan.claims[i].swept, LedgerCategory::Restructuring, models, settlement);
	this->EndClaims(company, claims, accounts.crown_loan, models, settlement);

	std::vector<RestructuredShare> shares;
	std::vector<CreditorShareAllocation> allocations;
	for (size_t i = 0; i < claims.size(); i++) {
		if (plan.claims[i].termed > 0) shares.push_back({claims[i].creditor, claims[i].seniority, plan.claims[i].termed, 0});
		if (plan.claims[i].shares <= 0) continue;
		const CompanyID holder = claims[i].creditor.kind == CreditorKind::Company ? claims[i].creditor.company : CompanyID::Invalid();
		auto it = std::ranges::find(allocations, holder, &CreditorShareAllocation::holder);
		if (it != allocations.end()) {
			it->shares += plan.claims[i].shares;
		} else {
			allocations.push_back({holder, plan.claims[i].shares});
		}
	}
	const uint32_t loan = models.debt.restructured.Make(company, std::move(shares), {inputs.term_rate, INSOLVENCY_PAYMENT_HOLIDAY_MONTHS, plan.installments}, context);
	if (loan != 0) AddDebtEvent(settlement.debt, {DebtEventKind::RestructuredLoanMade, company, CompanyID::Invalid(), Lender::End, loan, plan.termed, {}});
	if (models.stock.HasCompany(company)) AppendStockSettlement(settlement.stock, models.stock.IssueToCreditors(company, allocations));

	InsolvencyRecord &record = this->GetMutable(company);
	record.stage = InsolvencyStage::Probation;
	record.restructured = context.today;
	record.probation_until = context.month_start(context.today, INSOLVENCY_PROBATION_MONTHS);
	this->FreezeCrownLoan(company, GetProbationCrownLine(accounts.quarterly_costs), env, settlement);

	const CompanyAccounts after = this->GetAccountsAfter(company, env, settlement);
	models.banks.SetCourtOrder(company, CourtRestriction::Probation, INSOLVENCY_PROBATION_CEILINGS[0], after, context, settlement.debt.bank);
	models.banks.RestartRecord(company, after, context, settlement.debt.bank);

	InsolvencyEvent event;
	event.kind = InsolvencyEventKind::Settled;
	event.company = company;
	event.amount = plan.owed;
	event.paid = plan.termed;
	event.lost = plan.written_off;
	event.residual = plan.converted;
	event.stake_before = plan.founder_stake_before;
	event.stake_after = plan.founder_stake_after;
	event.date = record.probation_until;
	settlement.events.push_back(event);
	return settlement;
}

/**
 * The monthly review of a company on probation: its rating ceiling rises with its clean record; when
 * the probation is over, every restriction ends and the Crown lends as before.
 * @param company The company.
 * @param models The models.
 * @param env The game.
 * @param context The climate, the date and the calendar.
 * @return The settlement.
 */
InsolvencySettlement InsolvencyCourt::ReviewProbation(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context)
{
	InsolvencySettlement settlement;
	if (!this->HasCompany(company) || this->Get(company).stage != InsolvencyStage::Probation || !models.banks.HasCompany(company)) return settlement;
	InsolvencyRecord &record = this->GetMutable(company);
	if (context.today >= record.probation_until) {
		record.stage = InsolvencyStage::None;
		settlement.crown.push_back({company, 0, record.max_loan_before});
		record.max_loan_frozen = false;
		models.banks.SetCourtOrder(company, CourtRestriction::None, CreditGrade::End, this->GetAccountsAfter(company, env, settlement), context, settlement.debt.bank);
		InsolvencyEvent event;
		event.kind = InsolvencyEventKind::ProbationEnded;
		event.company = company;
		event.date = record.restructured;
		settlement.events.push_back(event);
		return settlement;
	}
	const uint clean = GetProbationCleanMonths(MonthsBetween(record.restructured, context.today), models.banks.Get(company).record.months_since_arrears);
	models.banks.SetCourtOrder(company, CourtRestriction::Probation, GetProbationCeiling(clean), env.GetAccounts(company), context, settlement.debt.bank);
	return settlement;
}

/**
 * Put a company into liquidation: it defaulted and may not restructure (it did within a decade, or
 * defaulted again on probation). The court takes back the founder's recent dividends, freezes the Crown
 * loan, and offers the whole company to the other companies for #LIQUIDATION_SALE_MONTHS at the price
 * of its business (GetSalePrice()); the caller runs upstream's sale.
 * @param company The company; must be registered.
 * @param models The models.
 * @param env The game.
 * @param context The climate, the date and the calendar.
 * @return The settlement.
 */
InsolvencySettlement InsolvencyCourt::OpenLiquidation(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context)
{
	InsolvencySettlement settlement;
	assert(context.month_start != nullptr);
	const CompanyAccounts accounts = env.GetAccounts(company);
	InsolvencyRecord &record = this->GetMutable(company);
	record.stage = InsolvencyStage::Liquidation;
	record.phase = LiquidationPhase::Sale;
	record.voluntary = false;
	record.opened = context.today;
	record.deadline = context.month_start(context.today, LIQUIDATION_SALE_MONTHS);

	this->TakeClawback(company, LedgerCategory::Liquidation, models, env, settlement);
	this->GetMutable(company).sale_price = this->GetSalePrice(company, models, env);
	this->FreezeCrownLoan(company, accounts.crown_loan, env, settlement);
	models.banks.SetCourtOrder(company, CourtRestriction::Proceedings, CreditGrade::End, this->GetAccountsAfter(company, env, settlement), context, settlement.debt.bank);

	InsolvencyEvent event;
	event.kind = InsolvencyEventKind::LiquidationOpened;
	event.company = company;
	event.amount = this->Get(company).sale_price;
	event.date = this->Get(company).deadline;
	settlement.events.push_back(event);
	return settlement;
}

/**
 * Auction the assets of a company in liquidation nobody bought as a whole: every asset pledged is
 * seized (its creditor paid from its sale first), and every other shareholding is put up for auction,
 * the proceeds to the estate. The auctions close with the next month's work; then the company is dissolved.
 * @param company The company; must be in liquidation.
 * @param models The models.
 * @param env The game.
 * @param context The date and the calendar.
 * @return The settlement.
 */
InsolvencySettlement InsolvencyCourt::StartAuctions(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context)
{
	InsolvencySettlement settlement;
	assert(context.month_start != nullptr);
	InsolvencyRecord &record = this->GetMutable(company);
	record.phase = LiquidationPhase::Auctions;
	record.deadline = context.month_start(context.today, LIQUIDATION_AUCTION_MONTHS);

	models.debt.SeizeAllLiens(company, models.banks, env, context, settlement.debt);
	size_t lots = 0;
	Money reserves = 0;
	const PledgeableAssetClass *shares = env.GetAssets().Get(AssetKind::Shares);
	for (CompanyID issuer = CompanyID::Begin(); issuer < MAX_COMPANIES && shares != nullptr; ++issuer) {
		if (issuer == company || !models.stock.HasCompany(issuer)) continue;
		AssetRef asset{AssetKind::Shares, issuer, 0};
		int64_t free = shares->GetHolding(company, asset) - models.debt.liens.GetPledged(company, asset);
		for (const AssetTransfer &transfer : settlement.debt.transfers) {
			if (transfer.from == company && transfer.asset.issuer == issuer) free -= transfer.asset.quantity;
		}
		if (free <= 0) continue;
		asset.quantity = free;
		const Money reserve = GetAuctionReserve(shares->GetValue(asset));
		const uint32_t id = models.debt.auctions.Open(AuctionReason::Liquidation, asset, company, 0, {}, reserve, context.today, record.deadline);
		AddDebtEvent(settlement.debt, {DebtEventKind::AuctionOpened, company, CompanyID::Invalid(), Lender::End, id, reserve, asset});
		lots++;
		reserves += reserve;
	}

	InsolvencyEvent event;
	event.kind = InsolvencyEventKind::AuctionsOpened;
	event.company = company;
	event.amount = reserves;
	event.paid = static_cast<int64_t>(lots);
	event.date = record.deadline;
	settlement.events.push_back(event);
	return settlement;
}

/**
 * Dissolve a company: it ceases to exist now (the end of a liquidation, or any removal while banking is
 * on: upstream's deletion for inactivity, a server's or a cheat's). Its auctions close at once with the
 * bids they have, collateral still pledged is seized and sold, its other shareholdings go to the public
 * at their reserve, its loans to others pass to the public for their value; then its estate pays the
 * claims in order of seniority and the shareholders what is left (PayOut()). Whatever is unpaid is the
 * creditors' loss.
 * @param company The company.
 * @param models The models.
 * @param env The game (the company still exists, with its real cash).
 * @param context The date and the calendar.
 * @return The settlement.
 */
InsolvencySettlement InsolvencyCourt::Dissolve(CompanyID company, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context)
{
	InsolvencySettlement settlement;
	const Money overdraft = std::max<Money>(-env.GetAccounts(company).cash, 0);
	this->FundOverdraft(company, -overdraft, LedgerCategory::Liquidation, settlement);
	this->CloseAuctionsOf(company, models, env, context, settlement);
	models.debt.SeizeAllLiens(company, models.banks, env, context, settlement.debt);
	this->CloseAuctionsOf(company, models, env, context, settlement);
	this->SellHoldingsToPublic(company, models, env, settlement);
	models.debt.SellReceivables(company, models.banks, env.GetAssets(), settlement.debt);

	const Money estate = std::max<Money>(this->GetAccountsAfter(company, env, settlement).cash, 0);
	InsolvencyEvent event;
	event.kind = InsolvencyEventKind::Dissolved;
	event.company = company;
	event.amount = estate;
	this->PayOut(company, estate, overdraft, LedgerCategory::Liquidation, event, models, env, context, settlement);
	settlement.events.push_back(event);

	if (this->HasCompany(company)) {
		InsolvencyRecord &record = this->GetMutable(company);
		if (record.stage == InsolvencyStage::Liquidation) record.phase = LiquidationPhase::Dissolving;
	}
	return settlement;
}

/**
 * Sell a company as a whole: a going-concern sale of a company in liquidation (upstream's sale of a
 * bankrupt company), or upstream's takeover of an AI company while the stock exchange is closed. The
 * buyer gets the business (vehicles, stations, shareholdings, loans to others) free of debts and liens;
 * the price, and the company's own cash, pay the secured creditors up to their collateral's value, then
 * every claim in order of seniority, then the shareholders, every share alike (a stake the buyer held is
 * paid like any other). The buyer's payment is upstream's (InsolvencyParty::Buyer).
 * @param company The company sold.
 * @param buyer The buyer.
 * @param price What the buyer pays.
 * @param models The models.
 * @param env The game.
 * @param context The date.
 * @return The settlement.
 */
InsolvencySettlement InsolvencyCourt::SellCompany(CompanyID company, CompanyID buyer, Money price, const InsolvencyModels &models, const InsolvencyEnvironment &env, const CreditContext &context)
{
	InsolvencySettlement settlement;
	const Money overdraft = std::max<Money>(-env.GetAccounts(company).cash, 0);
	this->FundOverdraft(company, -overdraft, LedgerCategory::Liquidation, settlement);
	AddCourtFlow(settlement, InsolvencyParty::Buyer, buyer, LedgerCategory::End, -price);
	AddCourtFlow(settlement, InsolvencyParty::Company, company, LedgerCategory::Liquidation, price);

	InsolvencyEvent event;
	event.kind = InsolvencyEventKind::Sold;
	event.company = company;
	event.other = buyer;
	event.amount = price;

	/* The secured creditors first, each up to what its collateral is worth; the asset goes to the buyer free. */
	std::vector<uint32_t> liens;
	for (const Lien &lien : models.debt.liens.liens) {
		if (lien.owner == company) liens.push_back(lien.id);
	}
	Money available = std::max<Money>(this->GetAccountsAfter(company, env, settlement).cash, 0);
	for (uint32_t id : liens) {
		const Lien lien = *models.debt.liens.Find(id);
		const Money secured = std::min({models.debt.GetOwedTo(lien.debt, lien.creditor, models.banks), env.GetAssets().GetValue(lien.asset), available});
		const Money paid = models.debt.Recover({lien.debt, lien.creditor}, secured, models.banks, settlement.debt);
		available -= paid;
		event.paid += paid;
		models.debt.EndLien(id, settlement.debt);
	}

	const Money estate = std::max<Money>(this->GetAccountsAfter(company, env, settlement).cash, 0);
	this->PayOut(company, estate, overdraft, LedgerCategory::Liquidation, event, models, env, context, settlement);
	settlement.events.push_back(event);

	if (this->HasCompany(company)) {
		InsolvencyRecord &record = this->GetMutable(company);
		if (record.stage == InsolvencyStage::Liquidation) record.phase = LiquidationPhase::Dissolving;
	}
	return settlement;
}

/* Bookkeeping. */

/**
 * Mark a company in liquidation as being dissolved: its auctions are over and its removal is ordered
 * (Dissolve() follows when it happens).
 * @param company The company.
 */
void InsolvencyCourt::BeginDissolution(CompanyID company)
{
	if (!this->HasCompany(company)) return;
	InsolvencyRecord &record = this->GetMutable(company);
	if (record.stage == InsolvencyStage::Liquidation) record.phase = LiquidationPhase::Dissolving;
}

/**
 * Remember a dividend the founder banked, for the court's claw-back.
 * @param company The company that paid it.
 * @param amount The founder's part.
 */
void InsolvencyCourt::RecordFounderDividend(CompanyID company, Money amount)
{
	if (!this->HasCompany(company) || amount <= 0) return;
	this->GetMutable(company).founder_dividends[0] += amount;
}

/** A quarter begins: the founders' dividends of the oldest quarter are forgotten. */
void InsolvencyCourt::StartQuarter()
{
	for (CompanyID company = CompanyID::Begin(); company < MAX_COMPANIES; ++company) {
		if (!this->HasCompany(company)) continue;
		std::array<Money, INSOLVENCY_CLAWBACK_QUARTERS> &dividends = this->GetMutable(company).founder_dividends;
		std::copy_backward(dividends.begin(), dividends.end() - 1, dividends.end());
		dividends[0] = 0;
	}
}

/**
 * Check every invariant of the court: valid stages and phases, dates in order, amounts not negative.
 * @return A description of the first broken invariant, or std::nullopt.
 */
std::optional<std::string> InsolvencyCourt::FindInconsistency() const
{
	for (CompanyID company = CompanyID::Begin(); company < MAX_COMPANIES; ++company) {
		if (!this->HasCompany(company)) continue;
		const InsolvencyRecord &record = this->Get(company);
		if (to_underlying(record.stage) >= to_underlying(InsolvencyStage::End) || to_underlying(record.phase) >= to_underlying(LiquidationPhase::End)) return fmt::format("company {}: invalid stage", company);
		if (record.stage == InsolvencyStage::Probation && record.probation_until <= record.restructured) return fmt::format("company {}: probation without a settlement", company);
		if (record.stage != InsolvencyStage::None && record.stage != InsolvencyStage::Probation && record.deadline < record.opened) return fmt::format("company {}: deadline before the opening", company);
		if (record.sale_price < 0 || record.clawed_back < 0) return fmt::format("company {}: negative amounts", company);
		for (const Money &amount : record.founder_dividends) {
			if (amount < 0) return fmt::format("company {}: negative dividends", company);
		}
	}
	return std::nullopt;
}
