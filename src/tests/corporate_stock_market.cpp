/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_stock_market.cpp Scenario tests of the stock exchange model, without the game.
 *
 * A small test economy plays the part of the game: it keeps every company's cash, the public's and
 * the brokers' money, books the settlements and values the companies. After every operation it
 * checks the share registry invariants, and the total of all money (companies, founders' fortunes,
 * retired founders, the public, fees) is checked to be exactly conserved.
 */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../corporate/climate_balance.h"
#include "../corporate/stock_market.h"

#include "../safeguards.h"

static const CompanyID ALPHA{0}; ///< A mid-sized company that goes public.
static const CompanyID BETA{1}; ///< A rich company that builds stakes.
static const CompanyID GAMMA{2}; ///< A third company, for cross-holdings and collusion.

/** Money per company, indexed by company. */
using CompanyMoney = TypedIndexContainer<std::array<Money, MAX_COMPANIES>, CompanyID>;

/** A deterministic random number generator for the tests: a 64 bit LCG returning its upper half. */
class StockTestRandom {
public:
	/**
	 * Create a generator.
	 * @param seed The seed.
	 */
	explicit StockTestRandom(uint64_t seed) : state(seed) {}

	/**
	 * Draw the next number.
	 * @return A full-range 32 bit number.
	 */
	uint32_t Next()
	{
		this->state = this->state * 6364136223846793005ULL + 1442695040888963407ULL;
		return static_cast<uint32_t>(this->state >> 32);
	}

private:
	uint64_t state; ///< State of the generator.
};

/** Quarters of accounts every company of the test economy has. */
static constexpr int64_t ACCOUNT_QUARTERS = 12;

/** The game, as far as the stock exchange model sees it. */
class TestEconomy {
public:
	StockMarket market; ///< The model under test.
	CompanyMoney cash{}; ///< Every company's cash.
	CompanyMoney vehicles{}; ///< Every company's vehicle value.
	CompanyMoney quarterly_profit{}; ///< Every company's profit per quarter: of the quarter in progress, which CloseQuarter() books.
	TypedIndexContainer<std::array<std::array<Money, STOCK_PROFIT_QUARTERS>, MAX_COMPANIES>, CompanyID> profit_history{}; ///< Every company's profit of its last complete quarters, the most recent first.
	CompanyMoney loans{}; ///< Every company's loan; its cash includes what it borrowed.
	Money public_money = 0; ///< Net money the public received.
	Money fees = 0; ///< Fees collected.
	BasisPoints multiple{120'000}; ///< Market multiple.
	std::vector<StakeChange> stake_changes; ///< Every threshold crossing so far.

	/**
	 * Found a company. Its accounts have twelve quarters at its profit (Fundamentals()), and its
	 * retained earnings are those twelve quarters' profits: as if it had earned them since it was founded.
	 * @param company The company.
	 * @param initial_cash Its cash.
	 * @param vehicle_value Value of its vehicles.
	 * @param profit Its profit per quarter.
	 */
	void Found(CompanyID company, Money initial_cash, Money vehicle_value, Money profit)
	{
		this->market.AddCompany(company);
		this->cash[company] = initial_cash;
		this->vehicles[company] = vehicle_value;
		this->quarterly_profit[company] = profit;
		this->profit_history[company].fill(profit);
		this->market.SetRetainedEarnings(company, MulDivSaturating(static_cast<int64_t>(profit), ACCOUNT_QUARTERS, 1, Rounding::Down));
		this->RevalueAll();
	}

	/**
	 * Get a company's fundamentals.
	 * @param company The company.
	 * @return Its fundamentals with three years of accounts.
	 */
	CompanyFundamentals Fundamentals(CompanyID company) const
	{
		CompanyFundamentals fundamentals;
		fundamentals.vehicle_value = this->vehicles[company];
		fundamentals.cash = this->cash[company];
		fundamentals.debt = this->loans[company];
		fundamentals.quarterly_profit = this->profit_history[company];
		fundamentals.quarters = ACCOUNT_QUARTERS;
		return fundamentals;
	}

	/** Value every company, as the monthly revaluation does. */
	void RevalueAll()
	{
		for (CompanyID company = CompanyID::Begin(); company < MAX_COMPANIES; ++company) {
			if (this->market.HasCompany(company)) this->market.Revalue(company, this->Fundamentals(company), this->multiple);
		}
	}

	/**
	 * Get all money in the test economy: companies, founders, retired founders, the public and the fees.
	 * @return The total; constant over every operation.
	 */
	Money TotalMoney() const
	{
		Money total = this->public_money + this->fees;
		for (CompanyID company = CompanyID::Begin(); company < MAX_COMPANIES; ++company) {
			total += this->cash[company];
			if (this->market.HasCompany(company)) total += this->market.Get(company).fortune;
		}
		for (const RetiredFounder &founder : this->market.retired_founders) total += founder.net_worth;
		return total;
	}

	/**
	 * Book a settlement and check it balances exactly.
	 * @param settlement The settlement.
	 */
	void Apply(const StockSettlement &settlement)
	{
		Money balance = 0;
		for (const StockCashFlow &flow : settlement.flows) {
			balance += flow.amount;
			switch (flow.party) {
				case StockParty::Company: this->cash[flow.company] += flow.amount; break;
				case StockParty::Public: this->public_money += flow.amount; break;
				case StockParty::Fees: this->fees += flow.amount; break;
				case StockParty::Founder: break; // The model updated the fortune itself.
			}
		}
		CHECK(balance == 0);
		this->stake_changes.insert(this->stake_changes.end(), settlement.stake_changes.begin(), settlement.stake_changes.end());
		this->RevalueAll();
		this->CheckInvariants();
	}

	/** Check the invariants of the share registry. */
	void CheckInvariants() const
	{
		const std::optional<std::string> problem = this->market.FindInconsistency();
		INFO(problem.value_or("consistent"));
		CHECK_FALSE(problem.has_value());
	}

	/**
	 * Make a capital request.
	 * @param company The company.
	 * @param action The action.
	 * @param amount The amount.
	 * @return The request.
	 */
	StockCapitalRequest CapitalRequest(CompanyID company, StockCapitalAction action, int64_t amount) const
	{
		return {company, action, amount, this->Fundamentals(company), this->cash[company], this->multiple};
	}

	/**
	 * Quote and, if allowed, execute a capital action.
	 * @param company The company.
	 * @param action The action.
	 * @param amount The amount.
	 * @return The quote.
	 */
	StockQuote Capital(CompanyID company, StockCapitalAction action, int64_t amount)
	{
		const StockCapitalRequest request = this->CapitalRequest(company, action, amount);
		const StockQuote quote = this->market.QuoteCapitalAction(request);
		if (quote.IsAllowed()) {
			const Money cash_before = this->cash[company];
			this->Apply(this->market.ExecuteCapitalAction(request));
			CHECK(this->cash[company] - cash_before == quote.cash);
		}
		return quote;
	}

	/**
	 * Quote and, if allowed, execute a trade.
	 * @param trader The trader.
	 * @param action Buy or sell.
	 * @param issuer The issuer.
	 * @param shares The shares.
	 * @return The quote.
	 */
	StockQuote Trade(CompanyID trader, StockTradeAction action, CompanyID issuer, int64_t shares)
	{
		const StockTradeRequest request{trader, action, issuer, ShareCount{shares}, this->cash[trader]};
		const StockQuote quote = this->market.QuoteTrade(request);
		if (quote.IsAllowed()) {
			const Money cash_before = this->cash[trader];
			this->Apply(this->market.ExecuteTrade(request));
			CHECK(this->cash[trader] - cash_before == quote.cash);
		}
		return quote;
	}

	/**
	 * Quote and, if allowed, execute a merger, including what the shell does: the acquirer takes the target's cash.
	 * @param acquirer The acquirer.
	 * @param target The target.
	 * @return The quote.
	 */
	StockQuote Merge(CompanyID acquirer, CompanyID target)
	{
		StockMergerRequest request{acquirer, target, this->Fundamentals(target), this->cash[acquirer], this->multiple};
		request.target_cash = this->cash[target];
		const StockQuote quote = this->market.QuoteMerger(request);
		if (quote.IsAllowed()) {
			RetiredFounder identity;
			identity.exit = FounderExit::Merger;
			const StockSettlement settlement = this->market.ExecuteMerger(request, identity);
			this->cash[acquirer] += this->cash[target];
			this->cash[target] = 0;
			this->vehicles[acquirer] += this->vehicles[target];
			this->vehicles[target] = 0;
			this->Apply(settlement);
		}
		return quote;
	}

	/**
	 * Let days pass without noise.
	 * @param days Number of days.
	 */
	void Days(int days)
	{
		for (int day = 0; day < days; day++) {
			for (CompanyID company = CompanyID::Begin(); company < MAX_COMPANIES; ++company) {
				if (this->market.HasCompany(company)) this->market.AdvanceDay(company, BasisPoints{0});
			}
		}
	}

	/**
	 * Let months pass (monthly volumes, cooling-off, monthly closes).
	 * @param months Number of months.
	 */
	void Months(int months)
	{
		for (int month = 0; month < months; month++) this->market.AdvanceMonth();
	}

	/**
	 * Pay a company's dividend.
	 * @param company The company.
	 * @return The result.
	 */
	DividendResult Dividend(CompanyID company)
	{
		const DividendResult result = this->market.PayDividend(company, this->cash[company], false);
		if (result.paid) this->Apply(result.settlement);
		return result;
	}

	/** Let a month of thirty days pass. */
	void NextMonth()
	{
		this->Days(30);
		this->Months(1);
	}

	/**
	 * Close a quarter, as the shell does: every company's profit of the quarter is retained, the
	 * quarters of profit adjustments shift, the companies are valued and the market reacts.
	 * @param keep_cash Whether the profit stays in the company as cash; otherwise it is spent (on
	 *                  track, say), so the book value stays as it was.
	 */
	void CloseQuarter(bool keep_cash = true)
	{
		this->market.ShiftQuarter();
		for (CompanyID company = CompanyID::Begin(); company < MAX_COMPANIES; ++company) {
			if (!this->market.HasCompany(company)) continue;
			auto &history = this->profit_history[company];
			std::copy_backward(history.begin(), history.end() - 1, history.end());
			history[0] = this->quarterly_profit[company];
			this->market.RetainQuarterProfit(company, this->quarterly_profit[company]);
			if (keep_cash) this->cash[company] += this->quarterly_profit[company];
		}
		this->RevalueAll();
		for (CompanyID company = CompanyID::Begin(); company < MAX_COMPANIES; ++company) {
			if (this->market.HasCompany(company)) this->market.ReactToResults(company, this->Fundamentals(company));
		}
	}

	/**
	 * Get the net worth of a company's founder: the score.
	 * @param company The company.
	 * @return The net worth.
	 */
	Money Score(CompanyID company) const
	{
		return this->market.GetFounderNetWorth(company);
	}

	/**
	 * Buy shares of an issuer month by month, as much as allowed, until a stake is reached.
	 * @param trader The buyer.
	 * @param issuer The issuer.
	 * @param target_shares The stake to reach.
	 */
	void BuildStake(CompanyID trader, CompanyID issuer, int64_t target_shares)
	{
		for (int month = 0; month < 1'000 && this->market.Get(issuer).holdings[trader] < target_shares; month++) {
			const StockRange range = this->market.GetTradeRange({trader, StockTradeAction::Buy, issuer, ShareCount{0}, this->cash[trader]});
			REQUIRE_FALSE(range.IsEmpty());
			const int64_t missing = target_shares - this->market.Get(issuer).holdings[trader].base();
			REQUIRE(this->Trade(trader, StockTradeAction::Buy, issuer, std::min(range.max, missing)).IsAllowed());
			this->NextMonth();
		}
		REQUIRE(this->market.Get(issuer).holdings[trader] >= target_shares);
	}
};

/**
 * Take a company public with the largest IPO and two follow-on issues, so that more than half of its shares are outside the founder's hands.
 * @param economy The test economy.
 * @param company The company.
 */
static void FloatMajority(TestEconomy &economy, CompanyID company)
{
	const StockRange ipo = economy.market.GetCapitalActionRange(economy.CapitalRequest(company, StockCapitalAction::Ipo, 0));
	REQUIRE(economy.Capital(company, StockCapitalAction::Ipo, ipo.max).IsAllowed());
	for (int year = 0; year < 2; year++) {
		economy.market.StartYear();
		const StockRange issue = economy.market.GetCapitalActionRange(economy.CapitalRequest(company, StockCapitalAction::Issue, 0));
		REQUIRE(economy.Capital(company, StockCapitalAction::Issue, issue.max).IsAllowed());
	}
	REQUIRE(economy.market.Get(company).founder_shares.base() * 2 < economy.market.Get(company).total_shares.base());
}

TEST_CASE("Stock market - a new company is unlisted with founder shares only", "[corporate]")
{
	TestEconomy economy;
	economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
	const StockIssuer &issuer = economy.market.Get(ALPHA);
	CHECK_FALSE(issuer.listed);
	CHECK(issuer.total_shares == STOCK_FOUNDER_SHARES);
	CHECK(issuer.founder_shares == STOCK_FOUNDER_SHARES);
	CHECK(issuer.public_shares == 0);
	CHECK(issuer.fortune == 0);

	/* While unlisted the founder's net worth is the private value: the book value (vehicles at sale
	 * value plus cash) and the earnings value (60 % of 200k a year at 12x) less the private discount. */
	CHECK(issuer.valuation.book_value == 1'500'000);
	CHECK(economy.market.GetFounderNetWorth(ALPHA) == 1'500'000 + 1'440'000 - ApplyBasisPoints(1'440'000, STOCK_PRIVATE_COMPANY_DISCOUNT, Rounding::Up));
	/* Unlisted companies cannot be traded, issue or buy back. */
	economy.Found(BETA, 5'000'000, 0, 0);
	CHECK(economy.Trade(BETA, StockTradeAction::Buy, ALPHA, 10).refusal == StockRefusal::NotListed);
	CHECK(economy.Capital(ALPHA, StockCapitalAction::Issue, 10).refusal == StockRefusal::NotListed);
	CHECK(economy.Capital(ALPHA, StockCapitalAction::Buyback, 10).refusal == StockRefusal::NotListed);
}

TEST_CASE("Stock market - IPO eligibility and terms", "[corporate]")
{
	TestEconomy economy;
	economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
	const Money total = economy.TotalMoney();

	StockCapitalRequest young = economy.CapitalRequest(ALPHA, StockCapitalAction::Ipo, 1'000);
	young.fundamentals.quarters = STOCK_IPO_MIN_QUARTERS - 1;
	CHECK(economy.market.QuoteCapitalAction(young).refusal == StockRefusal::AccountsTooShort);

	StockCapitalRequest broke = economy.CapitalRequest(ALPHA, StockCapitalAction::Ipo, 1'000);
	broke.fundamentals.debt = 2'000'000;
	CHECK(economy.market.QuoteCapitalAction(broke).refusal == StockRefusal::BookValueNotPositive);

	CHECK(economy.Capital(ALPHA, StockCapitalAction::Ipo, 526).refusal == StockRefusal::IpoSizeOutOfRange);
	CHECK(economy.Capital(ALPHA, StockCapitalAction::Ipo, 6'667).refusal == StockRefusal::IpoSizeOutOfRange);
	const StockRange range = economy.market.GetCapitalActionRange(economy.CapitalRequest(ALPHA, StockCapitalAction::Ipo, 0));
	CHECK(range.min == 527);
	CHECK(range.max == 6'666);

	/* Fair value: 1.5M book + 60 % of 200k * 12 = 2.94M, 294 per share; offer at 90 %, 3 % fee. */
	const SharePrice fair_value = economy.market.Get(ALPHA).valuation.fair_value;
	CHECK(fair_value == SharePrice{294 * SHARE_PRICE_SCALE});
	const StockQuote quote = economy.Capital(ALPHA, StockCapitalAction::Ipo, 4'000);
	REQUIRE(quote.IsAllowed());
	CHECK(quote.price == SharePrice{2646 * SHARE_PRICE_SCALE / 10});
	CHECK(quote.value == 1'058'400);
	CHECK(quote.fee == 31'752);
	CHECK(quote.cash == 1'058'400 - 31'752);
	CHECK(economy.public_money == -1'058'400);
	CHECK(economy.fees == 31'752);
	CHECK(economy.TotalMoney() == total);

	const StockIssuer &issuer = economy.market.Get(ALPHA);
	CHECK(issuer.listed);
	CHECK(issuer.total_shares == 14'000);
	CHECK(issuer.public_shares == 4'000);
	/* The shares open at the market value of the listed company: its fair value with the proceeds. The
	 * public's new shares are worth more than it paid (the IPO is priced to sell), but nobody else can
	 * buy at the offer price. */
	CHECK(quote.price_after == GetPricePerShare(2'940'000 + quote.cash, ShareCount{14'000}, Rounding::Down));
	CHECK(issuer.GetSettledPrice() == quote.price_after);
	CHECK(issuer.valuation.fair_value == quote.price_after);
	CHECK(issuer.GetSettledPrice() > quote.price);
	CHECK(economy.Capital(ALPHA, StockCapitalAction::Ipo, 1'000).refusal == StockRefusal::AlreadyListed);
	/* An IPO of 4000 of 14'000 leaves no follow-on allowance this year. */
	CHECK(economy.Capital(ALPHA, StockCapitalAction::Issue, 1).refusal == StockRefusal::IssueAllowanceExceeded);
}

TEST_CASE("Stock market - lifecycle: IPO, trading, dividends, stake building and merger", "[corporate]")
{
	TestEconomy economy;
	economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
	economy.Found(BETA, 20'000'000, 2'000'000, 300'000);
	const Money total = economy.TotalMoney();

	FloatMajority(economy, ALPHA);
	CHECK(economy.TotalMoney() == total);
	economy.Days(30);

	/* Dividends: 0.50 per share. */
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::SetDividend, SHARE_PRICE_SCALE / 2).IsAllowed());
	const ShareCount alpha_total = economy.market.Get(ALPHA).total_shares;
	const Money public_before = economy.public_money;
	const DividendResult dividend = economy.Dividend(ALPHA);
	CHECK(dividend.paid);
	CHECK(dividend.total == Money{alpha_total.base() / 2});
	CHECK(economy.market.Get(ALPHA).fortune == Money{STOCK_FOUNDER_SHARES.base() / 2});
	CHECK(economy.public_money - public_before == Money{economy.market.Get(ALPHA).public_shares.base() / 2});
	CHECK(economy.TotalMoney() == total);

	/* Beta builds a controlling stake, 5 % of the shares a month at most; every threshold is announced. */
	const int64_t control = alpha_total.base() / 2 + 1;
	economy.BuildStake(BETA, ALPHA, control);
	std::vector<StakeLevel> levels;
	for (const StakeChange &change : economy.stake_changes) {
		if (change.holder == BETA && change.issuer == ALPHA) levels.push_back(change.after);
	}
	CHECK(levels == std::vector<StakeLevel>{StakeLevel::Disclosure, StakeLevel::Insider, StakeLevel::Tender, StakeLevel::Control});
	CHECK(economy.TotalMoney() == total);

	/* Beta now receives dividends as a shareholder. */
	const Money beta_before = economy.cash[BETA];
	REQUIRE(economy.Dividend(ALPHA).paid);
	CHECK(economy.cash[BETA] - beta_before == GetDividendPayout(economy.market.Get(ALPHA).holdings[BETA], SharePrice{SHARE_PRICE_SCALE / 2}));

	/* Merger: everyone else is bought out at the market (or fair value) plus 15 %, the founder into the fortune. */
	const StockIssuer target = economy.market.Get(ALPHA);
	const SharePrice merger_price = GetMergerPrice(target.GetSettledPrice(), economy.market.Value(ALPHA, economy.Fundamentals(ALPHA), economy.multiple).fair_value);
	const Money fortune_before = target.fortune;
	const Money alpha_cash = economy.cash[ALPHA];
	const StockQuote merger = economy.Merge(BETA, ALPHA);
	REQUIRE(merger.IsAllowed());
	CHECK(merger.price == merger_price);
	CHECK(merger.shares == target.total_shares - target.holdings[BETA]);
	CHECK(merger.value == GetSharesValue(target.founder_shares, merger_price, Rounding::Up) + GetSharesValue(target.public_shares, merger_price, Rounding::Up));
	CHECK_FALSE(economy.market.HasCompany(ALPHA));
	REQUIRE(economy.market.retired_founders.size() == 1);
	CHECK(economy.market.retired_founders[0].company == ALPHA);
	CHECK(economy.market.retired_founders[0].exit == FounderExit::Merger);
	CHECK(economy.market.retired_founders[0].net_worth == fortune_before + GetSharesValue(target.founder_shares, merger_price, Rounding::Up));
	CHECK(economy.cash[ALPHA] == 0);
	CHECK(alpha_cash > 0);
	/* Beta is valued on the earnings of the combined business. */
	CHECK(economy.market.Get(BETA).valuation.annual_earnings == Money{4 * (300'000 + 50'000)});
	CHECK(economy.TotalMoney() == total);
}

TEST_CASE("Stock market - merger settles cross-holdings", "[corporate]")
{
	TestEconomy economy;
	economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
	economy.Found(BETA, 50'000'000, 0, 300'000);
	economy.Found(GAMMA, 10'000'000, 0, 100'000);
	const Money total = economy.TotalMoney();

	REQUIRE(economy.Capital(BETA, StockCapitalAction::Ipo, 4'000).IsAllowed());
	REQUIRE(economy.Capital(GAMMA, StockCapitalAction::Ipo, 4'000).IsAllowed());
	FloatMajority(economy, ALPHA);

	/* Alpha holds shares of Beta (its future acquirer) and of Gamma; Gamma holds shares of Alpha. */
	REQUIRE(economy.Trade(ALPHA, StockTradeAction::Buy, BETA, 300).IsAllowed());
	REQUIRE(economy.Trade(ALPHA, StockTradeAction::Buy, GAMMA, 400).IsAllowed());
	REQUIRE(economy.Trade(GAMMA, StockTradeAction::Buy, ALPHA, 500).IsAllowed());
	economy.NextMonth();
	/* Beta holds 22 % of Gamma, so Alpha's 400 will lift it to the tender threshold of 25 %. */
	economy.BuildStake(BETA, GAMMA, 3'100);
	economy.BuildStake(BETA, ALPHA, economy.market.Get(ALPHA).total_shares.base() / 2 + 1);

	const ShareCount beta_total = economy.market.Get(BETA).total_shares;
	const ShareCount gamma_holds_alpha = economy.market.Get(ALPHA).holdings[GAMMA];
	const Money gamma_cash = economy.cash[GAMMA];
	economy.stake_changes.clear();

	const StockQuote merger = economy.Merge(BETA, ALPHA);
	REQUIRE(merger.IsAllowed());
	/* Gamma was bought out of its holding at the merger price. */
	CHECK(economy.cash[GAMMA] - gamma_cash == GetSharesValue(gamma_holds_alpha, merger.price, Rounding::Up));
	/* Alpha's shares of Beta are cancelled: a company never holds itself. */
	CHECK(economy.market.Get(BETA).total_shares == beta_total - ShareCount{300});
	CHECK(economy.market.Get(BETA).holdings[ALPHA] == 0);
	/* Alpha's shares of Gamma now belong to Beta, and that crossing is announced. */
	CHECK(economy.market.Get(GAMMA).holdings[BETA] == 3'500);
	CHECK(economy.market.Get(GAMMA).holdings[ALPHA] == 0);
	bool announced = false;
	for (const StakeChange &change : economy.stake_changes) {
		if (change.issuer == GAMMA && change.holder == BETA && change.after == StakeLevel::Tender) announced = true;
		CHECK(change.holder != ALPHA);
	}
	CHECK(announced);
	CHECK(economy.TotalMoney() == total);
}

TEST_CASE("Stock market - a merger needs control and the cash for it", "[corporate]")
{
	TestEconomy economy;
	economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
	economy.Found(BETA, 20'000'000, 0, 0);
	FloatMajority(economy, ALPHA);

	const int64_t half = economy.market.Get(ALPHA).total_shares.base() / 2;
	economy.BuildStake(BETA, ALPHA, half);
	if (economy.market.Get(ALPHA).holdings[BETA] == half) {
		CHECK(economy.Merge(BETA, ALPHA).refusal == StockRefusal::NoControl);
	}
	economy.BuildStake(BETA, ALPHA, half + 1);

	const StockMergerRequest poor{BETA, ALPHA, economy.Fundamentals(ALPHA), Money{1'000}, economy.multiple};
	CHECK(economy.market.QuoteMerger(poor).refusal == StockRefusal::NotEnoughCash);
	CHECK(economy.Merge(ALPHA, ALPHA).refusal == StockRefusal::OwnShares);
	CHECK(economy.Merge(ALPHA, BETA).refusal == StockRefusal::NotListed);
}

TEST_CASE("Stock market - a merger is one transaction: the target's own cash pays for the buy-out", "[corporate]")
{
	/* A cash-rich target and an acquirer whose own cash does not pay the buy-out of the minority. */
	TestEconomy economy;
	economy.Found(ALPHA, 6'000'000, 500'000, 50'000);
	economy.Found(BETA, 20'000'000, 0, 0);
	FloatMajority(economy, ALPHA);
	economy.BuildStake(BETA, ALPHA, economy.market.Get(ALPHA).total_shares.base() / 2 + 1);

	StockMergerRequest request{BETA, ALPHA, economy.Fundamentals(ALPHA), Money{0}, economy.multiple};
	const StockQuote cost = economy.market.QuoteMerger(request);
	REQUIRE(cost.refusal == StockRefusal::NotEnoughCash);
	const Money buyout = cost.value;
	REQUIRE(economy.cash[ALPHA] > buyout / 2);

	/* With the target's cash counted the acquirer needs only the rest; a penny less of its own is too little. */
	request.target_cash = buyout / 2;
	request.available_cash = buyout - buyout / 2;
	CHECK(economy.market.QuoteMerger(request).IsAllowed());
	const StockOrderPreview preview = economy.market.PreviewMerger(request);
	CHECK(preview.target_cash_used == buyout / 2);
	CHECK(preview.acquirer_cash_needed == buyout - buyout / 2);
	request.available_cash -= 1;
	CHECK(economy.market.QuoteMerger(request).refusal == StockRefusal::NotEnoughCash);
	CHECK(economy.market.PreviewMerger(request).acquirer_cash_needed == preview.acquirer_cash_needed);
	/* More target cash than the merger costs: it pays all of it, and only that. */
	request.target_cash = buyout * 3;
	request.available_cash = 0;
	CHECK(economy.market.QuoteMerger(request).IsAllowed());
	CHECK(economy.market.PreviewMerger(request).target_cash_used == buyout);
	CHECK(economy.market.PreviewMerger(request).acquirer_cash_needed == 0);

	/* Cash held in escrow for the target's own offers is not its own to spend: the shell passes its cash less the escrow. */
	request.available_cash = 0;
	request.target_cash = buyout - 1;
	CHECK(economy.market.QuoteMerger(request).refusal == StockRefusal::NotEnoughCash);
	/* A repayment to the banks of the acquisition loan is paid as well, from either company's cash. */
	request.target_cash = buyout;
	request.pledge_repayment = 1'000;
	CHECK(economy.market.QuoteMerger(request).refusal == StockRefusal::NotEnoughCash);
	request.available_cash = 1'000;
	CHECK(economy.market.QuoteMerger(request).IsAllowed());
	CHECK(economy.market.PreviewMerger(request).target_cash_used == buyout);
	request.pledge_repayment = 0;
	/* An overdrawn target: the acquirer covers its overdraft as well as the buy-out, so the merged company is not left spending what it does not have. */
	request.target_cash = -50'000;
	request.available_cash = buyout + 49'999;
	CHECK(economy.market.QuoteMerger(request).refusal == StockRefusal::NotEnoughCash);
	CHECK(economy.market.PreviewMerger(request).acquirer_cash_needed == buyout + 50'000);
	CHECK(economy.market.PreviewMerger(request).target_cash_used == 0);
	request.available_cash = buyout + 50'000;
	CHECK(economy.market.QuoteMerger(request).IsAllowed());

	/* Without control, the target's cash is nobody's but the target's. */
	StockMergerRequest stranger{GAMMA, ALPHA, economy.Fundamentals(ALPHA), Money{0}, economy.multiple};
	stranger.target_cash = economy.cash[ALPHA];
	economy.Found(GAMMA, 0, 0, 0);
	CHECK(economy.market.QuoteMerger(stranger).refusal == StockRefusal::NoControl);

	/* Executed: money is conserved, the minority is paid in full, and the merged cash is both cashes less the buy-out. */
	economy.cash[BETA] = std::max<Money>(buyout - economy.cash[ALPHA], 0);
	const Money merged_cash = economy.cash[BETA] + economy.cash[ALPHA] - buyout;
	const Money gamma_cash = economy.cash[GAMMA];
	const Money total_now = economy.TotalMoney();
	REQUIRE(economy.Merge(BETA, ALPHA).IsAllowed());
	CHECK(economy.cash[BETA] == merged_cash);
	CHECK(economy.cash[BETA] >= 0);
	CHECK(economy.cash[GAMMA] == gamma_cash);
	CHECK(economy.TotalMoney() == total_now);
	CHECK_FALSE(economy.market.HasCompany(ALPHA));
}

TEST_CASE("Stock market - monthly volume cap", "[corporate]")
{
	TestEconomy economy;
	economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
	economy.Found(BETA, 20'000'000, 0, 0);
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::Ipo, 6'000).IsAllowed());

	const int64_t cap = GetMonthlyVolumeCap(economy.market.Get(ALPHA).total_shares).base();
	CHECK(cap == 800);
	CHECK(economy.Trade(BETA, StockTradeAction::Buy, ALPHA, cap + 1).refusal == StockRefusal::MonthlyVolumeExceeded);
	REQUIRE(economy.Trade(BETA, StockTradeAction::Buy, ALPHA, cap - 100).IsAllowed());
	/* Sales count towards the same volume. */
	REQUIRE(economy.Trade(BETA, StockTradeAction::Sell, ALPHA, 50).IsAllowed());
	CHECK(economy.Trade(BETA, StockTradeAction::Buy, ALPHA, 51).refusal == StockRefusal::MonthlyVolumeExceeded);
	CHECK(economy.Trade(BETA, StockTradeAction::Buy, ALPHA, 50).IsAllowed());
	CHECK(economy.market.GetTradeRange({BETA, StockTradeAction::Buy, ALPHA, ShareCount{0}, economy.cash[BETA]}).IsEmpty());
	/* Days pass, but the volume is per month. */
	economy.Days(30);
	CHECK(economy.Trade(BETA, StockTradeAction::Buy, ALPHA, 1).refusal == StockRefusal::MonthlyVolumeExceeded);
	/* A new month makes the whole volume available again, to the trade and to its range. */
	economy.Months(1);
	CHECK(economy.market.GetTradeRange({BETA, StockTradeAction::Buy, ALPHA, ShareCount{0}, economy.cash[BETA]}).max == cap);
	CHECK(economy.Trade(BETA, StockTradeAction::Buy, ALPHA, cap).IsAllowed());
	CHECK(economy.Trade(BETA, StockTradeAction::Sell, ALPHA, 1).refusal == StockRefusal::MonthlyVolumeExceeded);

	/* The issuer's buybacks have a monthly volume of their own. */
	economy.Months(STOCK_CAPITAL_COOLING_OFF_MONTHS);
	const StockRange buyback = economy.market.GetCapitalActionRange(economy.CapitalRequest(ALPHA, StockCapitalAction::Buyback, 0));
	CHECK(buyback.max == cap);
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::Buyback, cap).IsAllowed());
	CHECK(economy.Capital(ALPHA, StockCapitalAction::Buyback, 1).refusal == StockRefusal::MonthlyVolumeExceeded);
}

TEST_CASE("Stock market - control from nothing takes most of a year, the disclosures months apart", "[corporate]")
{
	TestEconomy economy;
	economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
	economy.Found(BETA, 50'000'000, 0, 0);
	FloatMajority(economy, ALPHA);

	/* Beta buys the whole monthly volume every month and notes when it crosses each threshold. */
	std::vector<std::pair<StakeLevel, int>> crossings;
	int month = 0;
	for (; month < 24 && GetStakeLevel(economy.market.Get(ALPHA).holdings[BETA], economy.market.Get(ALPHA).total_shares) < StakeLevel::Control; month++) {
		economy.stake_changes.clear();
		const StockRange range = economy.market.GetTradeRange({BETA, StockTradeAction::Buy, ALPHA, ShareCount{0}, economy.cash[BETA]});
		REQUIRE_FALSE(range.IsEmpty());
		REQUIRE(economy.Trade(BETA, StockTradeAction::Buy, ALPHA, range.max).IsAllowed());
		for (const StakeChange &change : economy.stake_changes) crossings.emplace_back(change.after, month);
		economy.NextMonth();
	}
	/* Control takes eleven monthly purchases; every threshold is crossed in a month of its own, the last two most of a year after the first. */
	CHECK(month == 11);
	REQUIRE(crossings.size() == 4);
	for (size_t i = 0; i < crossings.size(); i++) CHECK(crossings[i].first == static_cast<StakeLevel>(i + 1));
	for (size_t i = 1; i < crossings.size(); i++) CHECK(crossings[i].second > crossings[i - 1].second);
	CHECK(crossings.back().second - crossings.front().second >= 8);
}

TEST_CASE("Stock market - a buy and sell round trip loses at least the fees", "[corporate]")
{
	for (int days_held : {0, 1, 10}) {
		for (int64_t shares : {1, 10, 300, 400}) {
			TestEconomy economy;
			economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
			economy.Found(BETA, 20'000'000, 0, 0);
			REQUIRE(economy.Capital(ALPHA, StockCapitalAction::Ipo, 6'000).IsAllowed());
			/* Let the price settle at fair value first: drifting towards it after the IPO is market risk, not a round trip. */
			economy.Days(400);
			const Money total = economy.TotalMoney();

			const Money before = economy.cash[BETA];
			const StockQuote buy = economy.Trade(BETA, StockTradeAction::Buy, ALPHA, shares);
			REQUIRE(buy.IsAllowed());
			economy.Days(days_held);
			const StockQuote sell = economy.Trade(BETA, StockTradeAction::Sell, ALPHA, shares);
			REQUIRE(sell.IsAllowed());
			CHECK(economy.cash[BETA] - before <= -(buy.fee + sell.fee));
			CHECK(economy.TotalMoney() == total);
		}
	}
}

TEST_CASE("Stock market - issue then buyback: no round trip through the public", "[corporate]")
{
	TestEconomy economy;
	economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
	const StockQuote ipo = economy.Capital(ALPHA, StockCapitalAction::Ipo, 5'000);
	REQUIRE(ipo.IsAllowed());

	/* Straight after the issue the buyback is refused. */
	CHECK(economy.Capital(ALPHA, StockCapitalAction::Buyback, 100).refusal == StockRefusal::CapitalCoolingOff);
	economy.Months(STOCK_CAPITAL_COOLING_OFF_MONTHS - 1);
	CHECK(economy.Capital(ALPHA, StockCapitalAction::Buyback, 100).refusal == StockRefusal::CapitalCoolingOff);
	economy.Months(1);

	/* Even with the market as cool on the company as it gets, buying the shares back costs more than the issue raised. */
	StockIssuer &issuer = economy.market.issuers.Get(ALPHA);
	issuer.sentiment.mood = BasisPoints{-STOCK_SENTIMENT_MOOD_MAX.base()};
	issuer.sentiment.news = BasisPoints{-STOCK_SENTIMENT_NEWS_MAX.base()};
	const SharePrice net_issue_price = GetPricePerShare(ipo.cash, ipo.shares, Rounding::Down);
	Money spent = 0;
	ShareCount bought{0};
	while (bought < ipo.shares) {
		const StockRange range = economy.market.GetCapitalActionRange(economy.CapitalRequest(ALPHA, StockCapitalAction::Buyback, 0));
		REQUIRE_FALSE(range.IsEmpty());
		const StockQuote buyback = economy.Capital(ALPHA, StockCapitalAction::Buyback, std::min(range.max, (ipo.shares - bought).base()));
		REQUIRE(buyback.IsAllowed());
		CHECK(buyback.price >= net_issue_price);
		spent -= buyback.cash;
		bought += buyback.shares;
		economy.Months(1);
	}
	CHECK(spent > ipo.cash);
	/* And an issue right after a buyback is refused too. */
	economy.market.StartYear();
	CHECK(economy.Capital(ALPHA, StockCapitalAction::Issue, 10).refusal == StockRefusal::CapitalCoolingOff);
}

TEST_CASE("Stock market - pumping the price before an issue does not pay", "[corporate]")
{
	TestEconomy economy;
	economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
	economy.Found(BETA, 20'000'000, 0, 0);
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::Ipo, 2'000).IsAllowed());
	economy.market.StartYear();

	const StockQuote calm = economy.market.QuoteCapitalAction(economy.CapitalRequest(ALPHA, StockCapitalAction::Issue, 1'000));
	REQUIRE(calm.IsAllowed());
	/* A colluding company buys as much as it can: only its own next purchase gets dearer, the price everybody sees does not move. */
	const SharePrice price_before = economy.market.Get(ALPHA).GetSettledPrice();
	const StockRange range = economy.market.GetTradeRange({BETA, StockTradeAction::Buy, ALPHA, ShareCount{0}, economy.cash[BETA]});
	const StockQuote pump = economy.Trade(BETA, StockTradeAction::Buy, ALPHA, range.max);
	REQUIRE(pump.IsAllowed());
	CHECK(pump.price_after > price_before);
	CHECK(economy.market.Get(ALPHA).GetSettledPrice() == price_before);
	/* The issue is priced off fundamentals: the pump changed nothing. */
	const StockQuote pumped = economy.market.QuoteCapitalAction(economy.CapitalRequest(ALPHA, StockCapitalAction::Issue, 1'000));
	CHECK(pumped.price == calm.price);
	CHECK(pumped.cash == calm.cash);
}

TEST_CASE("Stock market - dumping before a buyback or injection does not pay", "[corporate]")
{
	TestEconomy economy;
	economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
	economy.Found(BETA, 20'000'000, 0, 0);
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::Ipo, 6'000).IsAllowed());
	economy.BuildStake(BETA, ALPHA, 2'000);
	economy.Days(60);
	economy.Months(STOCK_CAPITAL_COOLING_OFF_MONTHS);
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::SetDividend, SHARE_PRICE_SCALE).IsAllowed());
	REQUIRE(economy.Dividend(ALPHA).paid);

	const SharePrice fair_value = economy.market.Get(ALPHA).valuation.fair_value;
	/* Beta dumps its holding: its own sales get cheaper, the price everybody sees does not move; and with the market cool on Alpha the price is below fair value. */
	economy.market.issuers.Get(ALPHA).sentiment.mood = BasisPoints{-1'500};
	const SharePrice settled = economy.market.Get(ALPHA).GetSettledPrice();
	const StockRange range = economy.market.GetTradeRange({BETA, StockTradeAction::Sell, ALPHA, ShareCount{0}, economy.cash[BETA]});
	REQUIRE(economy.Trade(BETA, StockTradeAction::Sell, ALPHA, range.max).IsAllowed());
	CHECK(economy.market.Get(ALPHA).GetSettledPrice() == settled);
	CHECK(settled < fair_value);

	const StockQuote buyback = economy.market.QuoteCapitalAction(economy.CapitalRequest(ALPHA, StockCapitalAction::Buyback, 100));
	REQUIRE(buyback.IsAllowed());
	CHECK(buyback.price >= fair_value);

	const StockQuote injection = economy.market.QuoteCapitalAction(economy.CapitalRequest(ALPHA, StockCapitalAction::InjectFortune, 5'000));
	REQUIRE(injection.IsAllowed());
	CHECK(injection.price >= fair_value);
}

TEST_CASE("Stock market - colluding companies cannot extract money from the public", "[corporate]")
{
	TestEconomy economy;
	economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
	economy.Found(BETA, 20'000'000, 0, 0);
	economy.Found(GAMMA, 20'000'000, 0, 0);
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::Ipo, 6'666).IsAllowed());
	const Money colluders = economy.cash[BETA] + economy.cash[GAMMA];
	const Money public_before = economy.public_money;

	/* Beta pumps, Gamma sells into the pump, then they swap roles; a hundred months of it. */
	StockTestRandom random(77);
	for (int day = 0; day < 100; day++) {
		const CompanyID buyer = day % 2 == 0 ? BETA : GAMMA;
		const CompanyID seller = day % 2 == 0 ? GAMMA : BETA;
		const int64_t shares = 1 + random.Next() % 800;
		economy.Trade(buyer, StockTradeAction::Buy, ALPHA, shares);
		const int64_t held = economy.market.Get(ALPHA).holdings[seller].base();
		if (held > 0) economy.Trade(seller, StockTradeAction::Sell, ALPHA, std::min<int64_t>(held, shares));
		economy.NextMonth();
	}
	/* Sell everything left and see where the money went. */
	for (int month = 0; month < 20; month++) {
		for (CompanyID seller : {BETA, GAMMA}) {
			const int64_t held = std::min(economy.market.Get(ALPHA).holdings[seller].base(), GetMonthlyVolumeCap(economy.market.Get(ALPHA).total_shares).base());
			if (held > 0) REQUIRE(economy.Trade(seller, StockTradeAction::Sell, ALPHA, held).IsAllowed());
		}
		economy.NextMonth();
	}
	REQUIRE(economy.market.Get(ALPHA).holdings[BETA] == 0);
	REQUIRE(economy.market.Get(ALPHA).holdings[GAMMA] == 0);
	CHECK(economy.cash[BETA] + economy.cash[GAMMA] < colluders);
	CHECK(economy.public_money + economy.fees >= public_before);
}

TEST_CASE("Stock market - dividends: split, misses and unlisted companies", "[corporate]")
{
	TestEconomy economy;
	economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
	economy.Found(BETA, 20'000'000, 0, 0);
	const Money total = economy.TotalMoney();

	/* Unlisted: all to the founder. */
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::SetDividend, 10 * SHARE_PRICE_SCALE).IsAllowed());
	DividendResult result = economy.Dividend(ALPHA);
	CHECK(result.paid);
	CHECK(result.total == 100'000);
	CHECK(economy.market.Get(ALPHA).fortune == 100'000);
	CHECK(economy.cash[ALPHA] == 900'000);
	CHECK(economy.TotalMoney() == total);

	/* Listed with a company shareholder: founder, public and Beta each get their part, rounded down per holder. */
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::Ipo, 3'333).IsAllowed());
	const StockQuote beta_buy = economy.Trade(BETA, StockTradeAction::Buy, ALPHA, 333);
	REQUIRE(beta_buy.IsAllowed());
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::SetDividend, SHARE_PRICE_SCALE / 4).IsAllowed());
	const Money fortune = economy.market.Get(ALPHA).fortune;
	const Money beta = economy.cash[BETA];
	const Money public_money = economy.public_money;
	const Money alpha = economy.cash[ALPHA];
	result = economy.Dividend(ALPHA);
	REQUIRE(result.paid);
	CHECK(economy.market.Get(ALPHA).fortune - fortune == 2'500); // 10'000 / 4
	CHECK(economy.cash[BETA] - beta == 83); // 333 / 4, rounded down
	CHECK(economy.public_money - public_money == 750); // 3000 / 4
	CHECK(alpha - economy.cash[ALPHA] == result.total);
	CHECK(result.total == 2'500 + 83 + 750);
	CHECK(economy.TotalMoney() == total);
	/* The dividend received and the broker fee are the exchange's own flows, which valuations leave out. */
	CHECK(economy.market.Get(BETA).profit_adjustments[0] == beta_buy.fee - 83);

	/* Not enough cash: the dividend is missed, nothing moves, the record ends and the market cools. */
	economy.market.SetRetainedEarnings(ALPHA, 100'000'000);
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::SetDividend, 1'000 * SHARE_PRICE_SCALE).IsAllowed());
	const BasisPoints sentiment_before = economy.market.Get(ALPHA).GetSentiment();
	result = economy.Dividend(ALPHA);
	CHECK(result.declared);
	CHECK_FALSE(result.paid);
	CHECK(result.covered_by_profits);
	CHECK(result.settlement.flows.empty());
	CHECK(economy.market.Get(ALPHA).dividend_record.streak == 0);
	CHECK(economy.market.Get(ALPHA).GetSentiment().base() == sentiment_before.base() - STOCK_SENTIMENT_DIVIDEND_MISS.base());
	CHECK(economy.market.Get(ALPHA).sentiment.recent.front().kind == SentimentNewsKind::DividendMissed);
	CHECK(economy.market.Get(ALPHA).retained_earnings == 100'000'000);
	CHECK(economy.TotalMoney() == total);
}

TEST_CASE("Stock market - a listing does not create net worth out of nothing", "[corporate]")
{
	/* Value-neutral for an unlisted founder: dividends out of the company and injections into it. (A
	 * token dividend, below the yield that builds a record, so the multiple stays as it is.) */
	TestEconomy economy;
	economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
	const Money private_worth = economy.market.GetFounderNetWorth(ALPHA);
	const Money earnings_value_before = economy.market.Get(ALPHA).valuation.fair_equity - economy.market.Get(ALPHA).valuation.book_value;
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::SetDividend, SHARE_PRICE_SCALE / 2).IsAllowed());
	REQUIRE(economy.Dividend(ALPHA).paid);
	CHECK(economy.market.Get(ALPHA).fortune == 5'000);
	/* The money moved changes nothing; the first quarter of a dividend record adds a sliver to the multiple (a tenth of the earnings paid out, a twelfth of the full length). */
	const BasisPoints bonus = GetDividendRecordAdjustment(economy.market.Get(ALPHA).dividend_record);
	CHECK(bonus == BasisPoints{STOCK_DIVIDEND_RECORD_MAX_BONUS.base() * 1'000 / STOCK_DIVIDEND_RECORD_FULL_PAYOUT.base() / STOCK_DIVIDEND_RECORD_FULL_QUARTERS});
	const Money gain = economy.market.GetFounderNetWorth(ALPHA) - private_worth;
	CHECK(gain >= 0);
	CHECK(gain <= ApplyBasisPoints(earnings_value_before, bonus, Rounding::Up));
	const Money with_record = economy.market.GetFounderNetWorth(ALPHA);
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::InjectFortune, 5'000).IsAllowed());
	CHECK(economy.market.GetFounderNetWorth(ALPHA) == with_record);

	/* The private value is the fair value less the discount on the earnings value only. */
	TestEconomy fresh;
	fresh.Found(ALPHA, 1'000'000, 500'000, 50'000);
	const Valuation &valuation = fresh.market.Get(ALPHA).valuation;
	const Money earnings_value = valuation.fair_equity - valuation.book_value;
	REQUIRE(earnings_value > 0);
	CHECK(private_worth == valuation.fair_equity - ApplyBasisPoints(earnings_value, STOCK_PRIVATE_COMPANY_DISCOUNT, Rounding::Up));

	/* Listing: the shares open at the new fair value, so the founder has gained at once at most the
	 * private discount, less the IPO's discount and fee on the new shares, and the price does not drift
	 * afterwards. The largest IPO dilutes more than the discount gives. */
	for (const bool largest : {false, true}) {
		TestEconomy listing;
		listing.Found(ALPHA, 1'000'000, 500'000, 50'000);
		const Money before = listing.market.GetFounderNetWorth(ALPHA);
		const StockRange range = listing.market.GetCapitalActionRange(listing.CapitalRequest(ALPHA, StockCapitalAction::Ipo, 0));
		REQUIRE(listing.Capital(ALPHA, StockCapitalAction::Ipo, largest ? range.max : range.min).IsAllowed());
		const Money opened = listing.market.GetFounderNetWorth(ALPHA);
		listing.Days(365);
		listing.Months(12);
		const Money settled = listing.market.GetFounderNetWorth(ALPHA);
		CHECK(settled == opened);
		CHECK(settled - before <= ApplyBasisPoints(earnings_value, STOCK_PRIVATE_COMPANY_DISCOUNT, Rounding::Up));
		if (largest) {
			CHECK(settled < before);
		} else {
			CHECK(settled > before);
		}
	}
}

TEST_CASE("Stock market - founder capital injection", "[corporate]")
{
	TestEconomy economy;
	economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
	const Money total = economy.TotalMoney();
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::SetDividend, 50 * SHARE_PRICE_SCALE).IsAllowed());
	REQUIRE(economy.Dividend(ALPHA).paid);
	REQUIRE(economy.market.Get(ALPHA).fortune == 500'000);

	/* Unlisted: the founder owns everything already, so no shares are issued. */
	CHECK(economy.Capital(ALPHA, StockCapitalAction::InjectFortune, 500'001).refusal == StockRefusal::NotEnoughFortune);
	StockQuote quote = economy.Capital(ALPHA, StockCapitalAction::InjectFortune, 200'000);
	REQUIRE(quote.IsAllowed());
	CHECK(quote.shares == 0);
	CHECK(economy.market.Get(ALPHA).fortune == 300'000);
	CHECK(economy.market.Get(ALPHA).total_shares == STOCK_FOUNDER_SHARES);
	CHECK(economy.TotalMoney() == total);

	/* Listed: new founder shares at the higher of market price and fair value; whole shares only. */
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::Ipo, 2'000).IsAllowed());
	const StockIssuer &issuer = economy.market.Get(ALPHA);
	const SharePrice price = std::max(issuer.GetSettledPrice(), economy.market.Value(ALPHA, economy.Fundamentals(ALPHA), economy.multiple).fair_value);
	const Money net_worth = economy.market.GetFounderNetWorth(ALPHA);
	quote = economy.Capital(ALPHA, StockCapitalAction::InjectFortune, 100'000);
	REQUIRE(quote.IsAllowed());
	CHECK(quote.price == price);
	CHECK(quote.shares == ShareCount{MulDivSaturating(100'000, SHARE_PRICE_SCALE, price.base(), Rounding::Down)});
	CHECK(quote.value <= 100'000);
	CHECK(economy.market.Get(ALPHA).founder_shares == STOCK_FOUNDER_SHARES + quote.shares);
	/* At the moment of the injection the founder's net worth does not jump: money became shares at no less than market. */
	CHECK(economy.market.GetFounderNetWorth(ALPHA) <= net_worth);
	CHECK(economy.TotalMoney() == total);
	CHECK(economy.Capital(ALPHA, StockCapitalAction::InjectFortune, 1).refusal == StockRefusal::AmountTooSmall);
}

TEST_CASE("Stock market - holdings are valued at fair value, so trades cannot inflate a holder", "[corporate]")
{
	TestEconomy economy;
	economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
	economy.Found(BETA, 20'000'000, 0, 0);
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::Ipo, 6'000).IsAllowed());
	REQUIRE(economy.Trade(BETA, StockTradeAction::Buy, ALPHA, 800).IsAllowed());

	const SharePrice fair_value = economy.market.Get(ALPHA).valuation.fair_value;
	CHECK(economy.market.GetHoldingsFairValue(BETA) == GetSharesValue(ShareCount{800}, fair_value, Rounding::Down));
	/* Buying more moves neither the issuer's fair value, nor its settled price, nor what the shares count for. */
	economy.Months(1);
	REQUIRE(economy.Trade(BETA, StockTradeAction::Buy, ALPHA, 800).IsAllowed());
	CHECK(economy.market.Get(ALPHA).valuation.fair_value == fair_value);
	CHECK(economy.market.GetHoldingsFairValue(BETA) == GetSharesValue(ShareCount{1'600}, fair_value, Rounding::Down));
	CHECK(economy.market.GetHoldingsMarketValue(BETA) == economy.market.GetHoldingsFairValue(BETA));
}

TEST_CASE("Stock market - removal of companies", "[corporate]")
{
	TestEconomy economy;
	economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
	economy.Found(BETA, 20'000'000, 0, 0);
	economy.Found(GAMMA, 20'000'000, 0, 0);
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::Ipo, 6'000).IsAllowed());
	REQUIRE(economy.Capital(BETA, StockCapitalAction::Ipo, 6'000).IsAllowed());
	REQUIRE(economy.Trade(GAMMA, StockTradeAction::Buy, ALPHA, 500).IsAllowed());
	REQUIRE(economy.Trade(BETA, StockTradeAction::Buy, ALPHA, 500).IsAllowed());
	REQUIRE(economy.Trade(ALPHA, StockTradeAction::Buy, BETA, 700).IsAllowed());
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::SetDividend, SHARE_PRICE_SCALE).IsAllowed());
	REQUIRE(economy.Dividend(ALPHA).paid);
	const Money fortune = economy.market.Get(ALPHA).fortune;

	/* Bankruptcy sale: Alpha's holding of Beta goes to Gamma, the buyer; Alpha's own shares are written off. */
	TestEconomy sale = economy;
	RetiredFounder identity;
	identity.exit = FounderExit::Acquisition;
	sale.Apply(sale.market.SettleAcquisition(ALPHA, GAMMA, identity));
	CHECK_FALSE(sale.market.HasCompany(ALPHA));
	CHECK(sale.market.Get(BETA).holdings[GAMMA] == 700);
	CHECK(sale.market.retired_founders.back().net_worth == fortune);
	CHECK(sale.market.retired_founders.back().exit == FounderExit::Acquisition);

	/* Closure: Alpha's holding of Beta returns to the public. */
	const ShareCount beta_public = economy.market.Get(BETA).public_shares;
	identity.exit = FounderExit::Bankruptcy;
	economy.market.RemoveCompany(ALPHA, identity);
	economy.CheckInvariants();
	CHECK(economy.market.Get(BETA).public_shares == beta_public + ShareCount{700});
	CHECK(economy.market.Get(BETA).holdings[ALPHA] == 0);
	CHECK(economy.market.GetHoldingsFairValue(GAMMA) == 0);
	CHECK(economy.market.retired_founders.back().exit == FounderExit::Bankruptcy);
}

TEST_CASE("Stock market - retired founders keep the richest when full", "[corporate]")
{
	StockMarket market;
	for (size_t i = 0; i < STOCK_RETIRED_FOUNDERS_MAX + 5; i++) {
		market.AddCompany(ALPHA);
		market.issuers.Get(ALPHA).fortune = static_cast<int64_t>((i * 37) % 101);
		market.RemoveCompany(ALPHA, RetiredFounder{});
	}
	CHECK(market.retired_founders.size() == STOCK_RETIRED_FOUNDERS_MAX);
	Money poorest = Money::max();
	for (const RetiredFounder &founder : market.retired_founders) poorest = std::min(poorest, founder.net_worth);
	CHECK(poorest > 0);
}

TEST_CASE("Stock market - a long random walk stays within its bounds around the fair value", "[corporate]")
{
	TestEconomy economy;
	economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::Ipo, 4'000).IsAllowed());

	StockTestRandom random(4242);
	const BasisPoints amplitude = GetDailyNoiseAmplitude(ClimatePhase::Depression);
	int64_t deviation_sum = 0;
	int64_t worst = 0;
	int samples = 0;
	for (int day = 0; day < 40 * 360; day++) {
		if (day % 90 == 0) {
			/* Quarterly results swing between losses and strong profits. */
			economy.quarterly_profit[ALPHA] = static_cast<int64_t>(random.Next() % 400'000) - 100'000;
			economy.CloseQuarter();
		}
		if (day % 30 == 29) economy.Months(1);
		economy.market.AdvanceDay(ALPHA, DrawDailyNoise(random.Next(), amplitude));
		const StockIssuer &issuer = economy.market.Get(ALPHA);
		const SharePrice price = issuer.GetSettledPrice();
		REQUIRE(price >= STOCK_MIN_PRICE);
		REQUIRE(price <= STOCK_MAX_PRICE);
		/* The price is the fair value times the sentiment, and the sentiment stays within its bounds. */
		REQUIRE(price == GetSettledPrice(issuer.valuation.fair_value, issuer.GetSentiment()));
		const int64_t deviation = std::abs(GetPriceGap(price, issuer.valuation.fair_value).base());
		REQUIRE(deviation <= STOCK_SENTIMENT_MAX.base() + 1);
		deviation_sum += deviation;
		worst = std::max(worst, deviation);
		samples++;
	}
	/* Mispriced, often by many percent, for years: but never further than the bounds. */
	INFO("mean deviation " << deviation_sum / samples << " bp, worst " << worst << " bp");
	CHECK(deviation_sum / samples > 200);
	CHECK(worst > 1'000);
	CHECK(economy.market.Get(ALPHA).daily_closes.size() == STOCK_HISTORY_DAYS);
	economy.CheckInvariants();
}

TEST_CASE("Stock market - an empty range says why no amount is possible", "[corporate]")
{
	TestEconomy economy;
	economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
	economy.Found(BETA, 5'000'000, 0, 0);
	auto capital_range = [&](StockCapitalAction action) { return economy.market.GetCapitalActionRange(economy.CapitalRequest(ALPHA, action, 0)); };
	auto trade_range = [&](CompanyID trader, StockTradeAction action, CompanyID issuer) { return economy.market.GetTradeRange({trader, action, issuer, ShareCount{0}, economy.cash[trader]}); };

	/* Unlisted: no issue, buyback or trade; no fortune to inject. */
	CHECK(capital_range(StockCapitalAction::Issue).refusal == StockRefusal::NotListed);
	CHECK(capital_range(StockCapitalAction::Buyback).refusal == StockRefusal::NotListed);
	CHECK(capital_range(StockCapitalAction::InjectFortune).refusal == StockRefusal::NotEnoughFortune);
	CHECK(trade_range(BETA, StockTradeAction::Buy, ALPHA).refusal == StockRefusal::NotListed);
	CHECK(trade_range(ALPHA, StockTradeAction::Buy, ALPHA).refusal == StockRefusal::OwnShares);
	CHECK(economy.market.GetCapitalActionRange(economy.CapitalRequest(CompanyID{7}, StockCapitalAction::Ipo, 0)).refusal == StockRefusal::InvalidCompany);

	/* Too young to list: the reason of the smallest IPO. */
	StockCapitalRequest young = economy.CapitalRequest(ALPHA, StockCapitalAction::Ipo, 0);
	young.fundamentals.quarters = STOCK_IPO_MIN_QUARTERS - 1;
	CHECK(economy.market.GetCapitalActionRange(young).refusal == StockRefusal::AccountsTooShort);

	/* A possible range has no refusal; the dividend range is never empty. */
	const StockRange ipo = capital_range(StockCapitalAction::Ipo);
	CHECK_FALSE(ipo.IsEmpty());
	CHECK(ipo.refusal == StockRefusal::None);
	CHECK(capital_range(StockCapitalAction::SetDividend).refusal == StockRefusal::None);

	/* Listed with the whole allowance used: no issue this year; no buyback during the cooling-off. */
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::Ipo, ipo.max).IsAllowed());
	CHECK(capital_range(StockCapitalAction::Issue).refusal == StockRefusal::IssueAllowanceExceeded);
	CHECK(capital_range(StockCapitalAction::Buyback).refusal == StockRefusal::CapitalCoolingOff);
	CHECK(trade_range(BETA, StockTradeAction::Sell, ALPHA).refusal == StockRefusal::NotEnoughShares);
	/* Once this month's volume is used up, that is the reason. */
	const StockRange buy = trade_range(BETA, StockTradeAction::Buy, ALPHA);
	REQUIRE_FALSE(buy.IsEmpty());
	REQUIRE(economy.Trade(BETA, StockTradeAction::Buy, ALPHA, buy.max).IsAllowed());
	CHECK(trade_range(BETA, StockTradeAction::Buy, ALPHA).refusal == StockRefusal::MonthlyVolumeExceeded);
	/* Without cash, not a single share. */
	economy.Found(GAMMA, 0, 0, 0);
	CHECK(trade_range(GAMMA, StockTradeAction::Buy, ALPHA).refusal == StockRefusal::NotEnoughCash);
}

/**
 * Check that a preview quoted exactly what the action quotes.
 * @param preview The preview.
 * @param quote The quote of the same action.
 */
static void CheckPreviewQuote(const StockOrderPreview &preview, const StockQuote &quote)
{
	CHECK(preview.quote.refusal == quote.refusal);
	CHECK(preview.quote.shares == quote.shares);
	CHECK(preview.quote.price == quote.price);
	CHECK(preview.quote.value == quote.value);
	CHECK(preview.quote.fee == quote.fee);
	CHECK(preview.quote.cash == quote.cash);
	CHECK(preview.quote.price_after == quote.price_after);
}

/**
 * Check a preview's threshold crossings against an execution's.
 * @param preview The preview.
 * @param executed The crossings of the execution.
 */
static void CheckPreviewStakes(const StockOrderPreview &preview, const std::vector<StakeChange> &executed)
{
	REQUIRE(preview.stake_changes.size() == executed.size());
	for (size_t i = 0; i < executed.size(); i++) {
		CHECK(preview.stake_changes[i].issuer == executed[i].issuer);
		CHECK(preview.stake_changes[i].holder == executed[i].holder);
		CHECK(preview.stake_changes[i].before == executed[i].before);
		CHECK(preview.stake_changes[i].after == executed[i].after);
	}
}

TEST_CASE("Stock market - a preview is exactly what the execution does, and changes nothing", "[corporate]")
{
	TestEconomy economy;
	economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
	economy.Found(BETA, 50'000'000, 2'000'000, 300'000);
	auto founder_stake = [&](CompanyID company) { return GetStakeShare(economy.market.Get(company).founder_shares, economy.market.Get(company).total_shares); };

	/* IPO; the price before is the private value per share on the same accounts. */
	const SharePrice private_price = economy.market.Get(ALPHA).GetSettledPrice();
	const StockOrderPreview ipo_preview = economy.market.PreviewCapitalAction(economy.CapitalRequest(ALPHA, StockCapitalAction::Ipo, 4'000));
	CHECK(economy.market.Get(ALPHA).total_shares == STOCK_FOUNDER_SHARES);
	CHECK_FALSE(economy.market.Get(ALPHA).listed);
	CHECK(ipo_preview.settled_price_before == private_price);
	CHECK(ipo_preview.settled_price_after > SharePrice{0});
	CheckPreviewQuote(ipo_preview, economy.Capital(ALPHA, StockCapitalAction::Ipo, 4'000));
	CHECK(ipo_preview.total_shares_after == economy.market.Get(ALPHA).total_shares);
	CHECK(ipo_preview.founder_stake_after == founder_stake(ALPHA));
	CHECK(ipo_preview.founder_stake_after == BasisPoints{7'142});

	/* A refused action previews its refusal only. */
	const StockOrderPreview refused = economy.market.PreviewCapitalAction(economy.CapitalRequest(ALPHA, StockCapitalAction::Ipo, 1'000));
	CHECK(refused.quote.refusal == StockRefusal::AlreadyListed);
	CHECK(refused.total_shares_after == 0);

	/* A purchase that crosses the disclosure threshold. */
	economy.NextMonth();
	const StockOrderPreview buy_preview = economy.market.PreviewTrade({BETA, StockTradeAction::Buy, ALPHA, ShareCount{700}, economy.cash[BETA]});
	CHECK(economy.market.Get(ALPHA).holdings[BETA] == 0);
	const size_t changes_before = economy.stake_changes.size();
	CheckPreviewQuote(buy_preview, economy.Trade(BETA, StockTradeAction::Buy, ALPHA, 700));
	CheckPreviewStakes(buy_preview, {economy.stake_changes.begin() + static_cast<ptrdiff_t>(changes_before), economy.stake_changes.end()});
	CHECK(buy_preview.actor_stake_after == GetStakeShare(ShareCount{700}, economy.market.Get(ALPHA).total_shares));
	CHECK(buy_preview.actor_level_after == StakeLevel::Disclosure);
	CHECK(buy_preview.founder_stake_after == founder_stake(ALPHA));

	/* A sale. */
	economy.NextMonth();
	const StockOrderPreview sell_preview = economy.market.PreviewTrade({BETA, StockTradeAction::Sell, ALPHA, ShareCount{300}, economy.cash[BETA]});
	CheckPreviewQuote(sell_preview, economy.Trade(BETA, StockTradeAction::Sell, ALPHA, 300));
	CHECK(sell_preview.actor_level_after == StakeLevel::None);

	/* A dividend: the founder's quarterly income and the yield at the current price. */
	const SharePrice dividend{SHARE_PRICE_SCALE / 4};
	const StockOrderPreview dividend_preview = economy.market.PreviewCapitalAction(economy.CapitalRequest(ALPHA, StockCapitalAction::SetDividend, dividend.base()));
	CHECK(economy.market.Get(ALPHA).dividend_per_share == 0);
	CHECK(dividend_preview.founder_income == GetDividendPayout(STOCK_FOUNDER_SHARES, dividend));
	CHECK(dividend_preview.dividend_yield == GetDividendYield(dividend, economy.market.Get(ALPHA).GetSettledPrice()));
	CheckPreviewQuote(dividend_preview, economy.Capital(ALPHA, StockCapitalAction::SetDividend, dividend.base()));
	REQUIRE(economy.Dividend(ALPHA).paid);
	CHECK(economy.market.Get(ALPHA).fortune == dividend_preview.founder_income);

	/* An injection of the fortune: new founder shares and the fortune afterwards. */
	const Money fortune = economy.market.Get(ALPHA).fortune;
	const StockOrderPreview inject_preview = economy.market.PreviewCapitalAction(economy.CapitalRequest(ALPHA, StockCapitalAction::InjectFortune, static_cast<int64_t>(fortune)));
	CHECK(economy.market.Get(ALPHA).fortune == fortune);
	CheckPreviewQuote(inject_preview, economy.Capital(ALPHA, StockCapitalAction::InjectFortune, static_cast<int64_t>(fortune)));
	CHECK(inject_preview.fortune_after == economy.market.Get(ALPHA).fortune);
	CHECK(inject_preview.founder_stake_after == founder_stake(ALPHA));

	/* A merger: the founder's payout and what passes to the acquirer. */
	economy.NextMonth();
	for (int year = 0; year < 2; year++) {
		economy.market.StartYear();
		const StockRange issue = economy.market.GetCapitalActionRange(economy.CapitalRequest(ALPHA, StockCapitalAction::Issue, 0));
		REQUIRE(economy.Capital(ALPHA, StockCapitalAction::Issue, issue.max).IsAllowed());
	}
	economy.BuildStake(BETA, ALPHA, economy.market.Get(ALPHA).total_shares.base() / 2 + 1);
	const StockMergerRequest merger{BETA, ALPHA, economy.Fundamentals(ALPHA), economy.cash[BETA], economy.multiple};
	const StockOrderPreview merger_preview = economy.market.PreviewMerger(merger);
	REQUIRE(economy.market.HasCompany(ALPHA));
	const Money fortune_before = economy.market.Get(ALPHA).fortune;
	CHECK(merger_preview.inherited_cash == economy.cash[ALPHA]);
	CHECK(merger_preview.inherited_loan == 0);
	CheckPreviewQuote(merger_preview, economy.Merge(BETA, ALPHA));
	REQUIRE(economy.market.retired_founders.size() == 1);
	CHECK(merger_preview.fortune_after == economy.market.retired_founders[0].net_worth);
	CHECK(merger_preview.founder_income == economy.market.retired_founders[0].net_worth - fortune_before);
}

TEST_CASE("Stock market - the score cannot be pumped: a buyback or a friend's purchase leaves it as it is", "[corporate]")
{
	TestEconomy economy;
	economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
	economy.Found(BETA, 50'000'000, 0, 0);
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::Ipo, 6'000).IsAllowed());
	economy.Months(STOCK_CAPITAL_COOLING_OFF_MONTHS);
	const Money score = economy.Score(ALPHA);

	/* A friend buys as many shares as the month allows: the score does not move, now or in the weeks after. */
	const StockRange range = economy.market.GetTradeRange({BETA, StockTradeAction::Buy, ALPHA, ShareCount{0}, economy.cash[BETA]});
	REQUIRE(economy.Trade(BETA, StockTradeAction::Buy, ALPHA, range.max).IsAllowed());
	CHECK(economy.Score(ALPHA) == score);
	economy.Days(20);
	CHECK(economy.Score(ALPHA) == score);

	/* The company buys back as much as it may, at fair value or above: the score does not rise. */
	economy.NextMonth();
	const StockRange buyback = economy.market.GetCapitalActionRange(economy.CapitalRequest(ALPHA, StockCapitalAction::Buyback, 0));
	REQUIRE_FALSE(buyback.IsEmpty());
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::Buyback, buyback.max).IsAllowed());
	CHECK(economy.Score(ALPHA) <= score);
	economy.Days(20);
	CHECK(economy.Score(ALPHA) <= score);

	/* Not even with the market warm on the company: buying back above fair value costs the founder. */
	economy.market.issuers.Get(ALPHA).sentiment.mood = BasisPoints{1'500};
	economy.NextMonth();
	const Money warm = economy.Score(ALPHA);
	const StockRange again = economy.market.GetCapitalActionRange(economy.CapitalRequest(ALPHA, StockCapitalAction::Buyback, 0));
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::Buyback, again.max).IsAllowed());
	CHECK(economy.Score(ALPHA) < warm);
}

TEST_CASE("Stock market - dividends are paid out of profits: borrowing to pay them out is refused", "[corporate]")
{
	/* A company that has earned 100'000 borrows 5 million. */
	TestEconomy economy;
	economy.Found(ALPHA, 5'200'000, 500'000, 0);
	economy.loans[ALPHA] = 5'000'000;
	economy.market.SetRetainedEarnings(ALPHA, 100'000);
	economy.RevalueAll();
	const Money total = economy.TotalMoney();

	/* A dividend of 50 a share would pay out half the loan this quarter: refused, whatever the cash. */
	const StockQuote greedy = economy.Capital(ALPHA, StockCapitalAction::SetDividend, 50 * SHARE_PRICE_SCALE);
	CHECK(greedy.refusal == StockRefusal::DividendNotCovered);
	/* The exchange accepts up to what the profits pay for one quarter. */
	const StockRange range = economy.market.GetCapitalActionRange(economy.CapitalRequest(ALPHA, StockCapitalAction::SetDividend, 0));
	CHECK(range.max == 10 * SHARE_PRICE_SCALE);
	CHECK(economy.Capital(ALPHA, StockCapitalAction::SetDividend, range.max + SHARE_PRICE_SCALE / 100).refusal == StockRefusal::DividendNotCovered);
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::SetDividend, range.max).IsAllowed());

	/* It is paid once; then the profits are used up and, with no new profit, the next one is missed. */
	DividendResult result = economy.Dividend(ALPHA);
	REQUIRE(result.paid);
	CHECK(result.total == 100'000);
	CHECK(economy.market.Get(ALPHA).retained_earnings == 0);
	CHECK(economy.market.Get(ALPHA).fortune == 100'000);
	economy.CloseQuarter();
	result = economy.Dividend(ALPHA);
	CHECK(result.declared);
	CHECK_FALSE(result.paid);
	CHECK_FALSE(result.covered_by_profits);
	CHECK(economy.market.Get(ALPHA).fortune == 100'000);
	CHECK(economy.TotalMoney() == total);

	/* Capital raised is no profit: neither a listing nor a founder injection adds to what may be paid out. */
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::Ipo, 3'000).IsAllowed());
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::InjectFortune, 50'000).IsAllowed());
	CHECK(economy.market.Get(ALPHA).retained_earnings == 0);
	CHECK(economy.Capital(ALPHA, StockCapitalAction::SetDividend, SHARE_PRICE_SCALE / 100).refusal == StockRefusal::DividendNotCovered);
	/* A loss makes the retained earnings negative; profits must make it good before anything is paid out. */
	economy.quarterly_profit[ALPHA] = -30'000;
	economy.CloseQuarter();
	CHECK(economy.market.Get(ALPHA).retained_earnings == -30'000);
	economy.quarterly_profit[ALPHA] = 40'000;
	economy.CloseQuarter();
	CHECK(economy.market.Get(ALPHA).retained_earnings == 10'000);
	const StockRange after = economy.market.GetCapitalActionRange(economy.CapitalRequest(ALPHA, StockCapitalAction::SetDividend, 0));
	CHECK(GetDividendPayout(economy.market.Get(ALPHA).total_shares, SharePrice{after.max}) <= 10'000);
	CHECK(economy.TotalMoney() == total + 10'000);
}

TEST_CASE("Stock market - a new listing opens at its market value: buying it is no sure gain", "[corporate]")
{
	TestEconomy economy;
	economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
	economy.Found(BETA, 50'000'000, 0, 0);
	const StockQuote ipo = economy.Capital(ALPHA, StockCapitalAction::Ipo, 4'000);
	REQUIRE(ipo.IsAllowed());
	/* The public bought at the offer price; the shares trade at the fair value of the listed company. */
	CHECK(economy.market.Get(ALPHA).GetSettledPrice() == economy.market.Get(ALPHA).valuation.fair_value);
	CHECK(economy.market.Get(ALPHA).GetSettledPrice() > ipo.price);

	/* A rival that buys on the first day and sells a year later, with nothing new happening, loses the fees. */
	const Money cash = economy.cash[BETA];
	const StockQuote buy = economy.Trade(BETA, StockTradeAction::Buy, ALPHA, 600);
	REQUIRE(buy.IsAllowed());
	for (int month = 0; month < 12; month++) economy.NextMonth();
	const StockQuote sell = economy.Trade(BETA, StockTradeAction::Sell, ALPHA, 600);
	REQUIRE(sell.IsAllowed());
	CHECK(economy.cash[BETA] - cash <= -(buy.fee + sell.fee));
}

TEST_CASE("Stock market - after an issue or a large trade the price does not rebound", "[corporate]")
{
	TestEconomy economy;
	economy.Found(ALPHA, 1'000'000, 500'000, 50'000);
	economy.Found(BETA, 50'000'000, 0, 0);
	economy.Found(GAMMA, 50'000'000, 0, 0);
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::Ipo, 2'000).IsAllowed());
	economy.BuildStake(BETA, ALPHA, 1'000);
	economy.market.StartYear();

	/* An issue below fair value dilutes at once: the price moves to the new fair value the same day and stays there. */
	const SharePrice before = economy.market.Get(ALPHA).GetSettledPrice();
	const StockQuote issue = economy.Capital(ALPHA, StockCapitalAction::Issue, 1'000);
	REQUIRE(issue.IsAllowed());
	const SharePrice after = economy.market.Get(ALPHA).GetSettledPrice();
	CHECK(after < before);
	CHECK(after == issue.price_after);
	economy.Days(60);
	CHECK(economy.market.Get(ALPHA).GetSettledPrice() == after);
	/* A holder cannot sell at the price before the issue: its sale is quoted at the diluted price. */
	CHECK(economy.market.QuoteTrade({BETA, StockTradeAction::Sell, ALPHA, ShareCount{1}, economy.cash[BETA]}).price <= after);

	/* A large sale leaves no dip: whoever buys next pays the settled price, and the seller's own next sale is cheaper. */
	economy.NextMonth();
	const SharePrice settled = economy.market.Get(ALPHA).GetSettledPrice();
	const StockRange dump_range = economy.market.GetTradeRange({BETA, StockTradeAction::Sell, ALPHA, ShareCount{0}, economy.cash[BETA]});
	REQUIRE_FALSE(dump_range.IsEmpty());
	const StockQuote dump = economy.Trade(BETA, StockTradeAction::Sell, ALPHA, dump_range.max);
	REQUIRE(dump.IsAllowed());
	CHECK(dump.price_after < settled);
	const StockQuote dip = economy.market.QuoteTrade({GAMMA, StockTradeAction::Buy, ALPHA, ShareCount{1}, economy.cash[GAMMA]});
	CHECK(dip.price >= settled);
	/* And a rebound trade (buy right after the dump, sell a month later) loses the fees. */
	const Money cash = economy.cash[GAMMA];
	REQUIRE(economy.Trade(GAMMA, StockTradeAction::Buy, ALPHA, 500).IsAllowed());
	economy.NextMonth();
	REQUIRE(economy.Trade(GAMMA, StockTradeAction::Sell, ALPHA, 500).IsAllowed());
	CHECK(economy.cash[GAMMA] < cash);
}

TEST_CASE("Stock market - readable news moves the sentiment: dividends, earnings, speculation, takeovers", "[corporate]")
{
	TestEconomy economy;
	economy.Found(ALPHA, 2'000'000, 500'000, 50'000);
	economy.Found(BETA, 80'000'000, 0, 100'000);
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::Ipo, 6'666).IsAllowed());
	REQUIRE(economy.Capital(BETA, StockCapitalAction::Ipo, 2'000).IsAllowed());
	auto sentiment = [&](CompanyID company) { return economy.market.Get(company).GetSentiment(); };
	auto latest = [&](CompanyID company) { return economy.market.Get(company).sentiment.recent.front().kind; };

	/* A dividend raise the earnings cover warms the market. */
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::SetDividend, 2 * SHARE_PRICE_SCALE).IsAllowed());
	BasisPoints before = sentiment(ALPHA);
	REQUIRE(economy.Dividend(ALPHA).paid);
	CHECK(sentiment(ALPHA) > before);
	CHECK(latest(ALPHA) == SentimentNewsKind::DividendRaised);
	/* A cut cools it. */
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::SetDividend, SHARE_PRICE_SCALE).IsAllowed());
	before = sentiment(ALPHA);
	REQUIRE(economy.Dividend(ALPHA).paid);
	CHECK(sentiment(ALPHA) < before);
	CHECK(latest(ALPHA) == SentimentNewsKind::DividendCut);

	/* A quarter well above the trend warms it, one well below cools it. */
	economy.quarterly_profit[ALPHA] = 100'000;
	before = sentiment(ALPHA);
	economy.CloseQuarter();
	CHECK(sentiment(ALPHA) > before);
	CHECK(latest(ALPHA) == SentimentNewsKind::EarningsAboveTrend);

	/* A stake in a company whose founder keeps more than half is a mere investment: no speculation. */
	before = sentiment(ALPHA);
	const BasisPoints news_before = economy.market.Get(ALPHA).sentiment.news;
	economy.BuildStake(BETA, ALPHA, economy.market.Get(ALPHA).total_shares.base() / 10 + 1);
	CHECK(economy.market.Get(ALPHA).sentiment.news <= news_before);

	/* A company that could win control (the founder holds less than half) building a stake: takeover speculation. */
	economy.Found(GAMMA, 2'000'000, 500'000, 50'000);
	FloatMajority(economy, GAMMA);
	before = sentiment(GAMMA);
	economy.BuildStake(BETA, GAMMA, economy.market.Get(GAMMA).total_shares.base() / 10 + 1);
	CHECK(sentiment(GAMMA) > before);
	CHECK(latest(GAMMA) == SentimentNewsKind::TakeoverSpeculation);

	/* The acquirer of a merger: the market doubts the price paid. */
	economy.BuildStake(BETA, GAMMA, economy.market.Get(GAMMA).total_shares.base() / 2 + 1);
	before = sentiment(BETA);
	REQUIRE(economy.Merge(BETA, GAMMA).IsAllowed());
	CHECK(sentiment(BETA).base() == before.base() - STOCK_SENTIMENT_TAKEOVER.base());
	CHECK(latest(BETA) == SentimentNewsKind::Takeover);
	economy.CheckInvariants();
}

/**
 * Play the naive strategy "buy below fair value, sell at fair value" against one listed company for
 * some years of the price process, through the exchange's own trades: every month the trader buys
 * shares while the price is below the fair value and sells everything once it is at or above it; at
 * the end it sells what it still holds at the settled price, less the broker fee. The company's
 * profits move by up to a tenth each quarter (as likely up as down) and are spent, not kept as cash,
 * so its fair value has no drift of its own: what the strategy earns or loses is the price process's
 * doing. The market reacts to the results, and the mood moves daily as in the game, the phases of
 * the cycle following one another.
 * @param seed The seed of the run.
 * @param years The years played.
 * @param deep Buy only when the price is at least this far below fair value; zero for every share below it.
 * @return The trader's profit and what it spent buying.
 */
static std::pair<Money, Money> PlayBelowFairValue(uint64_t seed, int years, BasisPoints deep)
{
	TestEconomy economy;
	economy.Found(ALPHA, 2'000'000, 500'000, 100'000);
	economy.Found(BETA, 1'000'000'000, 0, 0);
	REQUIRE(economy.Capital(ALPHA, StockCapitalAction::Ipo, 6'666).IsAllowed());
	StockTestRandom random(seed);
	/* Phases of a ten-year cycle, two years each, from a random start. */
	static constexpr std::array<ClimatePhase, 5> PHASES{ClimatePhase::Recovery, ClimatePhase::Expansion, ClimatePhase::Boom, ClimatePhase::Recession, ClimatePhase::Depression};
	const size_t first_phase = random.Next() % PHASES.size();

	const Money start_cash = economy.cash[BETA];
	Money spent = 0;
	for (int month = 0; month < years * 12; month++) {
		const ClimatePhase phase = PHASES[(first_phase + month / 24) % PHASES.size()];
		for (int day = 0; day < 30; day++) economy.market.AdvanceDay(ALPHA, DrawDailyNoise(random.Next(), GetDailyNoiseAmplitude(phase)));
		economy.Months(1);
		if (month % 3 == 2) {
			const int64_t change = static_cast<int64_t>(random.Next() % 2'001) - 1'000;
			economy.quarterly_profit[ALPHA] += MulDivSaturating(static_cast<int64_t>(economy.quarterly_profit[ALPHA]), change, 10'000, Rounding::TowardZero);
			economy.CloseQuarter(false);
		}

		const StockIssuer &issuer = economy.market.Get(ALPHA);
		const BasisPoints gap = GetPriceGap(issuer.GetSettledPrice(), issuer.valuation.fair_value);
		const ShareCount held = issuer.holdings[BETA];
		if (gap < BasisPoints{-deep.base()} && (deep == 0 || held == 0)) {
			const StockRange range = economy.market.GetTradeRange({BETA, StockTradeAction::Buy, ALPHA, ShareCount{0}, economy.cash[BETA]});
			if (!range.IsEmpty()) {
				const StockQuote buy = economy.Trade(BETA, StockTradeAction::Buy, ALPHA, std::min<int64_t>(range.max, 100));
				REQUIRE(buy.IsAllowed());
				spent -= buy.cash;
			}
		} else if (gap >= 0 && held > 0) {
			const StockRange range = economy.market.GetTradeRange({BETA, StockTradeAction::Sell, ALPHA, ShareCount{0}, economy.cash[BETA]});
			if (!range.IsEmpty()) REQUIRE(economy.Trade(BETA, StockTradeAction::Sell, ALPHA, range.max).IsAllowed());
		}
	}
	const StockIssuer &issuer = economy.market.Get(ALPHA);
	const Money left = GetSharesValue(issuer.holdings[BETA], issuer.GetSettledPrice(), Rounding::Down);
	const Money profit = economy.cash[BETA] - start_cash + left - ApplyBasisPoints(left, STOCK_BROKER_FEE, Rounding::Up);
	economy.CheckInvariants();
	return {profit, spent};
}

TEST_CASE("Stock market - buying every share below fair value and selling at fair value earns nothing after fees", "[corporate]")
{
	/* Many seeded runs of ten years each. Mispricings last years and come back only slowly, so on
	 * average the strategy pays the fees and earns nothing: below fair value is no bargain. */
	constexpr int RUNS = 200;
	constexpr int YEARS = 10;
	Money profit = 0;
	Money spent = 0;
	int losing = 0;
	for (int run = 0; run < RUNS; run++) {
		const auto [run_profit, run_spent] = PlayBelowFairValue(1'000 + run, YEARS, BASIS_POINTS_NONE);
		profit += run_profit;
		spent += run_spent;
		if (run_profit < 0) losing++;
	}
	REQUIRE(spent > 0);
	const BasisPoints return_after_fees = ToBasisPoints(static_cast<int64_t>(profit), static_cast<int64_t>(spent), Rounding::Nearest);
	INFO("return after fees " << return_after_fees.base() << " bp over " << RUNS << " runs of " << YEARS << " years, " << losing << " runs losing");
	CHECK(return_after_fees < BasisPoints{0});
	CHECK(losing > RUNS / 2);
}

/**
 * Play a growing listed company for some years and measure how far its price sits from its fair value
 * on average. Its profit grows by a steady share every quarter, with noise of up to a tenth either way.
 * The company pays no dividend, so the earnings are the only news. Its history before the listing
 * already follows the growth, so the first quarters are no change of pace. The mood of the market (a
 * random walk without a direction, tested on its own above) moves only when asked for: it would bury
 * the bias of the news under its own noise.
 * @param seed The seed of the run.
 * @param years The years played.
 * @param growth The growth of the profit per quarter.
 * @param mood Whether the mood moves daily as in the game.
 * @return The sum of the monthly gaps between the settled price and the fair value, and the number of months.
 */
static std::pair<int64_t, int> PlayGrowingCompany(uint64_t seed, int years, BasisPoints growth, bool mood)
{
	TestEconomy economy;
	economy.Found(ALPHA, 2'000'000, 500'000, 100'000);
	auto &history = economy.profit_history[ALPHA];
	for (size_t quarter = 1; quarter < history.size(); quarter++) {
		history[quarter] = MulDivSaturating(static_cast<int64_t>(history[quarter - 1]), BASIS_POINTS_PER_UNIT, BASIS_POINTS_PER_UNIT + growth.base(), Rounding::Down);
	}
	economy.RevalueAll();
	const StockQuote ipo = economy.Capital(ALPHA, StockCapitalAction::Ipo, 6'666);
	REQUIRE(ipo.IsAllowed());
	/* The IPO's fee is an operating cost of its quarter, as the ledger books it in the game (the exchange corrects it out of the earnings again). */
	Money booked_costs = ipo.fee;
	StockTestRandom random(seed);
	static constexpr std::array<ClimatePhase, 5> PHASES{ClimatePhase::Recovery, ClimatePhase::Expansion, ClimatePhase::Boom, ClimatePhase::Recession, ClimatePhase::Depression};
	const size_t first_phase = random.Next() % PHASES.size();

	Money steady = economy.quarterly_profit[ALPHA];
	int64_t gap_sum = 0;
	int months = 0;
	for (int month = 0; month < years * 12; month++) {
		const ClimatePhase phase = PHASES[(first_phase + month / 24) % PHASES.size()];
		for (int day = 0; day < 30; day++) {
			const BasisPoints noise = DrawDailyNoise(random.Next(), GetDailyNoiseAmplitude(phase));
			economy.market.AdvanceDay(ALPHA, mood ? noise : BASIS_POINTS_NONE);
		}
		economy.Months(1);
		if (month % 3 == 2) {
			steady = ApplyBasisPoints(steady, BASIS_POINTS_FULL + growth, Rounding::Down);
			const int64_t noise = static_cast<int64_t>(random.Next() % 2'001) - 1'000;
			economy.quarterly_profit[ALPHA] = steady + Money{MulDivSaturating(static_cast<int64_t>(steady), noise, 10'000, Rounding::TowardZero)} - booked_costs;
			booked_costs = 0;
			economy.CloseQuarter(false);
		}
		const StockIssuer &issuer = economy.market.Get(ALPHA);
		gap_sum += GetPriceGap(issuer.GetSettledPrice(), issuer.valuation.fair_value).base();
		months++;
	}
	economy.CheckInvariants();
	return {gap_sum, months};
}

TEST_CASE("Stock market - steady growth is no news: a growing company's price sits at its fair value on average", "[corporate]")
{
	/* Measured against the trailing mean, a company growing by 3 % a quarter beat its earnings every
	 * quarter and its price sat six percent above its fair value for good (a shrinking one four percent
	 * below). Against the extrapolated trend only a change of pace is news: noise as often disappoints
	 * as it pleases. */
	constexpr int RUNS = 200;
	constexpr int YEARS = 10;
	for (const BasisPoints growth : {BasisPoints{300}, BasisPoints{0}, BasisPoints{-200}}) {
		for (const bool mood : {false, true}) {
			int64_t gap_sum = 0;
			int64_t months = 0;
			for (int run = 0; run < RUNS; run++) {
				const auto [run_gap, run_months] = PlayGrowingCompany(9'000 + run, YEARS, growth, mood);
				gap_sum += run_gap;
				months += run_months;
			}
			const int64_t mean_gap = gap_sum / months;
			INFO("growth " << growth.base() << " bp a quarter, mood " << (mood ? "moving" : "still") << ": mean price gap to fair value " << mean_gap << " bp over " << RUNS << " runs of " << YEARS << " years");
			/* The news alone: within 0.75 % (measured: +0.53 %, +0.19 %, +0.41 %; against the trailing mean it was
			 * +5.96 %, +0.07 % and -3.71 %). With the mood the mean is as noisy as a random walk's (these seeds' mood
			 * averages about -0.7 %). */
			CHECK(std::abs(mean_gap) < (mood ? 250 : 75));
		}
	}
}

TEST_CASE("Stock market - the best remaining sure thing is slow and small: buying deep below fair value", "[corporate]")
{
	/* Waiting for a share 10 % below fair value and holding it until it is back at fair value: the
	 * mood and the news do come back, but slowly, and many runs end with the share still below. */
	constexpr int RUNS = 200;
	constexpr int YEARS = 10;
	Money profit = 0;
	Money spent = 0;
	for (int run = 0; run < RUNS; run++) {
		const auto [run_profit, run_spent] = PlayBelowFairValue(5'000 + run, YEARS, BasisPoints{1'000});
		profit += run_profit;
		spent += run_spent;
	}
	REQUIRE(spent > 0);
	const BasisPoints return_after_fees = ToBasisPoints(static_cast<int64_t>(profit), static_cast<int64_t>(spent), Rounding::Nearest);
	INFO("return after fees " << return_after_fees.base() << " bp, money held for years");
	/* Bounded: less than a year's interest on a loan at the lowest base rate, though the money is tied up for years. */
	CHECK(return_after_fees < BasisPoints{CLIMATE_BASE_RATE_MIN.base()});
}
