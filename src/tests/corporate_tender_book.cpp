/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_tender_book.cpp Scenario tests of the book of tender offers with the stock exchange's,
 * the banks' and the debt market's models in a small test economy: a leveraged offer that succeeds
 * (pro rata, the financing kept against the shares bought, the rest repaid, every pound and share
 * conserved across bidder, public, holders, bank and fees), one that fails on its condition (the cost, the
 * wait), a contest won by a white knight, the bidding war's rules and its end, every defence during an
 * offer, the leveraged buy-out through a merger, the bank that cannot strand a bid, the ends of offers, and
 * every abuse of the brief.
 */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../corporate/credit_calc.h"
#include "../corporate/pledge_shares.h"
#include "../corporate/tender_book.h"

#include "../safeguards.h"

/**
 * The calendar of the tests.
 * @param date The date.
 * @param months Months ahead.
 * @return The first day of that month.
 */
static TimerGameEconomy::Date TenderTestMonthStart(TimerGameEconomy::Date date, uint months)
{
	const TimerGameEconomy::YearMonthDay ymd = TimerGameEconomy::ConvertDateToYMD(date);
	const uint month = ymd.month + months;
	return TimerGameEconomy::ConvertYMDToDate(ymd.year + static_cast<int32_t>(month / 12), static_cast<TimerGameEconomy::Month>(month % 12), 1);
}

/**
 * Make a price from pounds and pence.
 * @param pence The price in pence.
 * @return The price.
 */
static SharePrice Pence(int64_t pence)
{
	return SharePrice{pence * (SHARE_PRICE_SCALE / 100)};
}

/** A company of the test economy. */
struct TestTenderCompany {
	Money cash = 0; ///< Cash at hand.
	Money vehicles = 0; ///< Vehicles at sale value.
	Money quarterly_profit = 0; ///< Profit of every past quarter.
	bool removed = false; ///< Whether the company was merged away.
};

/** The random number for which the public's deviation at a close is zero. */
static constexpr uint32_t TENDER_TEST_NO_NOISE = 0x8000'0000;

/** The test economy: the four models, the companies, and the bookkeeping that checks them. */
class TestTenderEconomy : public DebtEnvironment {
public:
	CreditMarket banks; ///< The banks.
	DebtMarket debt; ///< The debt market.
	StockMarket stocks; ///< The stock exchange.
	TenderBook book; ///< The book under test.
	ShareAssets shares{stocks}; ///< Shares as pledgeable assets.
	PledgeAssets assets; ///< The classes of assets.
	std::vector<TestTenderCompany> companies; ///< The companies; the index is the CompanyID.
	CreditContext context; ///< Climate, date and calendar.
	Money outside = 0; ///< What the banks, the public and the fees received from the companies, net.
	Money injected = 0; ///< Money the test put into the economy.
	uint32_t close_random = TENDER_TEST_NO_NOISE; ///< The random number the closes use.
	std::vector<TenderEvent> events; ///< Every event so far.

	/** Start the economy on 1 January 2000 at a base rate of 5 %. */
	TestTenderEconomy()
	{
		this->assets.Set(AssetKind::Shares, &this->shares);
		this->context.base_rate = BasisPoints{500};
		this->context.interest_setting = 2;
		this->context.today = TimerGameEconomy::ConvertYMDToDate(TimerGameEconomy::Year{2000}, 0, 1);
		this->context.days_in_month = 31;
		this->context.month_start = TenderTestMonthStart;
	}

	/**
	 * Found a company with three years of steady profits, listed with a public float at ten pounds a share, and rate it.
	 * @param cash Its cash.
	 * @param vehicles Its vehicles.
	 * @param quarterly_profit Its profit every quarter.
	 * @param public_shares Its public float besides the founder's 10,000 shares.
	 * @return Its ID.
	 */
	CompanyID Add(Money cash, Money vehicles, Money quarterly_profit, int64_t public_shares = 15'000)
	{
		const CompanyID id{static_cast<CompanyID::BaseType>(this->companies.size())};
		this->companies.push_back({cash, vehicles, quarterly_profit});
		this->injected += cash;
		this->banks.AddCompany(id);
		this->stocks.AddCompany(id);
		StockIssuer &issuer = this->stocks.issuers.Get(id);
		if (public_shares > 0) {
			issuer.listed = true;
			issuer.public_shares = ShareCount{public_shares};
			issuer.total_shares = issuer.founder_shares + issuer.public_shares;
		}
		issuer.valuation.fair_value = Pence(1'000);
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

	bool IsCompany(CompanyID company) const override { return company < this->companies.size() && !this->companies[company.base()].removed && this->banks.HasCompany(company); }
	bool IsListed(CompanyID company) const override { return this->stocks.HasCompany(company) && this->stocks.Get(company).listed; }
	Money GetAvailableCash(CompanyID company) const override { return this->companies[company.base()].cash - this->book.GetEscrow(company); }
	const PledgeAssets &GetAssets() const override { return this->assets; }
	CourtRestriction GetCourt(CompanyID company) const override { return this->banks.HasCompany(company) ? this->banks.Get(company).record.court : CourtRestriction::None; }

	/**
	 * Get a company's figures as the shell would gather them: the escrow stays in its cash but not in
	 * what it may spend, and the banks count the shares its offers will buy.
	 * @param company The company.
	 * @return The figures, the debt market's part included.
	 */
	CompanyAccounts GetAccounts(CompanyID company) const override
	{
		const TestTenderCompany &c = this->companies[company.base()];
		CompanyAccounts accounts;
		accounts.cash = c.cash;
		accounts.available_cash = c.cash - this->book.GetEscrow(company);
		accounts.vehicles = c.vehicles;
		accounts.shareholdings = this->stocks.GetHoldingsFairValue(company);
		accounts.quarters = 12;
		accounts.quarterly_profit.fill(c.quarterly_profit);
		accounts.quarterly_costs = 50'000;
		accounts.crown_limit = 500'000;
		accounts.committed_collateral = this->book.GetCommittedCollateral(company);
		this->debt.FillAccounts(company, accounts, this->banks, this->assets);
		return accounts;
	}

	/**
	 * Get a company's fundamentals as the stock exchange would gather them.
	 * @param company The company.
	 * @return The fundamentals.
	 */
	CompanyFundamentals GetFundamentals(CompanyID company) const
	{
		const TestTenderCompany &c = this->companies[company.base()];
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
	 * Get the models for the book.
	 * @return The models.
	 */
	TenderModels Models()
	{
		return {this->stocks, this->banks, this->debt};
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
	 * Book a settlement as the shells do, and check everything.
	 * @param settlement The settlement.
	 */
	void Apply(const TenderSettlement &settlement)
	{
		for (const BankCashFlow &flow : settlement.debt.bank.flows) {
			this->companies[flow.company.base()].cash += flow.amount;
			this->outside -= flow.amount;
		}
		for (const DebtCashFlow &flow : settlement.debt.flows) {
			if (flow.party == DebtParty::Company) {
				this->companies[flow.company.base()].cash += flow.amount;
			} else {
				this->outside += flow.amount;
			}
		}
		for (const AssetTransfer &transfer : settlement.debt.transfers) {
			REQUIRE(transfer.asset.kind == AssetKind::Shares);
			this->stocks.TransferShares(transfer.asset.issuer, transfer.from, transfer.to, ShareCount{transfer.asset.quantity});
		}
		Money stock_sum = 0;
		for (const StockCashFlow &flow : settlement.stock.flows) {
			stock_sum += flow.amount;
			if (flow.party == StockParty::Company) {
				this->companies[flow.company.base()].cash += flow.amount;
			} else if (flow.party != StockParty::Founder) {
				this->outside += flow.amount;
			}
		}
		/* The bidder pays the sellers what they receive, to the pound. */
		CHECK(stock_sum == 0);
		Money tender_sum = 0;
		for (const TenderCashFlow &flow : settlement.flows) {
			tender_sum += flow.amount;
			if (flow.party == TenderParty::Company) {
				this->companies[flow.company.base()].cash += flow.amount;
			} else {
				this->outside += flow.amount;
			}
		}
		CHECK(tender_sum == 0);
		this->events.insert(this->events.end(), settlement.events.begin(), settlement.events.end());
		this->CheckInvariants();
	}

	/** Check every model's invariants and that no money was created or destroyed. */
	void CheckInvariants() const
	{
		for (const std::optional<std::string> &problem : {this->book.FindInconsistency(), this->debt.FindInconsistency(), this->banks.FindInconsistency(), this->stocks.FindInconsistency()}) {
			INFO("inconsistent: " << problem.value_or("none"));
			REQUIRE_FALSE(problem.has_value());
		}
		CHECK(this->Total() == this->injected);
	}

	/**
	 * Quote an action.
	 * @param request The action.
	 * @return The quote.
	 */
	TenderQuote Quote(const TenderRequest &request)
	{
		return this->book.Quote(request, this->Models(), *this, this->context);
	}

	/**
	 * Execute an allowed action and book it.
	 * @param request The action.
	 * @return The settlement.
	 */
	TenderSettlement Execute(const TenderRequest &request)
	{
		REQUIRE(this->Quote(request).IsAllowed());
		TenderModels models = this->Models();
		const TenderSettlement settlement = this->book.Execute(request, models, *this, this->context);
		this->Apply(settlement);
		return settlement;
	}

	/**
	 * Make a launch.
	 * @param bidder The bidder.
	 * @param target The target.
	 * @param price The price.
	 * @param shares The shares sought.
	 * @param condition The condition.
	 * @param lender The bank that finances it.
	 * @param borrow What it borrows.
	 * @return The request.
	 */
	static TenderRequest Launch(CompanyID bidder, CompanyID target, SharePrice price, int64_t shares, BasisPoints condition, Lender lender = Lender::End, Money borrow = 0)
	{
		TenderRequest request;
		request.action = TenderAction::Launch;
		request.actor = bidder;
		request.target = target;
		request.price = price;
		request.shares = ShareCount{shares};
		request.condition = condition;
		request.lender = lender;
		request.borrow = borrow;
		return request;
	}

	/**
	 * Make another action on an open offer.
	 * @param action The action.
	 * @param actor The acting company.
	 * @param offer The offer.
	 * @param shares Shares (tender, raise).
	 * @param price Price (raise).
	 * @param condition Condition (raise).
	 * @return The request.
	 */
	static TenderRequest On(TenderAction action, CompanyID actor, uint32_t offer, int64_t shares = 0, SharePrice price = SharePrice{0}, BasisPoints condition = BASIS_POINTS_NONE)
	{
		TenderRequest request;
		request.action = action;
		request.actor = actor;
		request.offer = offer;
		request.shares = ShareCount{shares};
		request.price = price;
		request.condition = condition;
		return request;
	}

	/** Play a month: accruals and the market's daily reaction, every company's debt service, then the closes due and the waiting periods. */
	void Month()
	{
		const TimerGameEconomy::Date next = TenderTestMonthStart(this->context.today, 1);
		const uint days = static_cast<uint>((next - this->context.today).base());
		TenderModels models = this->Models();
		for (uint day = 0; day < days; day++) {
			for (size_t i = 0; i < this->companies.size(); i++) {
				const CompanyID id{static_cast<CompanyID::BaseType>(i)};
				if (this->companies[i].removed) continue;
				this->banks.AccrueDay(id, 0, std::max<Money>(-this->GetAvailableCash(id), 0));
			}
			this->debt.AccrueDay(this->banks);
			for (const TenderOffer &offer : this->book.offers) this->book.UpdateBidSupport(offer.target, models);
		}
		this->context.today = next;
		const bool new_quarter = TimerGameEconomy::ConvertDateToYMD(next).month % 3 == 0;
		for (size_t i = 0; i < this->companies.size(); i++) {
			const CompanyID id{static_cast<CompanyID::BaseType>(i)};
			if (this->companies[i].removed || !this->banks.HasCompany(id)) continue;
			TenderSettlement wrapper;
			wrapper.debt = this->debt.RunMonth(id, this->GetAccounts(id), this->banks, this->assets, this->context, days, new_quarter);
			this->Apply(wrapper);
		}
		for (CompanyID target : this->book.GetTargetsDue(this->context.today)) this->Apply(this->book.Close(target, this->close_random, models, *this, this->context));
		this->book.ExpireCooldowns(this->context.today);
	}

	/**
	 * Play months until no offer is open.
	 * @param limit The most months to play.
	 */
	void UntilClosed(int limit = 12)
	{
		for (int month = 0; month < limit && !this->book.offers.empty(); month++) this->Month();
		REQUIRE(this->book.offers.empty());
	}

	/**
	 * Count the events of a kind so far.
	 * @param kind The kind.
	 * @return The number.
	 */
	size_t Count(TenderEventKind kind) const
	{
		return static_cast<size_t>(std::ranges::count(this->events, kind, &TenderEvent::kind));
	}

	/**
	 * Find the last event of a kind.
	 * @param kind The kind.
	 * @return The event.
	 */
	const TenderEvent &Last(TenderEventKind kind) const
	{
		auto it = std::ranges::find(this->events.rbegin(), this->events.rend(), kind, &TenderEvent::kind);
		REQUIRE(it != this->events.rend());
		return *it;
	}

	/**
	 * Get what a bank lent a company.
	 * @param company The company.
	 * @param lender The bank.
	 * @return The principal.
	 */
	Money Drawn(CompanyID company, Lender lender) const
	{
		return this->banks.Get(company).facilities[to_underlying(lender)].drawn;
	}
};

/** The standard cast: a target with a float of 15,000 (founder 10,000), a raider with 26 %, a holder with 8 %. */
struct TenderCast {
	TestTenderEconomy economy; ///< The economy.
	CompanyID target; ///< The target: founder 10,000 of 25,000 shares.
	CompanyID bidder; ///< The raider: 6,500 shares (26 %).
	CompanyID holder; ///< Another holder: 2,000 shares (8 %).

	/** Found the three companies; the public keeps 6,500 shares of the target. */
	TenderCast()
	{
		this->target = this->economy.Add(100'000, 500'000, 30'000);
		this->bidder = this->economy.Add(30'000, 2'000'000, 100'000);
		this->holder = this->economy.Add(50'000, 200'000, 10'000);
		this->economy.Give(this->bidder, this->target, 6'500);
		this->economy.Give(this->holder, this->target, 2'000);
	}

	/**
	 * The public's expected acceptance of an offer for the target at a price.
	 * @param price The price.
	 * @return The expected acceptance.
	 */
	BasisPoints Expected(SharePrice price)
	{
		return GetPublicAcceptance(this->economy.book.GetAcceptanceInputs(this->target, price, this->economy.Models()));
	}
};

TEST_CASE("Tender book - a leveraged offer succeeds, buys pro rata, keeps the financing it needs, and conserves every pound and share", "[corporate]")
{
	TenderCast cast;
	TestTenderEconomy &economy = cast.economy;
	const ShareCount total = economy.stocks.Get(cast.target).total_shares;
	const Money founder_worth = economy.stocks.GetFounderNetWorth(cast.target);
	const SharePrice undisturbed = economy.stocks.Get(cast.target).GetUndisturbedPrice();

	/* Not enough cash alone for 8,500 shares at 12 pounds: Meridian Capital lends against the shares the offer buys. */
	const TenderRequest launch = TestTenderEconomy::Launch(cast.bidder, cast.target, Pence(1'200), 8'500, BasisPoints{5'000}, Lender::MeridianCapital, 80'000);
	TenderRequest unfinanced = launch;
	unfinanced.lender = Lender::End;
	unfinanced.borrow = 0;
	CHECK(economy.Quote(unfinanced).refusal == TenderRefusal::NotEnoughCash);
	TenderRequest crown = launch;
	crown.lender = Lender::CrownSavings;
	CHECK(economy.Quote(crown).refusal == TenderRefusal::NoPledgesTaken);
	const TenderQuote quote = economy.Quote(launch);
	REQUIRE(quote.IsAllowed());
	CHECK(quote.consideration == 102'000);
	CHECK(quote.fee == 1'020);
	CHECK(quote.borrow_limit >= 80'000);
	/* The bank counts the shares it will receive (at the market price, at its advance on shares), up to what it lends. */
	const Money lending_value = GetCollateralLendingValue(GetLenderProfile(Lender::MeridianCapital), GetSharesValue(ShareCount{8'500}, undisturbed, Rounding::Down));
	CHECK(quote.collateral == std::min<Money>(lending_value, 80'000));
	CHECK(quote.closes == TenderTestMonthStart(economy.context.today, TENDER_OFFER_MONTHS));

	economy.Execute(launch);
	const uint32_t id = economy.events.back().offer;
	CHECK(economy.Last(TenderEventKind::Launched).amount == 102'000);
	/* The escrow stays in the bidder's cash but cannot be spent; the bank's loan is drawn. */
	CHECK(economy.companies[cast.bidder.base()].cash == 30'000 + 80'000 - 1'020);
	CHECK(economy.GetAvailableCash(cast.bidder) == 30'000 + 80'000 - 1'020 - 102'000);
	CHECK(economy.Drawn(cast.bidder, Lender::MeridianCapital) == 80'000);
	CHECK(economy.GetAccounts(cast.bidder).collateral[to_underlying(Lender::MeridianCapital)] == quote.collateral);
	/* Without the holder's shares control is out of the public's reach: the market does not believe in it yet. */
	CHECK(economy.stocks.Get(cast.target).GetSettledPrice() == undisturbed);

	/* The holder tenders everything; now the market prices the target towards the offer, the founder's score does not move. */
	economy.Execute(TestTenderEconomy::On(TenderAction::Tender, cast.holder, id, 2'000));
	CHECK(economy.stocks.Get(cast.target).GetSettledPrice() > undisturbed);
	CHECK(economy.stocks.Get(cast.target).GetSettledPrice() < Pence(1'200));
	CHECK(economy.stocks.GetFounderNetWorth(cast.target) == founder_worth);
	const BasisPoints expected = cast.Expected(Pence(1'200));
	const ShareCount public_tendered = GetPublicTendered(ShareCount{6'500}, expected);
	const ShareCount bought = std::min(public_tendered + ShareCount{2'000}, ShareCount{8'500});
	REQUIRE(MeetsTenderCondition(ShareCount{6'500} + bought, total, BasisPoints{5'000}));

	const Money bidder_cash = economy.companies[cast.bidder.base()].cash;
	economy.UntilClosed();
	const TenderEvent &success = economy.Last(TenderEventKind::Succeeded);
	CHECK(success.public_tendered == public_tendered);
	CHECK(success.companies_tendered == ShareCount{2'000});
	CHECK(success.shares == bought);
	CHECK(success.amount == GetSharesValue(public_tendered, Pence(1'200), Rounding::Down) + GetSharesValue(ShareCount{2'000}, Pence(1'200), Rounding::Down));
	const StockIssuer &after = economy.stocks.Get(cast.target);
	CHECK(after.holdings[cast.bidder] == ShareCount{6'500} + bought);
	CHECK(after.holdings[cast.holder] == ShareCount{0});
	CHECK(after.public_shares == ShareCount{6'500} - public_tendered);
	CHECK(after.total_shares == total);
	/* The holder was paid; the bank keeps lending against the shares bought, which are pledged to it; the rest was repaid. */
	CHECK(economy.companies[cast.holder.base()].cash == 50'000 + 24'000);
	const Money kept = GetAcquisitionDebtKept(80'000, bought, ShareCount{8'500});
	CHECK(economy.Drawn(cast.bidder, Lender::MeridianCapital) == kept);
	CHECK(economy.debt.liens.GetPledged(cast.bidder, {AssetKind::Shares, cast.target, 0}) == bought.base());
	CHECK(economy.companies[cast.bidder.base()].cash <= bidder_cash - success.amount - (80'000 - kept));
	/* The escrow is gone, the market prices the target as before, nobody waits. */
	CHECK(economy.book.GetEscrow(cast.bidder) == 0);
	CHECK(economy.stocks.Get(cast.target).GetSettledPrice() == economy.stocks.Get(cast.target).GetUndisturbedPrice());
	CHECK(economy.book.cooldowns.empty());
	CHECK(HasMergerControl(after.holdings[cast.bidder], after.total_shares));
}

TEST_CASE("Tender book - an over-subscribed offer buys pro rata", "[corporate]")
{
	TenderCast cast;
	TestTenderEconomy &economy = cast.economy;
	economy.SetCash(cast.bidder, 1'000'000);
	/* 2,000 shares sought, unconditional: far more are tendered. */
	economy.Execute(TestTenderEconomy::Launch(cast.bidder, cast.target, Pence(1'300), 2'000, BASIS_POINTS_NONE));
	const uint32_t id = economy.events.back().offer;
	economy.Execute(TestTenderEconomy::On(TenderAction::Tender, cast.holder, id, 2'000));
	const ShareCount public_tendered = GetPublicTendered(ShareCount{6'500}, cast.Expected(Pence(1'300)));
	REQUIRE(public_tendered + ShareCount{2'000} > ShareCount{2'000});
	economy.UntilClosed();
	const std::vector<ShareCount> allocation = AllocateProRata(ShareCount{2'000}, std::vector<ShareCount>{public_tendered, ShareCount{2'000}});
	CHECK(economy.Last(TenderEventKind::Succeeded).shares == ShareCount{2'000});
	CHECK(economy.stocks.Get(cast.target).holdings[cast.holder] == ShareCount{2'000} - allocation[1]);
	CHECK(economy.stocks.Get(cast.target).holdings[cast.bidder] == ShareCount{8'500});
}

TEST_CASE("Tender book - an offer that fails on its condition buys nothing, costs its bidder and makes it wait", "[corporate]")
{
	TenderCast cast;
	TestTenderEconomy &economy = cast.economy;
	economy.SetCash(cast.bidder, 1'000'000);
	/* A thin premium and a condition of 55 %: the public's acceptance falls short. */
	const TenderRequest launch = TestTenderEconomy::Launch(cast.bidder, cast.target, Pence(1'110), 8'500, BasisPoints{5'500}, Lender::MeridianCapital, 50'000);
	economy.Execute(launch);
	const Money cash_after_launch = economy.companies[cast.bidder.base()].cash;
	const Money escrow = economy.book.GetEscrow(cast.bidder);
	economy.UntilClosed();
	const TenderEvent &failed = economy.Last(TenderEventKind::ConditionFailed);
	CHECK(failed.amount == GetTenderFailureCost(escrow));
	CHECK(economy.stocks.Get(cast.target).holdings[cast.bidder] == ShareCount{6'500});
	CHECK(economy.stocks.Get(cast.target).public_shares == ShareCount{6'500});
	/* The bank was repaid from the escrow; the bidder paid the cost of the failed offer and the interest. */
	CHECK(economy.Drawn(cast.bidder, Lender::MeridianCapital) == 0);
	CHECK(economy.companies[cast.bidder.base()].cash < cash_after_launch - 50'000 - failed.amount + 1);
	CHECK(economy.GetAvailableCash(cast.bidder) == economy.companies[cast.bidder.base()].cash);
	/* It waits a year before bidding for the same company again; another company may bid at once. */
	CHECK(economy.Quote(launch).refusal == TenderRefusal::CoolingOff);
	CHECK(economy.book.IsCoolingOff(cast.bidder, cast.target, economy.context.today));
	for (uint month = 0; month < TENDER_COOLDOWN_MONTHS; month++) economy.Month();
	TenderRequest again = launch;
	again.lender = Lender::End;
	again.borrow = 0;
	CHECK(economy.Quote(again).IsAllowed());
}

TEST_CASE("Tender book - a contest: a white knight outbids the raider, a blocking offer blocks nobody, raises step up, and the war ends", "[corporate]")
{
	TenderCast cast;
	TestTenderEconomy &economy = cast.economy;
	const CompanyID knight = economy.Add(2'000'000, 1'000'000, 50'000);
	const CompanyID blocker = economy.Add(2'000'000, 1'000'000, 50'000);
	economy.SetCash(cast.bidder, 2'000'000);
	const TimerGameEconomy::Date first_launch = economy.context.today;

	economy.Execute(TestTenderEconomy::Launch(cast.bidder, cast.target, Pence(1'150), 8'500, BasisPoints{5'000}));
	const uint32_t raid = economy.events.back().offer;
	/* Nobody may stand aside while it is the best offer. */
	CHECK(economy.Quote(TestTenderEconomy::On(TenderAction::Withdraw, cast.bidder, raid)).refusal == TenderRefusal::WithdrawalNotAllowed);
	/* The target is in play: a company without a stake may compete, but only above the step. */
	CHECK(economy.Quote(TestTenderEconomy::Launch(knight, cast.target, Pence(1'160), 8'000, BASIS_POINTS_NONE)).refusal == TenderRefusal::BelowRivalOffer);
	economy.Month();
	economy.Execute(TestTenderEconomy::Launch(knight, cast.target, Pence(1'200), 8'000, BASIS_POINTS_NONE));
	const uint32_t white = economy.events.back().offer;
	CHECK(economy.Last(TenderEventKind::Contested).bidder == knight);
	/* The raider raises; a raise that only matches is refused; three raises at most. */
	TenderRequest raise = TestTenderEconomy::On(TenderAction::Raise, cast.bidder, raid, 8'500, Pence(1'200), BasisPoints{5'000});
	CHECK(economy.Quote(raise).refusal == TenderRefusal::BelowRivalOffer);
	raise.price = Pence(1'240);
	economy.Execute(raise);
	/* The knight answers, and the raider steps aside once outbid. */
	economy.Execute(TestTenderEconomy::On(TenderAction::Raise, knight, white, 8'000, Pence(1'300), BASIS_POINTS_NONE));
	CHECK(economy.Quote(TestTenderEconomy::On(TenderAction::Withdraw, knight, white)).refusal == TenderRefusal::WithdrawalNotAllowed);
	for (int raises = 1; raises < TENDER_MAX_RAISES; raises++) {
		const SharePrice best = economy.book.GetBestPrice(cast.target);
		raise.price = ScaleSharePrice(best, BasisPoints{BASIS_POINTS_PER_UNIT + TENDER_MIN_STEP.base()}, Rounding::Up);
		economy.Execute(raise);
		economy.Execute(TestTenderEconomy::On(TenderAction::Raise, knight, white, 8'000, ScaleSharePrice(raise.price, BasisPoints{BASIS_POINTS_PER_UNIT + TENDER_MIN_STEP.base()}, Rounding::Up), BASIS_POINTS_NONE));
	}
	raise.price = ScaleSharePrice(economy.book.GetBestPrice(cast.target), BasisPoints{BASIS_POINTS_PER_UNIT + TENDER_MIN_STEP.base()}, Rounding::Up);
	CHECK(economy.Quote(raise).refusal == TenderRefusal::NoRaisesLeft);
	/* Every offer for the target closes on the same day, no later than the contest's last day. */
	const TimerGameEconomy::Date closes = economy.book.Find(raid)->closes;
	CHECK(economy.book.Find(white)->closes == closes);
	CHECK(closes <= TenderTestMonthStart(first_launch, TENDER_CONTEST_MAX_MONTHS));

	/* A friend's offer above both with a condition the public cannot meet fails, and blocks nobody. */
	economy.Execute(TestTenderEconomy::Launch(blocker, cast.target, ScaleSharePrice(economy.book.GetBestPrice(cast.target), BasisPoints{BASIS_POINTS_PER_UNIT + TENDER_MIN_STEP.base()}, Rounding::Up), 15'000,
			BasisPoints{5'500}));
	CHECK(economy.book.Find(raid)->closes <= TenderTestMonthStart(first_launch, TENDER_CONTEST_MAX_MONTHS));
	economy.Execute(TestTenderEconomy::On(TenderAction::Withdraw, cast.bidder, raid));
	CHECK(economy.Last(TenderEventKind::Withdrawn).amount > 0);
	CHECK(economy.book.IsCoolingOff(cast.bidder, cast.target, economy.context.today));
	economy.Execute(TestTenderEconomy::On(TenderAction::Tender, cast.holder, white, 2'000));
	economy.UntilClosed(TENDER_CONTEST_MAX_MONTHS + 1);
	/* The blocker failed; the white knight bought; the raider waits a year. */
	CHECK(economy.Count(TenderEventKind::ConditionFailed) == 1);
	CHECK(economy.Last(TenderEventKind::ConditionFailed).bidder == blocker);
	CHECK(economy.Last(TenderEventKind::Succeeded).bidder == knight);
	CHECK(economy.stocks.Get(cast.target).holdings[knight] > ShareCount{2'000});
	CHECK(economy.stocks.Get(cast.target).holdings[cast.bidder] == ShareCount{6'500});
	CHECK(economy.context.today <= TenderTestMonthStart(first_launch, TENDER_CONTEST_MAX_MONTHS));
}

TEST_CASE("Tender book - the defences during an offer and what they cost", "[corporate]")
{
	TenderCast cast;
	TestTenderEconomy &economy = cast.economy;
	economy.SetCash(cast.bidder, 1'000'000);
	StockIssuer &target = economy.stocks.issuers.Get(cast.target);
	target.fortune = 600'000;
	target.retained_earnings = 500'000;
	economy.injected += 600'000;
	/* The target's stored valuation is the one its fundamentals give, as after the exchange's monthly valuation. */
	economy.stocks.Revalue(cast.target, economy.GetFundamentals(cast.target), BasisPoints{110'000});
	const SharePrice market = economy.stocks.Get(cast.target).GetUndisturbedPrice();
	economy.SetCash(cast.bidder, 100'000'000);
	economy.Execute(TestTenderEconomy::Launch(cast.bidder, cast.target, ScaleSharePrice(market, BasisPoints{13'000}, Rounding::Up), 8'500, BasisPoints{5'000}));
	const uint32_t id = economy.events.back().offer;
	economy.Execute(TestTenderEconomy::On(TenderAction::Tender, cast.holder, id, 2'000));
	const TenderOffer offer = *economy.book.Find(id);
	REQUIRE(economy.book.IsInPlay(cast.target));
	REQUIRE(offer.tendered[cast.holder] == ShareCount{2'000});
	const SharePrice quoted = economy.stocks.Get(cast.target).GetSettledPrice();
	const SharePrice undisturbed = economy.stocks.Get(cast.target).GetUndisturbedPrice();
	REQUIRE(quoted > undisturbed);

	StockCapitalRequest capital;
	capital.company = cast.target;
	capital.fundamentals = economy.GetFundamentals(cast.target);
	capital.available_cash = economy.GetAvailableCash(cast.target);
	capital.market_multiple = BasisPoints{110'000};
	capital.in_tender = true;
	/* No issue while the offer is open: it would frustrate it. */
	capital.action = StockCapitalAction::Issue;
	capital.amount = 1'000;
	economy.stocks.issuers.Get(cast.target).months_since_buyback = UINT8_MAX;
	CHECK(economy.stocks.QuoteCapitalAction(capital).refusal == StockRefusal::TenderOpen);
	/* A buyback is allowed, at the price the offer lifted. */
	capital.action = StockCapitalAction::Buyback;
	capital.amount = 500;
	const StockQuote buyback = economy.stocks.QuoteCapitalAction(capital);
	REQUIRE(buyback.IsAllowed());
	CHECK(buyback.price >= quoted);
	/* A dividend rise is allowed (out of profits only). */
	capital.action = StockCapitalAction::SetDividend;
	capital.amount = SHARE_PRICE_SCALE / 10;
	CHECK(economy.stocks.QuoteCapitalAction(capital).IsAllowed());
	/* The founder's injection is allowed, but at the lifted price: it costs the score. */
	capital.action = StockCapitalAction::InjectFortune;
	capital.amount = 500'000;
	const StockQuote injection = economy.stocks.QuoteCapitalAction(capital);
	REQUIRE(injection.IsAllowed());
	CHECK(injection.price == std::max(quoted, economy.stocks.Get(cast.target).valuation.fair_value));
	const Money worth_before = economy.stocks.GetFounderNetWorth(cast.target);
	const BasisPoints chance_before = economy.book.GetSuccessChance(offer, economy.Models());
	TenderSettlement injected;
	injected.stock = economy.stocks.ExecuteCapitalAction(capital);
	economy.Apply(injected);
	CHECK(economy.stocks.GetFounderNetWorth(cast.target) < worth_before);
	/* It dilutes the raider: control is harder to reach. */
	CHECK(economy.book.GetSuccessChance(offer, economy.Models()) <= chance_before);

	/* Nobody trades the target's shares, and nobody merges it, until the offer closes. */
	StockTradeRequest trade;
	trade.trader = cast.holder;
	trade.issuer = cast.target;
	trade.action = StockTradeAction::Sell;
	trade.shares = ShareCount{100};
	trade.available_cash = 1'000'000;
	trade.issuer_in_tender = true;
	CHECK(economy.stocks.QuoteTrade(trade).refusal == StockRefusal::TenderOpen);
	StockMergerRequest merger;
	merger.acquirer = cast.bidder;
	merger.target = cast.target;
	merger.target_fundamentals = economy.GetFundamentals(cast.target);
	merger.available_cash = 10'000'000;
	merger.market_multiple = BasisPoints{110'000};
	merger.target_in_tender = true;
	CHECK(economy.stocks.QuoteMerger(merger).refusal == StockRefusal::TenderOpen);
}

TEST_CASE("Tender book - the bidder's bank cannot strand an offer", "[corporate]")
{
	TenderCast cast;
	TestTenderEconomy &economy = cast.economy;
	economy.Execute(TestTenderEconomy::Launch(cast.bidder, cast.target, Pence(1'250), 8'500, BasisPoints{5'000}, Lender::MeridianCapital, 90'000));
	const uint32_t id = economy.events.back().offer;
	economy.Execute(TestTenderEconomy::On(TenderAction::Tender, cast.holder, id, 2'000));
	/* Credit dries up: the bank would lend nothing now. */
	economy.context.credit_appetite = BASIS_POINTS_NONE;
	CHECK(economy.banks.GetFacilityTerms(cast.bidder, Lender::MeridianCapital, economy.GetAccounts(cast.bidder), economy.context).available == 0);
	/* The escrow holds the money: the purchase goes through at the close all the same. */
	economy.UntilClosed();
	CHECK(economy.Count(TenderEventKind::Succeeded) == 1);
	CHECK(economy.stocks.Get(cast.target).holdings[cast.holder] == ShareCount{0});
	CHECK(economy.companies[cast.holder.base()].cash == 50'000 + 25'000);
}

TEST_CASE("Tender book - a leveraged buy-out through a merger: the pledge ends, the bank is repaid what the merged company's limit does not cover", "[corporate]")
{
	TenderCast cast;
	TestTenderEconomy &economy = cast.economy;
	economy.SetCash(cast.bidder, 400'000);
	/* The target owes Union a lot itself: the merged company's ceiling cannot carry the whole acquisition loan. */
	economy.banks.companies.Get(cast.target).facilities[to_underlying(Lender::UnionCommercial)].drawn = 1'800'000;
	economy.companies[cast.target.base()].cash += 1'800'000;
	economy.outside -= 1'800'000;
	economy.Execute(TestTenderEconomy::Launch(cast.bidder, cast.target, Pence(1'250), 8'500, BasisPoints{5'000}, Lender::MeridianCapital, 100'000));
	economy.Execute(TestTenderEconomy::On(TenderAction::Tender, cast.holder, economy.events.back().offer, 2'000));
	economy.UntilClosed();
	REQUIRE(economy.Count(TenderEventKind::Succeeded) == 1);
	const int64_t pledged = economy.debt.liens.GetPledged(cast.bidder, {AssetKind::Shares, cast.target, 0});
	REQUIRE(pledged > 0);

	/* The merged company's figures: both businesses, both debts, without the cancelled shares. */
	const Money cancelled = GetSharesValue(economy.stocks.Get(cast.target).holdings[cast.bidder], economy.stocks.Get(cast.target).valuation.fair_value, Rounding::Down);
	const CompanyAccounts merged = CombineMergerAccounts(economy.GetAccounts(cast.bidder), economy.GetAccounts(cast.target), 0, cancelled);
	const MergerPledgeTerms terms = economy.debt.GetMergerPledgeTerms(cast.bidder, cast.target, merged, economy.banks, economy.assets, economy.context);
	REQUIRE(terms.refusal == DebtRefusal::None);
	CHECK(terms.shares == ShareCount{pledged});
	CHECK(terms.liens.size() == 1);
	CHECK(terms.total == terms.repayments[to_underlying(Lender::MeridianCapital)]);

	/* The merger's quote asks for the repayment on top of the buy-out (the founder's shares at the merger price: the bidder finds the cash). */
	economy.SetCash(cast.bidder, economy.companies[cast.bidder.base()].cash + 5'000'000);
	StockMergerRequest request;
	request.acquirer = cast.bidder;
	request.target = cast.target;
	request.target_fundamentals = economy.GetFundamentals(cast.target);
	request.available_cash = economy.GetAvailableCash(cast.bidder);
	request.market_multiple = BasisPoints{110'000};
	request.pledge_repayment = terms.total;
	const StockQuote quote = economy.stocks.QuoteMerger(request);
	INFO("merger refused: " << to_underlying(quote.refusal));
	REQUIRE(quote.IsAllowed());
	CHECK(quote.cash == -(quote.value + terms.total));
	request.available_cash = quote.value + terms.total - 1;
	CHECK(economy.stocks.QuoteMerger(request).refusal == StockRefusal::NotEnoughCash);
	request.available_cash = economy.GetAvailableCash(cast.bidder);

	/* The merger: the pledge ends (the bank repaid), the shareholders are bought out, the debts move. */
	const Money drawn_before = economy.Drawn(cast.bidder, Lender::MeridianCapital);
	TenderSettlement release;
	release.debt = economy.debt.ReleaseMergerPledges(cast.bidder, cast.target, terms, economy.banks);
	economy.Apply(release);
	CHECK(economy.Drawn(cast.bidder, Lender::MeridianCapital) == drawn_before - terms.total);
	TenderSettlement merger;
	merger.stock = economy.stocks.ExecuteMerger(request, RetiredFounder{});
	economy.Apply(merger);
	economy.banks.TransferDebts(cast.target, cast.bidder);
	economy.debt.TransferCompany(cast.target, cast.bidder);
	TestTenderCompany &gone = economy.companies[cast.target.base()];
	TestTenderCompany &acquirer = economy.companies[cast.bidder.base()];
	acquirer.cash += gone.cash;
	acquirer.vehicles += gone.vehicles;
	acquirer.quarterly_profit += gone.quarterly_profit;
	gone = {};
	gone.removed = true;
	economy.banks.RemoveCompany(cast.target);
	economy.CheckInvariants();
	/* No lien on shares that no longer exist; the bank's loan is within its limit for the merged company. */
	CHECK(economy.debt.liens.WithAsset(AssetKind::Shares, cast.target).empty());
	const BankFacilityTerms facility = economy.banks.GetFacilityTerms(cast.bidder, Lender::MeridianCapital, economy.GetAccounts(cast.bidder), economy.context);
	CHECK(facility.drawn <= facility.limit.limit);
}

TEST_CASE("Tender book - a lending company's pledge of the target's shares stops the merger", "[corporate]")
{
	TenderCast cast;
	TestTenderEconomy &economy = cast.economy;
	economy.Give(cast.bidder, cast.target, 6'500);
	/* The holder lent the bidder money against 1,000 of the target's shares. */
	const CompanyLoanTerms loan_terms{20'000, BasisPoints{800}, 24, {AssetKind::Shares, cast.target, 1'000}, false};
	const uint32_t loan = economy.debt.loans.Make(cast.holder, cast.bidder, loan_terms, economy.context);
	economy.debt.liens.Add(cast.bidder, {CreditorKind::Company, Lender::End, cast.holder}, {DebtKind::CompanyLoan, cast.bidder, Lender::End, loan}, {AssetKind::Shares, cast.target, 1'000}, economy.context.today);
	const CompanyAccounts merged = CombineMergerAccounts(economy.GetAccounts(cast.bidder), economy.GetAccounts(cast.target), 0, 0);
	const MergerPledgeTerms terms = economy.debt.GetMergerPledgeTerms(cast.bidder, cast.target, merged, economy.banks, economy.assets, economy.context);
	CHECK(terms.refusal == DebtRefusal::NotReleasable);
	StockMergerRequest request;
	request.acquirer = cast.bidder;
	request.target = cast.target;
	request.target_fundamentals = economy.GetFundamentals(cast.target);
	request.available_cash = 10'000'000;
	request.market_multiple = BasisPoints{110'000};
	request.acquirer_pledged = terms.shares;
	CHECK(economy.stocks.QuoteMerger(request).refusal == StockRefusal::Pledged);
}

TEST_CASE("Tender book - abuse: a bid to pump a share the bidder holds", "[corporate]")
{
	TenderCast cast;
	TestTenderEconomy &economy = cast.economy;
	economy.SetCash(cast.bidder, 1'000'000);
	const Money worth = economy.stocks.GetFounderNetWorth(cast.target);
	const Money holdings_value = economy.stocks.GetHoldingsFairValue(cast.bidder);
	const SharePrice undisturbed = economy.stocks.Get(cast.target).GetUndisturbedPrice();
	/* A rich offer with a condition nobody will meet: the price jumps... */
	economy.Execute(TestTenderEconomy::Launch(cast.bidder, cast.target, Pence(1'300), 8'500, BasisPoints{5'900}));
	const uint32_t id = economy.events.back().offer;
	/* ...but neither the founder's score nor the bidder's own valuation counts it, */
	CHECK(economy.stocks.GetFounderNetWorth(cast.target) == worth);
	CHECK(economy.stocks.GetHoldingsFairValue(cast.bidder) == holdings_value);
	/* nor may anyone sell into it, nor may the bidder walk away, */
	StockTradeRequest sell;
	sell.trader = cast.bidder;
	sell.issuer = cast.target;
	sell.action = StockTradeAction::Sell;
	sell.shares = ShareCount{100};
	sell.issuer_in_tender = economy.book.IsInPlay(cast.target);
	CHECK(economy.stocks.QuoteTrade(sell).refusal == StockRefusal::TenderOpen);
	CHECK(economy.Quote(TestTenderEconomy::On(TenderAction::Withdraw, cast.bidder, id)).refusal == TenderRefusal::WithdrawalNotAllowed);
	/* nor do lenders value the shares at the lifted price. */
	CHECK(economy.shares.GetValue({AssetKind::Shares, cast.target, 1'000}) == GetSharesValue(ShareCount{1'000}, undisturbed, Rounding::Down));
	const Money cash = economy.companies[cast.bidder.base()].cash;
	economy.UntilClosed();
	/* The offer failed, the price fell back, and the bluff cost the fee and the failure cost. */
	CHECK(economy.Count(TenderEventKind::ConditionFailed) == 1);
	CHECK(economy.stocks.Get(cast.target).GetSettledPrice() == economy.stocks.Get(cast.target).GetUndisturbedPrice());
	CHECK(economy.companies[cast.bidder.base()].cash == cash - GetTenderFailureCost(GetTenderConsideration(Pence(1'300), ShareCount{8'500})));
}

TEST_CASE("Tender book - abuse: an offer priced above what the whole float tenders at is a gift, and refused", "[corporate]")
{
	/* A bidder about to default, or a friend, would otherwise pay any price for a friend's holding: the premium beyond the price at which the whole float tenders buys no shares. */
	TenderCast cast;
	TestTenderEconomy &economy = cast.economy;
	economy.SetCash(cast.bidder, 50'000'000);
	TenderRequest launch = TestTenderEconomy::Launch(cast.bidder, cast.target, Pence(1'200), 8'500, BasisPoints{5'000});
	const TenderQuote quote = economy.Quote(launch);
	REQUIRE(quote.IsAllowed());
	REQUIRE(quote.max_price > quote.min_price);
	launch.price = quote.max_price;
	CHECK(economy.Quote(launch).IsAllowed());
	launch.price = SharePrice{quote.max_price.base() + 1};
	CHECK(economy.Quote(launch).refusal == TenderRefusal::PriceTooHigh);
	launch.price = Pence(10'000);
	CHECK(economy.Quote(launch).refusal == TenderRefusal::PriceTooHigh);

	/* A contest is never stuck at the ceiling: a rival may always beat the best offer by the minimum step. */
	launch.price = quote.max_price;
	economy.Execute(launch);
	const uint32_t first = economy.events.back().offer;
	const CompanyID rival = economy.Add(50'000'000, 1'000'000, 50'000);
	TenderRequest contest = TestTenderEconomy::Launch(rival, cast.target, SharePrice{1}, 8'500, BASIS_POINTS_NONE);
	const TenderQuote step = economy.Quote(contest);
	REQUIRE(step.min_price > quote.max_price);
	CHECK(step.max_price == step.min_price);
	contest.price = step.min_price;
	CHECK(economy.Quote(contest).IsAllowed());
	contest.price = SharePrice{step.min_price.base() + 1};
	CHECK(economy.Quote(contest).refusal == TenderRefusal::PriceTooHigh);
	contest.price = step.min_price;
	economy.Execute(contest);
	/* The first bidder may answer by a step too, but no more. */
	const TenderQuote raise = economy.Quote(TestTenderEconomy::On(TenderAction::Raise, cast.bidder, first, 8'500, SharePrice{1}, BasisPoints{5'000}));
	CHECK(economy.Quote(TestTenderEconomy::On(TenderAction::Raise, cast.bidder, first, 8'500, raise.min_price, BasisPoints{5'000})).IsAllowed());
	CHECK(economy.Quote(TestTenderEconomy::On(TenderAction::Raise, cast.bidder, first, 8'500, SharePrice{raise.min_price.base() + 1}, BasisPoints{5'000})).refusal == TenderRefusal::PriceTooHigh);
}

TEST_CASE("Tender book - abuse: two friends bidding against each other move no score and pay for it", "[corporate]")
{
	TenderCast cast;
	TestTenderEconomy &economy = cast.economy;
	const CompanyID friend_company = economy.Add(2'000'000, 1'000'000, 50'000);
	economy.SetCash(cast.bidder, 2'000'000);
	const Money worth = economy.stocks.GetFounderNetWorth(cast.target);
	economy.Execute(TestTenderEconomy::Launch(cast.bidder, cast.target, Pence(1'150), 8'500, BasisPoints{5'800}));
	const uint32_t first = economy.events.back().offer;
	economy.Execute(TestTenderEconomy::Launch(friend_company, cast.target, Pence(1'200), 15'000, BasisPoints{5'500}));
	economy.Execute(TestTenderEconomy::On(TenderAction::Raise, cast.bidder, first, 8'500, Pence(1'240), BasisPoints{5'800}));
	CHECK(economy.stocks.Get(cast.target).GetSettledPrice() >= economy.stocks.Get(cast.target).GetUndisturbedPrice());
	CHECK(economy.stocks.GetFounderNetWorth(cast.target) == worth);
	const Money total_before = economy.companies[cast.bidder.base()].cash + economy.companies[friend_company.base()].cash;
	economy.UntilClosed();
	/* Neither condition was met: nothing bought, both pay, both wait, the target is priced as before. */
	CHECK(economy.Count(TenderEventKind::Succeeded) == 0);
	CHECK(economy.Count(TenderEventKind::ConditionFailed) == 2);
	CHECK(economy.companies[cast.bidder.base()].cash + economy.companies[friend_company.base()].cash < total_before);
	CHECK(economy.book.IsCoolingOff(cast.bidder, cast.target, economy.context.today));
	CHECK(economy.book.IsCoolingOff(friend_company, cast.target, economy.context.today));
	CHECK(economy.stocks.GetFounderNetWorth(cast.target) == worth);
}

TEST_CASE("Tender book - abuse: a bidder in arrears or under a court order, a tiny premium, a token offer", "[corporate]")
{
	TenderCast cast;
	TestTenderEconomy &economy = cast.economy;
	economy.SetCash(cast.bidder, 1'000'000);
	const TenderRequest launch = TestTenderEconomy::Launch(cast.bidder, cast.target, Pence(1'200), 8'500, BasisPoints{5'000});
	REQUIRE(economy.Quote(launch).IsAllowed());
	/* A minimum premium: an offer is no way around the monthly trading limit for a pittance. */
	TenderRequest cheap = launch;
	cheap.price = Pence(1'050);
	CHECK(economy.Quote(cheap).refusal == TenderRefusal::PriceTooLow);
	TenderRequest token = launch;
	token.shares = ShareCount{100};
	CHECK(economy.Quote(token).refusal == TenderRefusal::TooFewShares);
	/* Below a quarter, nobody puts a company in play. */
	CHECK(economy.Quote(TestTenderEconomy::Launch(cast.holder, cast.target, Pence(1'200), 2'000, BASIS_POINTS_NONE)).refusal == TenderRefusal::StakeTooSmall);
	/* A company in arrears, on probation or before the court does not bid. */
	CompanyCredit &credit = economy.banks.companies.Get(cast.bidder);
	credit.facilities[to_underlying(Lender::UnionCommercial)].drawn = 5'000;
	credit.facilities[to_underlying(Lender::UnionCommercial)].arrears = 5'000;
	economy.outside -= 5'000;
	economy.companies[cast.bidder.base()].cash += 5'000;
	CHECK(economy.Quote(launch).refusal == TenderRefusal::InArrears);
	credit.facilities[to_underlying(Lender::UnionCommercial)].arrears = 0;
	credit.record.court = CourtRestriction::Probation;
	CHECK(economy.Quote(launch).refusal == TenderRefusal::CourtOrder);
	credit.record.court = CourtRestriction::None;
	CHECK(economy.Quote(launch).IsAllowed());
	/* A target before the court is the court's. */
	economy.banks.companies.Get(cast.target).record.court = CourtRestriction::Proceedings;
	CHECK(economy.Quote(launch).refusal == TenderRefusal::TargetInCourt);
}

TEST_CASE("Tender book - abuse: tendering pledged shares", "[corporate]")
{
	TenderCast cast;
	TestTenderEconomy &economy = cast.economy;
	economy.SetCash(cast.bidder, 1'000'000);
	economy.Execute(TestTenderEconomy::Launch(cast.bidder, cast.target, Pence(1'300), 8'500, BASIS_POINTS_NONE));
	const uint32_t id = economy.events.back().offer;
	/* The holder pledged half of its shares to Union: those are the bank's security. */
	economy.debt.liens.Add(cast.holder, {CreditorKind::Bank, Lender::UnionCommercial, CompanyID::Invalid()}, {DebtKind::BankLoan, cast.holder, Lender::UnionCommercial, 0}, {AssetKind::Shares, cast.target, 1'000}, economy.context.today);
	CHECK(economy.Quote(TestTenderEconomy::On(TenderAction::Tender, cast.holder, id, 2'000)).refusal == TenderRefusal::Pledged);
	CHECK(economy.Quote(TestTenderEconomy::On(TenderAction::Tender, cast.holder, id, 3'000)).refusal == TenderRefusal::NoShares);
	economy.Execute(TestTenderEconomy::On(TenderAction::Tender, cast.holder, id, 1'000));
	/* It pledges more after tendering: only what is free at the close is bought. */
	economy.debt.liens.Add(cast.holder, {CreditorKind::Bank, Lender::UnionCommercial, CompanyID::Invalid()}, {DebtKind::BankLoan, cast.holder, Lender::UnionCommercial, 0}, {AssetKind::Shares, cast.target, 600}, economy.context.today);
	CHECK(economy.Quote(TestTenderEconomy::On(TenderAction::Tender, cast.bidder, id, 100)).refusal == TenderRefusal::IsBidder);
	economy.UntilClosed();
	CHECK(economy.Last(TenderEventKind::Succeeded).companies_tendered == ShareCount{400});
	CHECK(economy.stocks.Get(cast.target).holdings[cast.holder] == ShareCount{1'600});
}

TEST_CASE("Tender book - offers end without fault when the target or the bidder goes before the court", "[corporate]")
{
	TenderCast cast;
	TestTenderEconomy &economy = cast.economy;
	economy.Execute(TestTenderEconomy::Launch(cast.bidder, cast.target, Pence(1'200), 8'500, BasisPoints{5'000}, Lender::MeridianCapital, 80'000));
	TenderModels models = economy.Models();
	/* The target goes before the court: the offer ends, the bidder's bank is repaid, nothing is charged, nobody waits. */
	economy.banks.companies.Get(cast.target).record.court = CourtRestriction::Proceedings;
	economy.Apply(economy.book.VoidForCompany(cast.target, true, models, economy, economy.context));
	CHECK(economy.book.offers.empty());
	CHECK(economy.Last(TenderEventKind::Void).amount == 0);
	CHECK(economy.Drawn(cast.bidder, Lender::MeridianCapital) == 0);
	CHECK(economy.book.cooldowns.empty());
	CHECK(economy.stocks.Get(cast.target).bid_price == SharePrice{0});
	economy.banks.companies.Get(cast.target).record.court = CourtRestriction::None;

	/* The bidder goes before the court: its offer ends and nothing is repaid (its creditors are stayed). */
	economy.Execute(TestTenderEconomy::Launch(cast.bidder, cast.target, Pence(1'200), 8'500, BasisPoints{5'000}, Lender::MeridianCapital, 80'000));
	economy.Apply(economy.book.VoidBidsOf(cast.bidder, models));
	CHECK(economy.book.offers.empty());
	CHECK(economy.Drawn(cast.bidder, Lender::MeridianCapital) == 80'000);
	CHECK(economy.book.GetEscrow(cast.bidder) == 0);
}
