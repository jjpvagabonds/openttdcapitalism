/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_insolvency_court.cpp Scenario tests of the insolvency court with the banks, the debt
 * market and the stock exchange's model in a small test economy: a restructuring of every kind of claim
 * (secured and unsecured, banks, the Crown's overdraft, bonds, lending companies) of a listed and of a
 * private company, control changing hands, probation refusals and expiry, the decade, a relapse into
 * liquidation, a liquidation's waterfall with and without a buyer, every abuse of the brief, and the
 * removal paths. Every step checks the invariants and that every pound (companies' cash, the founders'
 * fortunes, the banks, the public, the fees) and every share is accounted for.
 */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../company_base.h"
#include "../corporate/credit_calc.h"
#include "../corporate/insolvency_court.h"
#include "../corporate/pledge_shares.h"

#include "../safeguards.h"

/**
 * The calendar of the tests.
 * @param date The date.
 * @param months Months ahead.
 * @return The first day of that month.
 */
static TimerGameEconomy::Date CourtTestMonthStart(TimerGameEconomy::Date date, uint months)
{
	const TimerGameEconomy::YearMonthDay ymd = TimerGameEconomy::ConvertDateToYMD(date);
	const uint month = ymd.month + months;
	return TimerGameEconomy::ConvertYMDToDate(ymd.year + static_cast<int32_t>(month / 12), static_cast<TimerGameEconomy::Month>(month % 12), 1);
}

/** A company of the test economy. */
struct TestCourtCompany {
	Money cash = 0; ///< Cash at hand; negative for an overdraft.
	Money vehicles = 0; ///< Vehicles at sale value.
	Money quarterly_profit = 0; ///< Profit of every past quarter.
	Money crown_loan = 0; ///< Upstream's loan.
	Money max_loan = COMPANY_MAX_LOAN_DEFAULT; ///< Upstream's maximum loan as set for the company.
	bool removed = false; ///< Whether the company ceased to exist.
};

/** Upstream's maximum loan of the test economy. */
static constexpr int64_t COURT_TEST_MAX_LOAN = 500'000;

/** The test economy: the four models, the companies, and the bookkeeping that checks them. */
class TestCourtEconomy : public InsolvencyEnvironment {
public:
	CreditMarket banks; ///< The banks.
	DebtMarket debt; ///< The debt market.
	StockMarket stocks; ///< The stock exchange.
	InsolvencyCourt court; ///< The court under test.
	ShareAssets shares{stocks}; ///< Shares as pledgeable assets.
	PledgeAssets assets; ///< The classes of assets.
	std::vector<TestCourtCompany> companies; ///< The companies; the index is the CompanyID.
	CreditContext context; ///< Climate, date and calendar.
	Money outside = 0; ///< What the banks, the public and the fees received from the companies, net.
	Money injected = 0; ///< Money the test put into the economy.
	bool exchange_open = true; ///< Whether the stock exchange is open.
	std::vector<InsolvencyEvent> events; ///< Every event of the court so far.

	/** Start the economy on 1 January 2000 at a base rate of 5 %. */
	TestCourtEconomy()
	{
		this->assets.Set(AssetKind::Shares, &this->shares);
		this->context.base_rate = BasisPoints{500};
		this->context.interest_setting = 2;
		this->context.today = TimerGameEconomy::ConvertYMDToDate(TimerGameEconomy::Year{2000}, 0, 1);
		this->context.days_in_month = 31;
		this->context.month_start = CourtTestMonthStart;
	}

	/**
	 * Found a company with three years of steady profits and rate it.
	 * @param cash Its cash.
	 * @param vehicles Its vehicles.
	 * @param quarterly_profit Its profit every quarter.
	 * @param listed Whether it is listed (10,000 public shares besides the founder's 10,000).
	 * @return Its ID.
	 */
	CompanyID Add(Money cash, Money vehicles, Money quarterly_profit, bool listed = true)
	{
		const CompanyID id{static_cast<CompanyID::BaseType>(this->companies.size())};
		this->companies.push_back({cash, vehicles, quarterly_profit});
		this->injected += cash;
		this->banks.AddCompany(id);
		this->stocks.AddCompany(id);
		this->court.AddCompany(id);
		if (listed) {
			StockIssuer &issuer = this->stocks.issuers.Get(id);
			issuer.listed = true;
			issuer.public_shares = ShareCount{10'000};
			issuer.total_shares = issuer.founder_shares + issuer.public_shares;
		}
		this->stocks.Revalue(id, this->GetFundamentals(id), this->GetMarketMultiple());
		this->banks.Reprice(id, this->context);
		this->banks.Rate(id, this->GetAccounts(id), this->context, CreditReviewKind::Initial);
		this->banks.Reprice(id, this->context);
		return id;
	}

	/**
	 * Give a company a holding of another company's shares from the float.
	 * @param holder The holder.
	 * @param issuer The issuer.
	 * @param count The shares.
	 */
	void Give(CompanyID holder, CompanyID issuer, int64_t count)
	{
		StockIssuer &target = this->stocks.issuers.Get(issuer);
		REQUIRE(target.public_shares >= count);
		target.public_shares -= ShareCount{count};
		target.holdings[holder] += ShareCount{count};
	}

	/**
	 * Set a company's cash, the difference coming from (or going to) outside the economy.
	 * @param company The company.
	 * @param cash The new cash.
	 */
	void SetCash(CompanyID company, Money cash)
	{
		this->injected += cash - this->companies[company.base()].cash;
		this->companies[company.base()].cash = cash;
	}

	/**
	 * Lend from a bank directly (the test sets up the debt; the bank's money comes from outside).
	 * @param company The borrower.
	 * @param lender The bank (not the Crown).
	 * @param amount The principal.
	 */
	void Draw(CompanyID company, Lender lender, Money amount)
	{
		this->banks.companies.Get(company).facilities[to_underlying(lender)].drawn += amount;
		this->companies[company.base()].cash += amount;
		this->outside -= amount;
	}

	/**
	 * Sell a bond to the public directly.
	 * @param company The issuer.
	 * @param face The face value.
	 */
	void IssueBond(CompanyID company, Money face)
	{
		Bond bond;
		bond.id = this->debt.bonds.next_id++;
		bond.issuer = company;
		bond.face = face;
		bond.coupon = BasisPoints{700};
		bond.term_years = 5;
		bond.issued = this->context.today;
		bond.accrual_start = this->context.today;
		bond.period_start = CourtTestMonthStart(this->context.today, 0);
		bond.next_coupon = CourtTestMonthStart(this->context.today, 6);
		bond.maturity = CourtTestMonthStart(this->context.today, 60);
		this->debt.bonds.bonds.push_back(bond);
		this->companies[company.base()].cash += face;
		this->outside -= face;
	}

	/**
	 * Lend between companies directly.
	 * @param lender The lender.
	 * @param borrower The borrower.
	 * @param principal The principal.
	 * @param security Shares pledged, if any.
	 * @return The loan.
	 */
	uint32_t Lend(CompanyID lender, CompanyID borrower, Money principal, AssetRef security = {})
	{
		const CompanyLoanTerms terms{principal, BasisPoints{this->context.base_rate.base() + 300}, 24, security, false};
		const uint32_t id = this->debt.loans.Make(lender, borrower, terms, this->context);
		if (security.IsValid()) this->debt.liens.Add(borrower, {CreditorKind::Company, Lender::End, lender}, {DebtKind::CompanyLoan, borrower, Lender::End, id}, security, this->context.today);
		this->companies[lender.base()].cash -= principal;
		this->companies[borrower.base()].cash += principal;
		return id;
	}

	bool IsCompany(CompanyID company) const override { return company < this->companies.size() && !this->companies[company.base()].removed && this->banks.HasCompany(company); }
	bool IsListed(CompanyID company) const override { return this->stocks.HasCompany(company) && this->stocks.Get(company).listed; }
	Money GetAvailableCash(CompanyID company) const override { return this->companies[company.base()].cash; }
	const PledgeAssets &GetAssets() const override { return this->assets; }
	CourtRestriction GetCourt(CompanyID company) const override { return this->banks.HasCompany(company) ? this->banks.Get(company).record.court : CourtRestriction::None; }
	BasisPoints GetMarketMultiple() const override { return BasisPoints{110'000}; }
	bool IsExchangeOpen() const override { return this->exchange_open; }
	Money GetOwnMaxLoan(CompanyID company) const override { return this->companies[company.base()].max_loan; }

	/**
	 * Get a company's figures as the shell would gather them.
	 * @param company The company.
	 * @return The figures, the debt market's part included.
	 */
	CompanyAccounts GetAccounts(CompanyID company) const override
	{
		const TestCourtCompany &c = this->companies[company.base()];
		CompanyAccounts accounts;
		accounts.cash = c.cash;
		accounts.available_cash = c.cash;
		accounts.vehicles = c.vehicles;
		accounts.shareholdings = this->stocks.GetHoldingsFairValue(company);
		accounts.quarters = 12;
		accounts.quarterly_profit.fill(c.quarterly_profit);
		accounts.quarterly_costs = 60'000;
		accounts.crown_loan = c.crown_loan;
		accounts.crown_limit = c.max_loan == COMPANY_MAX_LOAN_DEFAULT ? Money{COURT_TEST_MAX_LOAN} : c.max_loan;
		this->debt.FillAccounts(company, accounts, this->banks, this->assets);
		return accounts;
	}

	/**
	 * Get a company's fundamentals as the stock exchange would gather them.
	 * @param company The company.
	 * @return The fundamentals.
	 */
	CompanyFundamentals GetFundamentals(CompanyID company) const override
	{
		const TestCourtCompany &c = this->companies[company.base()];
		CompanyFundamentals fundamentals;
		fundamentals.vehicle_value = c.vehicles;
		fundamentals.cash = c.cash;
		const CompanyAccounts accounts = this->GetAccounts(company);
		fundamentals.debt = GetTotalDebt(this->banks.GetBalanceSheet(company, accounts));
		fundamentals.receivables = accounts.receivables;
		fundamentals.quarters = 12;
		fundamentals.quarterly_profit.fill(c.quarterly_profit);
		return fundamentals;
	}

	/**
	 * Get the money in the economy: every company's cash, every founder's fortune, and what went outside.
	 * @return The total.
	 */
	Money Total() const
	{
		Money total = this->outside;
		for (size_t i = 0; i < this->companies.size(); i++) {
			const CompanyID id{static_cast<CompanyID::BaseType>(i)};
			total += this->companies[i].cash;
			if (this->stocks.HasCompany(id)) total += this->stocks.Get(id).fortune;
		}
		for (const RetiredFounder &founder : this->stocks.retired_founders) total += founder.net_worth;
		return total;
	}

	/**
	 * Book the debt market's (and the banks') part of a settlement.
	 * @param settlement The settlement.
	 */
	void ApplyDebt(const DebtSettlement &settlement)
	{
		for (const BankCashFlow &flow : settlement.bank.flows) {
			this->companies[flow.company.base()].cash += flow.amount;
			this->outside -= flow.amount;
		}
		for (const DebtCashFlow &flow : settlement.flows) {
			if (flow.party == DebtParty::Company) {
				this->companies[flow.company.base()].cash += flow.amount;
			} else {
				this->outside += flow.amount;
			}
		}
		for (const AssetTransfer &transfer : settlement.transfers) {
			REQUIRE(transfer.asset.kind == AssetKind::Shares);
			this->stocks.TransferShares(transfer.asset.issuer, transfer.from, transfer.to, ShareCount{transfer.asset.quantity});
		}
	}

	/**
	 * Book the stock exchange's part of a settlement; the model applied the founders' part.
	 * @param settlement The settlement.
	 */
	void ApplyStock(const StockSettlement &settlement)
	{
		for (const StockCashFlow &flow : settlement.flows) {
			if (flow.party == StockParty::Company) {
				this->companies[flow.company.base()].cash += flow.amount;
			} else if (flow.party != StockParty::Founder) {
				this->outside += flow.amount;
			}
		}
	}

	/**
	 * Apply a settlement of the court as the shell does, and check everything.
	 * @param settlement The settlement.
	 */
	void Apply(const InsolvencySettlement &settlement)
	{
		for (const CrownLoanOrder &order : settlement.crown) {
			TestCourtCompany &c = this->companies[order.company.base()];
			c.crown_loan -= order.cancelled;
			REQUIRE(c.crown_loan >= 0);
			if (order.max_loan.has_value()) c.max_loan = *order.max_loan;
		}
		for (const InsolvencyCashFlow &flow : settlement.flows) {
			if (flow.party == InsolvencyParty::Company || flow.party == InsolvencyParty::Buyer) {
				this->companies[flow.company.base()].cash += flow.amount;
			} else {
				this->outside += flow.amount;
			}
		}
		this->ApplyDebt(settlement.debt);
		this->ApplyStock(settlement.stock);
		this->events.insert(this->events.end(), settlement.events.begin(), settlement.events.end());
		this->CheckInvariants();
	}

	/** Check every model's invariants and that no money was created or destroyed. */
	void CheckInvariants() const
	{
		for (const std::optional<std::string> &problem : {this->debt.FindInconsistency(), this->banks.FindInconsistency(), this->stocks.FindInconsistency(), this->court.FindInconsistency()}) {
			INFO("inconsistent: " << problem.value_or("none"));
			REQUIRE_FALSE(problem.has_value());
		}
		CHECK(this->Total() == this->injected);
	}

	/**
	 * Get the models for the court.
	 * @return The models.
	 */
	InsolvencyModels Models()
	{
		return {this->banks, this->debt, this->stocks};
	}

	/**
	 * Remove a company as upstream's deletion does after the court dissolved it: what is left of its
	 * cash (nothing after a dissolution) leaves the economy with it.
	 * @param company The company.
	 * @param successor The buyer, or invalid.
	 */
	void Remove(CompanyID company, CompanyID successor = CompanyID::Invalid())
	{
		TestCourtCompany &c = this->companies[company.base()];
		this->ApplyDebt(this->debt.RemoveCompany(company, successor, this->banks, this->assets));
		this->banks.WriteOff(company);
		this->banks.RemoveCompany(company);
		RetiredFounder founder;
		founder.exit = FounderExit::Bankruptcy;
		if (successor != CompanyID::Invalid()) {
			this->stocks.SettleAcquisition(company, successor, founder);
		} else {
			this->stocks.RemoveCompany(company, founder);
		}
		this->court.RemoveCompany(company);
		this->injected -= c.cash;
		c.cash = 0;
		c.removed = true;
		this->CheckInvariants();
	}

	/** Play a month: accruals, every company's debt service, seizures and auctions, then the court's month as the shell runs it. */
	void Month()
	{
		const TimerGameEconomy::Date next = CourtTestMonthStart(this->context.today, 1);
		const uint days = static_cast<uint>((next - this->context.today).base());
		for (uint day = 0; day < days; day++) {
			for (size_t i = 0; i < this->companies.size(); i++) {
				const CompanyID id{static_cast<CompanyID::BaseType>(i)};
				if (this->companies[i].removed) continue;
				this->companies[i].cash += this->companies[i].quarterly_profit / 91;
				this->injected += this->companies[i].quarterly_profit / 91;
				this->banks.AccrueDay(id, this->companies[i].crown_loan, std::max<Money>(-this->companies[i].cash, 0));
			}
			this->debt.AccrueDay(this->banks);
		}
		this->context.today = next;
		const bool new_quarter = TimerGameEconomy::ConvertDateToYMD(next).month % 3 == 0;
		for (size_t i = 0; i < this->companies.size(); i++) {
			const CompanyID id{static_cast<CompanyID::BaseType>(i)};
			if (this->companies[i].removed || !this->banks.HasCompany(id)) continue;
			/* The Crown charges into the overdraft: the bank's flows already moved the cash. */
			InsolvencySettlement wrapper;
			wrapper.debt = this->debt.RunMonth(id, this->GetAccounts(id), this->banks, this->assets, this->context, days, new_quarter);
			this->Apply(wrapper);
		}
		InsolvencySettlement seizures;
		seizures.debt = this->debt.SeizeDefaulted(this->banks, *this, this->context);
		for (uint32_t auction : this->debt.auctions.GetDue(this->context.today)) AppendDebtSettlement(seizures.debt, this->debt.CloseAuction(auction, this->banks, *this, this->context));
		this->Apply(seizures);
		if (new_quarter) this->court.StartQuarter();
		for (size_t i = 0; i < this->companies.size(); i++) {
			const CompanyID id{static_cast<CompanyID::BaseType>(i)};
			if (!this->companies[i].removed && this->court.HasCompany(id)) this->Step(id);
		}
	}

	/**
	 * The court's month for one company, as the shell runs it (insolvency.cpp, StepCompany()).
	 * @param id The company.
	 */
	void Step(CompanyID id)
	{
		const InsolvencyRecord record = this->court.Get(id);
		const CreditRecord credit = this->banks.Get(id).record;
		const bool defaulted = credit.in_arrears && credit.arrears_months >= CREDIT_DEFAULT_GRACE_MONTHS;
		switch (record.stage) {
			case InsolvencyStage::None:
				if (!defaulted) return;
				this->Apply(this->court.MayRestructure(id, this->context) ? this->court.OpenRestructuring(id, false, this->Models(), *this, this->context) : this->court.OpenLiquidation(id, this->Models(), *this, this->context));
				return;
			case InsolvencyStage::Restructuring:
				if (this->context.today >= record.deadline) this->Apply(this->court.Settle(id, this->Models(), *this, this->context));
				return;
			case InsolvencyStage::Probation:
				this->Apply(defaulted ? this->court.OpenLiquidation(id, this->Models(), *this, this->context) : this->court.ReviewProbation(id, this->Models(), *this, this->context));
				return;
			case InsolvencyStage::Liquidation:
				if (this->context.today < record.deadline) return;
				if (record.phase == LiquidationPhase::Sale) {
					this->Apply(this->court.StartAuctions(id, this->Models(), *this, this->context));
				} else if (record.phase == LiquidationPhase::Auctions) {
					this->Apply(this->court.Dissolve(id, this->Models(), *this, this->context));
					this->Remove(id);
				}
				return;
			default: return;
		}
	}

	/**
	 * Count the court's events of a kind so far.
	 * @param kind The kind.
	 * @return The number.
	 */
	size_t Count(InsolvencyEventKind kind) const
	{
		return static_cast<size_t>(std::ranges::count(this->events, kind, &InsolvencyEvent::kind));
	}

	/**
	 * Get a company's stage.
	 * @param id The company.
	 * @return Its stage.
	 */
	InsolvencyStage Stage(CompanyID id) const
	{
		return this->court.Get(id).stage;
	}
};

TEST_CASE("Insolvency court - a restructuring settles secured, bank, overdraft, bond and company claims at once", "[corporate]")
{
	TestCourtEconomy economy;
	const CompanyID debtor = economy.Add(0, 600'000, 15'000);
	const CompanyID issuer = economy.Add(2'000'000, 3'000'000, 200'000);
	const CompanyID lender = economy.Add(1'000'000, 1'000'000, 100'000);
	const CompanyID bidder = economy.Add(3'000'000, 1'000'000, 100'000);
	economy.stocks.issuers.Get(issuer).valuation.fair_value = SharePrice{50 * SHARE_PRICE_SCALE};

	/* The debtor holds 4,000 shares of the issuer, pledged to Meridian Capital for its loan. */
	economy.Give(debtor, issuer, 4'000);
	economy.debt.liens.Add(debtor, {CreditorKind::Bank, Lender::MeridianCapital, CompanyID::Invalid()}, {DebtKind::BankLoan, debtor, Lender::MeridianCapital, 0}, {AssetKind::Shares, issuer, 4'000}, economy.context.today);
	economy.Draw(debtor, Lender::MeridianCapital, 300'000);
	economy.Draw(debtor, Lender::UnionCommercial, 200'000);
	economy.IssueBond(debtor, 150'000);
	economy.Lend(lender, debtor, 100'000);
	economy.companies[debtor.base()].crown_loan = 200'000;
	/* It spends everything and more: an overdraft beyond what the Crown's headroom covers. */
	economy.SetCash(debtor, -400'000);
	economy.CheckInvariants();

	/* It may file: it is in distress (the Crown's headroom does not cover its overdraft and what falls due). */
	REQUIRE(economy.court.CheckFiling(debtor, economy.Models(), economy, economy.context) == InsolvencyRefusal::None);
	const RestructuringForecast forecast = economy.court.Forecast(debtor, economy.Models(), economy, economy.context);
	CHECK(forecast.collateral_proceeds > 0);
	CHECK(forecast.plan.owed > 0);

	/* The court opens proceedings (as at a default): the settlement is a month on. */
	economy.Apply(economy.court.OpenRestructuring(debtor, false, economy.Models(), economy, economy.context));
	CHECK(economy.Stage(debtor) == InsolvencyStage::Restructuring);
	CHECK(economy.banks.Get(debtor).record.court == CourtRestriction::Proceedings);
	CHECK(economy.companies[debtor.base()].max_loan == 200'000); // the Crown is frozen where it is
	CHECK(economy.Count(InsolvencyEventKind::ProceedingsOpened) == 1);
	/* Every lien is seized: the collateral is auctioned, a rival bids. */
	REQUIRE(economy.debt.auctions.auctions.size() == 1);
	const Auction lot = economy.debt.auctions.auctions.front();
	REQUIRE(economy.debt.QuoteBid(bidder, lot.id, lot.reserve + 10'000, economy.banks, economy, economy.context) == DebtRefusal::None);
	economy.ApplyDebt(economy.debt.Bid(bidder, lot.id, lot.reserve + 10'000, economy.banks, economy, economy.context));
	/* In proceedings the debtor neither borrows, lends, bids nor repays. */
	CHECK(economy.debt.QuoteBid(debtor, lot.id, lot.reserve, economy.banks, economy, economy.context) == DebtRefusal::CourtOrder);
	CHECK(economy.debt.QuoteLoanRepayment(debtor, economy.debt.loans.loans.front().id, 1'000, economy, economy.context).refusal == DebtRefusal::CourtOrder);
	BankRequest draw;
	draw.company = debtor;
	draw.lender = Lender::CrownSavings;
	draw.action = BankAction::Draw;
	draw.amount = LOAN_INTERVAL;
	draw.accounts = economy.GetAccounts(debtor);
	draw.context = economy.context;
	CHECK(economy.banks.Quote(draw).refusal == BankRefusal::CourtOrder);

	/* The settlement day comes: the auction closes (the bidder wins), then the court settles. */
	const TimerGameEconomy::Date settlement = economy.court.Get(debtor).deadline;
	while (economy.context.today < settlement) economy.Month();
	CHECK(economy.stocks.Get(issuer).holdings[bidder] == ShareCount{4'000});
	CHECK(economy.Stage(debtor) == InsolvencyStage::Probation);
	CHECK(economy.Count(InsolvencyEventKind::Settled) == 1);

	/* Every claim ended. */
	for (const BankFacility &facility : economy.banks.Get(debtor).facilities) CHECK(facility.drawn == 0);
	CHECK(economy.debt.bonds.bonds.empty());
	CHECK(economy.debt.loans.loans.empty());
	CHECK(economy.debt.liens.liens.empty());
	CHECK(economy.companies[debtor.base()].crown_loan == 0);
	CHECK(economy.companies[debtor.base()].cash >= 0);
	/* What remains is one restructured loan and new shares; the founder is diluted. */
	const StockIssuer &stock = economy.stocks.Get(debtor);
	CHECK(stock.total_shares > ShareCount{20'000});
	CHECK(stock.founder_shares == ShareCount{10'000});
	CHECK(stock.holdings[lender] >= ShareCount{0});
	const CreditRecord &record = economy.banks.Get(debtor).record;
	CHECK_FALSE(record.in_arrears);
	CHECK(record.court == CourtRestriction::Probation);
	CHECK(record.grade_ceiling == CreditGrade::CCC);
	CHECK(IsCreditGradeAtLeast(CreditGrade::CCC, record.grade));
	CHECK(economy.companies[debtor.base()].max_loan == GetProbationCrownLine(60'000));
	CHECK(economy.court.Get(debtor).restructured == settlement);
	CHECK(economy.court.Get(debtor).probation_until == CourtTestMonthStart(settlement, INSOLVENCY_PROBATION_MONTHS));
}

TEST_CASE("Insolvency court - a filing is settled at once exactly as its preview showed", "[corporate]")
{
	TestCourtEconomy economy;
	const CompanyID debtor = economy.Add(0, 400'000, 30'000);
	const CompanyID issuer = economy.Add(2'000'000, 3'000'000, 200'000);
	const CompanyID lender = economy.Add(2'000'000, 1'000'000, 100'000);
	economy.stocks.issuers.Get(issuer).valuation.fair_value = SharePrice{50 * SHARE_PRICE_SCALE};
	economy.stocks.issuers.Get(issuer).sentiment.mood = BasisPoints{500};
	economy.Give(debtor, issuer, 6'000);
	/* Secured by a bank (auctioned) and by a lending company that keeps its collateral. */
	economy.debt.liens.Add(debtor, {CreditorKind::Bank, Lender::MeridianCapital, CompanyID::Invalid()}, {DebtKind::BankLoan, debtor, Lender::MeridianCapital, 0}, {AssetKind::Shares, issuer, 3'000}, economy.context.today);
	economy.Draw(debtor, Lender::MeridianCapital, 250'000);
	economy.Draw(debtor, Lender::UnionCommercial, 300'000);
	const uint32_t loan = economy.Lend(lender, debtor, 120'000, {AssetKind::Shares, issuer, 2'000});
	economy.debt.loans.loans.back().keep_collateral = true;
	REQUIRE(economy.debt.loans.Find(loan) != nullptr);
	economy.IssueBond(debtor, 100'000);
	economy.companies[debtor.base()].crown_loan = 300'000;
	economy.SetCash(debtor, -450'000);
	economy.stocks.issuers.Get(debtor).fortune = 80'000;
	economy.injected += 80'000;
	economy.court.RecordFounderDividend(debtor, 60'000);

	REQUIRE(economy.court.CheckFiling(debtor, economy.Models(), economy, economy.context) == InsolvencyRefusal::None);
	const RestructuringForecast forecast = economy.court.Forecast(debtor, economy.Models(), economy, economy.context);
	const ShareCount shares_before = economy.stocks.Get(debtor).total_shares;
	economy.Apply(economy.court.OpenRestructuring(debtor, true, economy.Models(), economy, economy.context));
	CHECK(economy.court.Get(debtor).deadline == economy.context.today);
	economy.Apply(economy.court.Settle(debtor, economy.Models(), economy, economy.context, &forecast));
	REQUIRE(economy.Count(InsolvencyEventKind::Settled) == 1);
	const InsolvencyEvent settled = economy.events.back();
	CHECK(settled.amount == forecast.plan.owed);
	CHECK(settled.paid == forecast.plan.termed);
	CHECK(settled.residual == forecast.plan.converted);
	CHECK(settled.lost == forecast.plan.written_off);
	CHECK(settled.stake_before == forecast.plan.founder_stake_before);
	CHECK(settled.stake_after == forecast.plan.founder_stake_after);
	CHECK(economy.stocks.Get(debtor).total_shares == shares_before + forecast.plan.new_shares);
	CHECK(economy.debt.restructured.GetOwed(debtor) == forecast.plan.termed);
	CHECK(economy.court.Get(debtor).clawed_back == forecast.clawback);
	CHECK(forecast.clawback > 0);
	CHECK(forecast.plan.termed > 0);
	CHECK(forecast.plan.converted > 0);
}

TEST_CASE("Insolvency court - a private company's lending rival takes control through the conversion", "[corporate]")
{
	TestCourtEconomy economy;
	const CompanyID debtor = economy.Add(0, 300'000, -5'000, false);
	const CompanyID rival = economy.Add(5'000'000, 2'000'000, 300'000);
	economy.Lend(rival, debtor, 800'000);
	economy.SetCash(debtor, -10'000);
	REQUIRE_FALSE(economy.stocks.Get(debtor).listed);

	economy.Apply(economy.court.OpenRestructuring(debtor, true, economy.Models(), economy, economy.context));
	/* Nobody may merge a company in proceedings. */
	StockMergerRequest merger;
	merger.acquirer = rival;
	merger.target = debtor;
	merger.target_suspended = true;
	CHECK(economy.stocks.QuoteMerger(merger).refusal == StockRefusal::TradingSuspended);

	economy.Apply(economy.court.Settle(debtor, economy.Models(), economy, economy.context));
	const StockIssuer &stock = economy.stocks.Get(debtor);
	CHECK(stock.listed); // the court lists a private company it gives outside shareholders
	CHECK(HasMergerControl(stock.holdings[rival], stock.total_shares)); // lending to a weak rival is a takeover strategy
	CHECK(GetStakeShare(stock.founder_shares, stock.total_shares) >= BasisPoints{INSOLVENCY_OLD_EQUITY_FLOOR.base() - 1});
	/* On probation the target may be merged by its controller (it is no longer in proceedings). */
	merger.target_suspended = false;
	merger.available_cash = 5'000'000;
	merger.target_fundamentals = economy.GetFundamentals(debtor);
	merger.market_multiple = economy.GetMarketMultiple();
	CHECK(economy.stocks.QuoteMerger(merger).refusal == StockRefusal::None);
}

TEST_CASE("Insolvency court - probation forbids dividends, buybacks, mergers and unsecured borrowing, and ends", "[corporate]")
{
	TestCourtEconomy economy;
	const CompanyID debtor = economy.Add(0, 2'000'000, 120'000);
	const CompanyID other = economy.Add(3'000'000, 2'000'000, 200'000);
	economy.Draw(debtor, Lender::UnionCommercial, 1'000'000);
	economy.SetCash(debtor, -50'000);
	/* Three month-ends in arrears: the court restructures it, then a month later settles. */
	for (int month = 0; month < 6 && economy.Stage(debtor) != InsolvencyStage::Probation; month++) {
		economy.SetCash(debtor, std::min<Money>(economy.companies[debtor.base()].cash, -600'000));
		economy.Month();
	}
	REQUIRE(economy.Stage(debtor) == InsolvencyStage::Probation);
	CHECK(economy.Count(InsolvencyEventKind::ProceedingsOpened) == 1);
	economy.SetCash(debtor, 1'000'000);

	const CompanyAccounts accounts = economy.GetAccounts(debtor);
	BankRequest draw;
	draw.company = debtor;
	draw.lender = Lender::UnionCommercial;
	draw.action = BankAction::Draw;
	draw.amount = 10'000;
	draw.accounts = accounts;
	draw.context = economy.context;
	CHECK(economy.banks.Quote(draw).refusal == BankRefusal::CourtOrder);
	draw.lender = Lender::MeridianCapital;
	CHECK(economy.banks.Quote(draw).refusal == BankRefusal::CourtOrder);
	/* The Crown lends its working line. */
	draw.lender = Lender::CrownSavings;
	CHECK(economy.banks.Quote(draw).refusal != BankRefusal::CourtOrder);

	const CompanyLoanTerms unsecured{50'000, BasisPoints{900}, 12, {}, false};
	CHECK(economy.debt.QuoteLoanProposal(other, debtor, true, unsecured, economy.banks, economy, economy.context).refusal == DebtRefusal::CourtOrder);
	/* Against shares of a third company (never the lender's own: debt_market.cpp CheckSecurity()). */
	const CompanyID third = economy.Add(1'000'000, 1'000'000, 100'000);
	economy.Give(debtor, third, 1'000);
	economy.stocks.issuers.Get(third).valuation.fair_value = SharePrice{100 * SHARE_PRICE_SCALE};
	const CompanyLoanTerms secured{50'000, BasisPoints{900}, 12, {AssetKind::Shares, third, 1'000}, false};
	CHECK(economy.debt.QuoteLoanProposal(other, debtor, true, secured, economy.banks, economy, economy.context).refusal == DebtRefusal::None);
	CHECK(economy.debt.QuoteBondIssue(debtor, 5, 100'000, economy.banks, economy, economy.context).refusal == DebtRefusal::CourtOrder);

	StockCapitalRequest capital;
	capital.company = debtor;
	capital.fundamentals = economy.GetFundamentals(debtor);
	capital.available_cash = 1'000'000;
	capital.market_multiple = economy.GetMarketMultiple();
	capital.court = CourtRestriction::Probation;
	capital.action = StockCapitalAction::SetDividend;
	capital.amount = SHARE_PRICE_SCALE;
	CHECK(economy.stocks.QuoteCapitalAction(capital).refusal == StockRefusal::CourtOrder);
	CHECK(economy.stocks.GetCapitalActionRange(capital).max == 0);
	capital.action = StockCapitalAction::Buyback;
	capital.amount = 10;
	CHECK(economy.stocks.QuoteCapitalAction(capital).refusal == StockRefusal::CourtOrder);
	StockMergerRequest merger;
	merger.acquirer = debtor;
	merger.target = other;
	merger.acquirer_court = CourtRestriction::Probation;
	CHECK(economy.stocks.QuoteMerger(merger).refusal == StockRefusal::CourtOrder);

	/* With a clean record the ceiling rises each year, and the probation ends after three. */
	const TimerGameEconomy::Date until = economy.court.Get(debtor).probation_until;
	bool saw_b = false;
	while (economy.context.today < until) {
		economy.Month();
		saw_b |= economy.banks.Get(debtor).record.grade_ceiling == CreditGrade::B;
	}
	CHECK(saw_b);
	CHECK(economy.Stage(debtor) == InsolvencyStage::None);
	CHECK(economy.Count(InsolvencyEventKind::ProbationEnded) == 1);
	CHECK(economy.banks.Get(debtor).record.court == CourtRestriction::None);
	CHECK(economy.banks.Get(debtor).record.grade_ceiling == CreditGrade::End);
	CHECK(economy.companies[debtor.base()].max_loan == COMPANY_MAX_LOAN_DEFAULT); // the Crown lends as before
	/* Once per decade: not yet. */
	CHECK_FALSE(economy.court.MayRestructure(debtor, economy.context));
	CHECK(economy.court.CheckFiling(debtor, economy.Models(), economy, economy.context) == InsolvencyRefusal::RestructuredRecently);
}

TEST_CASE("Insolvency court - a default on probation is liquidation; a lender and the founder feel it", "[corporate]")
{
	TestCourtEconomy economy;
	const CompanyID debtor = economy.Add(0, 400'000, 30'000);
	const CompanyID lender = economy.Add(2'000'000, 2'000'000, 200'000);
	const CompanyID bidder_a = economy.Add(4'000'000, 2'000'000, 200'000);
	const CompanyID bidder_b = economy.Add(4'000'000, 2'000'000, 200'000);
	const CompanyID issuer = economy.Add(2'000'000, 2'000'000, 200'000);
	economy.stocks.issuers.Get(issuer).valuation.fair_value = SharePrice{40 * SHARE_PRICE_SCALE};
	economy.Draw(debtor, Lender::UnionCommercial, 300'000);
	economy.SetCash(debtor, 0);

	/* Restructured once. */
	economy.Apply(economy.court.OpenRestructuring(debtor, true, economy.Models(), economy, economy.context));
	economy.Apply(economy.court.Settle(debtor, economy.Models(), economy, economy.context));
	REQUIRE(economy.Stage(debtor) == InsolvencyStage::Probation);

	/* On probation it borrows from a rival against nothing it may (it holds shares now), then fails again. */
	economy.Give(debtor, issuer, 3'000);
	economy.Lend(lender, debtor, 200'000);
	int months = 0;
	while (economy.Stage(debtor) != InsolvencyStage::Liquidation && months++ < 12) {
		economy.SetCash(debtor, std::min<Money>(economy.companies[debtor.base()].cash, -400'000));
		economy.Month();
	}
	REQUIRE(economy.Stage(debtor) == InsolvencyStage::Liquidation);
	CHECK(economy.Count(InsolvencyEventKind::LiquidationOpened) == 1);
	CHECK(economy.banks.Get(debtor).record.court == CourtRestriction::Proceedings);
	CHECK(economy.court.Get(debtor).sale_price > 0);
	economy.SetCash(debtor, 0);

	/* Nobody buys it whole: its shareholding is auctioned and contested. */
	while (economy.court.Get(debtor).phase == LiquidationPhase::Sale) economy.Month();
	REQUIRE(economy.debt.auctions.auctions.size() == 1);
	const Auction lot = economy.debt.auctions.auctions.front();
	CHECK(lot.reason == AuctionReason::Liquidation);
	economy.ApplyDebt(economy.debt.Bid(bidder_a, lot.id, lot.reserve, economy.banks, economy, economy.context));
	economy.ApplyDebt(economy.debt.Bid(bidder_b, lot.id, lot.reserve + 5'000, economy.banks, economy, economy.context));
	economy.Month();
	CHECK(economy.companies[debtor.base()].removed);
	CHECK(economy.stocks.Get(issuer).holdings[bidder_b] == ShareCount{3'000});
	CHECK(economy.Count(InsolvencyEventKind::Dissolved) == 1);
	/* The estate paid the senior creditors first; the junior lender lost what it lent. */
	const InsolvencyEvent dissolved = economy.events.back();
	CHECK(dissolved.kind == InsolvencyEventKind::Dissolved);
	CHECK(dissolved.lost > 0);
	CHECK(dissolved.residual == 0);
	CHECK(economy.debt.restructured.loans.empty());
	CHECK(economy.debt.loans.loans.empty()); // the lender's loan ended with what the estate paid it
}

TEST_CASE("Insolvency court - a sale of the whole company pays the creditors, then every shareholder", "[corporate]")
{
	TestCourtEconomy economy;
	const CompanyID target = economy.Add(0, 1'500'000, 60'000);
	const CompanyID buyer = economy.Add(5'000'000, 2'000'000, 200'000);
	const CompanyID lender = economy.Add(2'000'000, 2'000'000, 200'000);
	economy.Give(buyer, target, 4'000); // the buyer holds 20 % already
	economy.Draw(target, Lender::UnionCommercial, 400'000);
	economy.Lend(lender, target, 300'000);
	economy.SetCash(target, 50'000);
	economy.Apply(economy.court.OpenLiquidation(target, economy.Models(), economy, economy.context));
	const Money price = economy.court.Get(target).sale_price;
	REQUIRE(price > 700'000);
	const Money fortune_before = economy.stocks.Get(target).fortune;
	const Money buyer_before = economy.companies[buyer.base()].cash;
	const Money lender_before = economy.companies[lender.base()].cash;

	economy.Apply(economy.court.SellCompany(target, buyer, price, economy.Models(), economy, economy.context));
	/* Every creditor paid in full: the price exceeds the debts. */
	CHECK(economy.companies[lender.base()].cash == lender_before + 300'000);
	CHECK(economy.banks.Get(target).facilities[to_underlying(Lender::UnionCommercial)].drawn == 0);
	CHECK(economy.debt.loans.loans.empty());
	/* The residual went to every share alike: the founder half, the buyer a fifth, the public the rest. */
	const InsolvencyEvent sold = economy.events.back();
	CHECK(sold.kind == InsolvencyEventKind::Sold);
	CHECK(sold.residual > 0);
	CHECK(sold.residual == price + 50'000 - 700'000);
	const Money founder_part = economy.stocks.Get(target).fortune - fortune_before;
	CHECK(founder_part == sold.residual / 2);
	CHECK(economy.companies[buyer.base()].cash - buyer_before == -price + sold.residual / 5);
	CHECK(economy.companies[target.base()].cash == 0);
	economy.Remove(target, buyer);
}

TEST_CASE("Insolvency court - abuse: a solvent company gains nothing by defaulting", "[corporate]")
{
	TestCourtEconomy economy;
	const CompanyID debtor = economy.Add(0, 3'000'000, 0);
	economy.Draw(debtor, Lender::MeridianCapital, 1'000'000);
	economy.SetCash(debtor, 0); // it spent the loan on vehicles; it earns nothing it would pay out
	/* It is solvent: its equity is positive. Healthy, it may not even file... */
	const Money equity = economy.court.GetEquity(debtor, economy.Models(), economy);
	REQUIRE(equity > 0);
	CHECK(economy.court.CheckFiling(debtor, economy.Models(), economy, economy.context) == InsolvencyRefusal::NotInDistress);

	/* ...so it stops paying (it keeps its cash at zero) until the court takes it. */
	const StockIssuer before = economy.stocks.Get(debtor);
	const Money founder_value_before = MulDivSaturating(static_cast<int64_t>(equity), before.founder_shares.base(), before.total_shares.base(), Rounding::Down);
	for (int month = 0; month < 6 && economy.Stage(debtor) != InsolvencyStage::Probation; month++) {
		economy.SetCash(debtor, 0);
		economy.Month();
	}
	REQUIRE(economy.Stage(debtor) == InsolvencyStage::Probation);
	const InsolvencyEvent settled = economy.events.back();
	CHECK(settled.lost == 0); // the bank lost nothing: it was paid in debt and shares worth what was cancelled
	const StockIssuer &after = economy.stocks.Get(debtor);
	const Money equity_after = economy.court.GetEquity(debtor, economy.Models(), economy);
	const Money founder_value_after = MulDivSaturating(static_cast<int64_t>(equity_after), after.founder_shares.base(), after.total_shares.base(), Rounding::Down);
	/* The founder's value did not rise (it fell by the interest of the arrears months); its control fell. */
	CHECK(founder_value_after <= founder_value_before);
	CHECK(GetStakeShare(after.founder_shares, after.total_shares) < GetStakeShare(before.founder_shares, before.total_shares));
}

TEST_CASE("Insolvency court - abuse: a friendly junior creditor captures nothing while seniors lose", "[corporate]")
{
	TestCourtEconomy economy;
	const CompanyID debtor = economy.Add(0, 200'000, -10'000);
	const CompanyID friend_company = economy.Add(2'000'000, 2'000'000, 200'000);
	economy.Draw(debtor, Lender::UnionCommercial, 500'000);
	economy.Lend(friend_company, debtor, 300'000);
	economy.SetCash(debtor, -20'000);
	economy.Apply(economy.court.OpenRestructuring(debtor, true, economy.Models(), economy, economy.context));
	economy.Apply(economy.court.Settle(debtor, economy.Models(), economy, economy.context));
	const StockIssuer &stock = economy.stocks.Get(debtor);
	CHECK(stock.holdings[friend_company] == ShareCount{0}); // the bank's shares go to the public float
	CHECK(stock.public_shares > ShareCount{10'000});
	CHECK(economy.debt.restructured.GetOwed(debtor) == 0); // no capacity: nothing termed out
}

TEST_CASE("Insolvency court - abuse: dividends banked before a default are taken back", "[corporate]")
{
	TestCourtEconomy economy;
	const CompanyID debtor = economy.Add(0, 100'000, 0);
	economy.Draw(debtor, Lender::UnionCommercial, 600'000);
	economy.SetCash(debtor, -10'000);
	/* The founder banked 250k of dividends this year: its fortune holds them. */
	economy.stocks.issuers.Get(debtor).fortune = 250'000;
	economy.injected += 250'000;
	economy.court.RecordFounderDividend(debtor, 150'000);
	economy.court.StartQuarter();
	economy.court.RecordFounderDividend(debtor, 100'000);
	const Money equity = economy.court.GetEquity(debtor, economy.Models(), economy);
	REQUIRE(equity < -250'000);
	CHECK(economy.court.GetClawback(debtor, economy.Models(), economy) == 250'000);
	economy.Apply(economy.court.OpenRestructuring(debtor, true, economy.Models(), economy, economy.context));
	CHECK(economy.stocks.Get(debtor).fortune == 0);
	CHECK(economy.Count(InsolvencyEventKind::ClawedBack) == 1);
	CHECK(economy.court.Get(debtor).clawed_back == 250'000);
	/* A year later the dividends are out of reach. */
	TestCourtEconomy later;
	const CompanyID other = later.Add(0, 100'000, 0);
	later.court.RecordFounderDividend(other, 150'000);
	for (size_t quarter = 0; quarter < INSOLVENCY_CLAWBACK_QUARTERS; quarter++) later.court.StartQuarter();
	later.stocks.issuers.Get(other).fortune = 150'000;
	CHECK(later.court.GetClawback(other, later.Models(), later) == 0);
}

TEST_CASE("Insolvency court - abuse: no rival can put a healthy company into the court", "[corporate]")
{
	TestCourtEconomy economy;
	const CompanyID healthy = economy.Add(2'000'000, 2'000'000, 200'000);
	const CompanyID rival = economy.Add(2'000'000, 2'000'000, 200'000);
	economy.Lend(rival, healthy, 100'000);
	/* The healthy company may not file (and only a company files for itself: the command acts for the current company). */
	CHECK(economy.court.CheckFiling(healthy, economy.Models(), economy, economy.context) == InsolvencyRefusal::NotInDistress);
	/* Months pass: it pays its lender, it is never in arrears, the court never sees it. */
	for (int month = 0; month < 12; month++) economy.Month();
	CHECK(economy.Stage(healthy) == InsolvencyStage::None);
	CHECK_FALSE(economy.banks.Get(healthy).record.in_arrears);
}

TEST_CASE("Insolvency court - removal paths: a lender's loans pass to the public, an estate pays out, seized shares' dividends pay the creditor", "[corporate]")
{
	TestCourtEconomy economy;
	const CompanyID lender = economy.Add(1'000'000, 500'000, 50'000);
	const CompanyID borrower = economy.Add(1'000'000, 2'000'000, 200'000);
	const CompanyID issuer = economy.Add(2'000'000, 2'000'000, 200'000);
	economy.stocks.issuers.Get(issuer).valuation.fair_value = SharePrice{30 * SHARE_PRICE_SCALE};
	const uint32_t loan = economy.Lend(lender, borrower, 300'000);

	/* The lender is removed (a server deletes it, say): it is dissolved first; its loan is sold to the public for its value. */
	const Money lender_cash = economy.companies[lender.base()].cash;
	economy.Apply(economy.court.Dissolve(lender, economy.Models(), economy, economy.context));
	const InsolvencyEvent dissolved = economy.events.back();
	CHECK(dissolved.kind == InsolvencyEventKind::Dissolved);
	CHECK(dissolved.amount == lender_cash + 300'000); // its cash and the loan's value, the borrower being sound
	CHECK(dissolved.lost == 0);
	CHECK(dissolved.residual == dissolved.amount); // no debts: all to the founder
	economy.Remove(lender);
	REQUIRE(economy.debt.loans.Find(loan) != nullptr);
	CHECK(economy.debt.loans.Find(loan)->IsHeldByPublic());
	CHECK(economy.debt.GetDebt(borrower) == 300'000); // the borrower keeps owing: a lender's end forgives nothing
	/* It goes on paying, to the public. */
	const Money outside_before = economy.outside;
	economy.Month();
	CHECK(economy.outside > outside_before);

	/* Seized shares: their dividend goes to the creditor while the auction runs. */
	const CompanyID defaulter = economy.Add(0, 100'000, 0);
	economy.Give(defaulter, issuer, 5'000);
	const uint32_t lien = economy.debt.liens.Add(defaulter, {CreditorKind::Bank, Lender::MeridianCapital, CompanyID::Invalid()}, {DebtKind::BankLoan, defaulter, Lender::MeridianCapital, 0}, {AssetKind::Shares, issuer, 5'000}, economy.context.today);
	economy.Draw(defaulter, Lender::MeridianCapital, 200'000);
	InsolvencySettlement seizure;
	economy.debt.SeizeAllLiens(defaulter, economy.banks, economy, economy.context, seizure.debt);
	economy.Apply(seizure);
	REQUIRE(economy.debt.liens.Find(lien)->state == LienState::Seized);
	economy.stocks.issuers.Get(issuer).dividend_per_share = SharePrice{2 * SHARE_PRICE_SCALE};
	economy.stocks.issuers.Get(issuer).retained_earnings = 10'000'000;
	const DividendResult result = economy.stocks.PayDividend(issuer, 10'000'000, false);
	REQUIRE(result.paid);
	economy.ApplyStock(result.settlement);
	const Money owed_before = economy.banks.Get(defaulter).facilities[to_underlying(Lender::MeridianCapital)].drawn;
	InsolvencySettlement dividends;
	dividends.debt = economy.debt.ApplySeizedDividends(issuer, SharePrice{2 * SHARE_PRICE_SCALE}, economy.banks);
	economy.Apply(dividends);
	CHECK(economy.banks.Get(defaulter).facilities[to_underlying(Lender::MeridianCapital)].drawn == owed_before - 10'000);
}

TEST_CASE("Insolvency court - a merger carries a restructured loan to the acquirer, not the probation", "[corporate]")
{
	TestCourtEconomy economy;
	const CompanyID debtor = economy.Add(0, 2'000'000, 150'000);
	const CompanyID acquirer = economy.Add(5'000'000, 2'000'000, 200'000);
	economy.Draw(debtor, Lender::UnionCommercial, 1'000'000);
	economy.SetCash(debtor, -10'000);
	economy.Apply(economy.court.OpenRestructuring(debtor, true, economy.Models(), economy, economy.context));
	economy.Apply(economy.court.Settle(debtor, economy.Models(), economy, economy.context));
	REQUIRE_FALSE(economy.debt.restructured.loans.empty());
	const Money owed = economy.debt.restructured.GetOwed(debtor);
	InsolvencySettlement merger;
	merger.debt = economy.debt.TransferCompany(debtor, acquirer);
	economy.Apply(merger);
	CHECK(economy.debt.restructured.GetOwed(acquirer) == owed);
	CHECK(economy.debt.restructured.GetOwed(debtor) == 0);
	CHECK(economy.Stage(acquirer) == InsolvencyStage::None);
}

TEST_CASE("Insolvency court - a lending company's share of a restructured loan stays on its balance sheet", "[corporate]")
{
	TestCourtEconomy economy;
	const CompanyID debtor = economy.Add(0, 2'000'000, 150'000);
	const CompanyID lender = economy.Add(2'000'000, 1'000'000, 100'000);
	economy.Lend(lender, debtor, 400'000);
	economy.SetCash(debtor, -10'000);
	const Money before = economy.debt.GetReceivablesValue(lender, economy.banks, economy.assets);
	REQUIRE(before > 0);
	economy.Apply(economy.court.OpenRestructuring(debtor, true, economy.Models(), economy, economy.context));
	economy.Apply(economy.court.Settle(debtor, economy.Models(), economy, economy.context));
	REQUIRE(economy.debt.restructured.loans.size() == 1);
	Money termed = 0;
	for (const RestructuredShare &share : economy.debt.restructured.loans.front().shares) {
		if (share.creditor.kind == CreditorKind::Company && share.creditor.company == lender) termed += share.principal;
	}
	REQUIRE(termed > 0);
	/* The loan ended, but the part termed out is still owed to the lender: it is worth what the debtor's grade lets it recover, as a loan is. */
	CHECK(economy.debt.loans.loans.empty());
	const CreditGrade grade = economy.banks.Get(debtor).record.grade;
	CHECK(economy.debt.GetReceivablesValue(lender, economy.banks, economy.assets) == GetCompanyLoanValue(termed, grade, 0));
}

TEST_CASE("Insolvency court - a restructured loan is served after its holiday and repaid early", "[corporate]")
{
	TestCourtEconomy economy;
	const CompanyID debtor = economy.Add(0, 2'000'000, 150'000);
	economy.Draw(debtor, Lender::UnionCommercial, 1'000'000);
	economy.SetCash(debtor, -10'000);
	economy.Apply(economy.court.OpenRestructuring(debtor, true, economy.Models(), economy, economy.context));
	economy.Apply(economy.court.Settle(debtor, economy.Models(), economy, economy.context));
	REQUIRE(economy.debt.restructured.loans.size() == 1);
	const RestructuredLoan loan = economy.debt.restructured.loans.front();
	const Money owed = loan.GetPrincipal();
	REQUIRE(owed > 0);
	/* During the holiday no principal is due, but the interest is: the creditors' money is not free for a year. */
	economy.SetCash(debtor, 1'000'000);
	const Money profit = economy.companies[debtor.base()].quarterly_profit;
	economy.companies[debtor.base()].quarterly_profit = 0;
	while (economy.context.today < CourtTestMonthStart(loan.first_payment, 0) - 1) {
		const Money cash_before = economy.companies[debtor.base()].cash;
		economy.Month();
		if (economy.context.today >= loan.first_payment) break;
		CHECK(economy.debt.restructured.GetOwed(debtor) == owed);
		CHECK(economy.debt.restructured.GetArrears(debtor) == 0);
		CHECK(cash_before - economy.companies[debtor.base()].cash == GetMonthlyInterest(owed, loan.rate));
	}
	economy.companies[debtor.base()].quarterly_profit = profit;
	/* Then it is served: the principal falls. */
	for (int month = 0; month < 3; month++) economy.Month();
	CHECK(economy.debt.restructured.GetOwed(debtor) < owed);
	CHECK(economy.debt.restructured.GetArrears(debtor) == 0);
	/* Early repayment of the rest. */
	const Money rest = economy.debt.restructured.GetOwed(debtor);
	economy.SetCash(debtor, rest + 100'000);
	REQUIRE(economy.debt.QuoteRestructuredRepayment(debtor, loan.id, rest, economy.banks, economy).IsAllowed());
	InsolvencySettlement repayment;
	repayment.debt = economy.debt.RepayRestructured(debtor, loan.id, rest, economy.banks, economy, economy.context);
	economy.Apply(repayment);
	CHECK(economy.debt.restructured.loans.empty());
}

TEST_CASE("Insolvency court - trivial arrears are collected instead of becoming a default; material ones default", "[corporate]")
{
	TestCourtEconomy economy;
	const CompanyID small = economy.Add(0, 400'000, 0);
	const CompanyID large = economy.Add(0, 400'000, 0);
	/* Both have no cash: every month's interest is missed. A few pounds for one, thousands for the other. */
	economy.Draw(small, Lender::UnionCommercial, 10'000);
	economy.Draw(large, Lender::UnionCommercial, 300'000);
	economy.SetCash(small, 0);
	economy.SetCash(large, 0);
	REQUIRE(GetMaterialArrearsThreshold(economy.GetAccounts(small)) == Money{CREDIT_MATERIAL_ARREARS_FLOOR});
	for (int month = 0; month < 8; month++) economy.Month();
	/* The small one was in arrears, but each time its grace was up the trivial sum was collected into the
	 * overdraft (the Crown's headroom covers it): it never defaulted and was never before the court. */
	CHECK(economy.Stage(small) == InsolvencyStage::None);
	CHECK(economy.banks.Get(small).record.arrears_months < CREDIT_DEFAULT_GRACE_MONTHS);
	CHECK(economy.companies[small.base()].cash < 0);
	/* The large one defaulted after its grace and went before the court. */
	CHECK(economy.Stage(large) != InsolvencyStage::None);
	CHECK(economy.Count(InsolvencyEventKind::ProceedingsOpened) == 1);
}

TEST_CASE("Insolvency court - the stay: before the court nothing accrues or is collected, and the settlement is the one shown at the opening", "[corporate]")
{
	TestCourtEconomy economy;
	const CompanyID debtor = economy.Add(0, 600'000, 0);
	const CompanyID lender = economy.Add(2'000'000, 2'000'000, 0);
	economy.Draw(debtor, Lender::UnionCommercial, 200'000);
	economy.Draw(debtor, Lender::MeridianCapital, 150'000);
	economy.IssueBond(debtor, 100'000);
	economy.Lend(lender, debtor, 80'000);
	economy.SetCash(debtor, 0);

	/* The court opens proceedings at the default; the settlement comes on the first of a month at least four weeks on. */
	economy.Apply(economy.court.OpenRestructuring(debtor, false, economy.Models(), economy, economy.context));
	REQUIRE(economy.banks.Get(debtor).record.court == CourtRestriction::Proceedings);
	const RestructuringForecast opening = economy.court.Forecast(debtor, economy.Models(), economy, economy.context);
	const Money union_drawn = economy.banks.Get(debtor).facilities[to_underlying(Lender::UnionCommercial)].drawn;
	const Money meridian_drawn = economy.banks.Get(debtor).facilities[to_underlying(Lender::MeridianCapital)].drawn;
	const Money loan_owed = economy.debt.loans.GetOwed(debtor);
	const Money bond_debt = economy.debt.bonds.GetDebt(debtor);
	const ShareCount shares_before = economy.stocks.Get(debtor).total_shares;
	const Money lender_cash = economy.companies[lender.base()].cash;

	/* A month passes before the settlement: no creditor charges, collects or accrues anything meanwhile. */
	REQUIRE(economy.court.Get(debtor).deadline > economy.context.today);
	while (economy.Stage(debtor) == InsolvencyStage::Restructuring) {
		const TimerGameEconomy::Date next = CourtTestMonthStart(economy.context.today, 1);
		if (next >= economy.court.Get(debtor).deadline) {
			/* Look at the claims on the settlement day, after its (stayed) debt service and before the court settles. */
			const RestructuringForecast eve = economy.court.Forecast(debtor, economy.Models(), economy, economy.context);
			CHECK(eve.plan.owed == opening.plan.owed);
		}
		economy.Month();
	}
	CHECK(economy.companies[lender.base()].cash == lender_cash);
	REQUIRE(economy.Stage(debtor) == InsolvencyStage::Probation);
	CHECK(union_drawn + meridian_drawn + loan_owed + bond_debt == opening.plan.owed);
	/* The settlement made is the settlement shown at the opening. */
	CHECK(economy.debt.restructured.GetOwed(debtor) == opening.plan.termed);
	CHECK(economy.stocks.Get(debtor).total_shares - shares_before == opening.plan.new_shares);
}
