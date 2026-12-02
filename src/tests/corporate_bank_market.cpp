/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_bank_market.cpp Scenario tests of the credit market model with a small test
 * economy: the Crown Savings Bank as upstream's loan, rates, limits, interest on the daily balance,
 * the yearly line review, covenants and calls, arrears and their cure, exact conservation of money,
 * rounding, overflow, a draw never raising the rating, the Crown rate over the cycle, and two
 * companies (a prudent one and an over-leveraged one) through a business cycle.
 */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../corporate/climate_calc.h"
#include "../corporate/credit_market.h"

#include "../safeguards.h"

/** Days of every month of the test economy. */
static constexpr uint TEST_DAYS_PER_MONTH = 30;

/** A company of the test economy. */
struct TestBankCompany {
	Money cash = 0; ///< Cash at hand.
	Money vehicles = 0; ///< Vehicles at sale value.
	Money crown_loan = 0; ///< Upstream's loan.
	Money crown_limit = 500'000; ///< Upstream's maximum loan.
	Money income = 0; ///< Operating profit before interest per month.
	Money quarterly_costs = 90'000; ///< Running costs per quarter, for the liquidity.
	std::array<Money, CREDIT_PROFIT_QUARTERS> profit{}; ///< Profit after interest of the complete quarters, [0] the latest.
	uint8_t quarters = 0; ///< Complete quarters.
	Money quarter_profit = 0; ///< Profit of the current quarter so far.
};

/** The test economy: companies, the credit market, and the bookkeeping that checks it. */
class TestBanks {
public:
	CreditMarket market; ///< The model under test.
	std::vector<TestBankCompany> companies; ///< The companies; the index is the CompanyID.
	CreditContext context{BasisPoints{500}, BASIS_POINTS_FULL, 2, TimerGameEconomy::Date{0}}; ///< Climate and date.
	std::vector<CreditEvent> events; ///< Every credit event so far.
	uint month = 0; ///< Months since the start.

	/**
	 * Found a company with a history of steady profits and rate it.
	 * @param company Its figures; its quarters of profit are filled with \a quarterly_profit.
	 * @param quarterly_profit Profit after interest of every past quarter.
	 * @return Its ID.
	 */
	CompanyID Add(TestBankCompany company, Money quarterly_profit)
	{
		for (size_t q = 0; q < std::min<size_t>(company.quarters, CREDIT_PROFIT_QUARTERS); q++) company.profit[q] = quarterly_profit;
		const CompanyID id{static_cast<CompanyID::BaseType>(this->companies.size())};
		this->companies.push_back(company);
		this->market.AddCompany(id);
		this->market.Reprice(id, this->context);
		this->market.Rate(id, this->Accounts(id), this->context, CreditReviewKind::Initial);
		this->market.Reprice(id, this->context);
		return id;
	}

	/**
	 * Get a company's figures as the shell would gather them.
	 * @param id The company.
	 * @return The figures.
	 */
	CompanyAccounts Accounts(CompanyID id) const
	{
		const TestBankCompany &c = this->companies[id.base()];
		CompanyAccounts accounts;
		accounts.cash = c.cash;
		accounts.available_cash = c.cash;
		accounts.vehicles = c.vehicles;
		accounts.quarterly_profit = c.profit;
		accounts.quarters = c.quarters;
		accounts.quarterly_costs = c.quarterly_costs;
		accounts.crown_loan = c.crown_loan;
		accounts.crown_limit = c.crown_limit;
		return accounts;
	}

	/**
	 * Book a settlement as the shell does: cash, the Crown principal as upstream's loan, interest as an expense.
	 * @param settlement The settlement.
	 */
	void Apply(const BankSettlement &settlement)
	{
		for (const BankCashFlow &flow : settlement.flows) {
			TestBankCompany &c = this->companies[flow.company.base()];
			c.cash += flow.amount;
			if (flow.kind == BankFlowKind::Interest) {
				REQUIRE(flow.amount < 0);
				c.quarter_profit += flow.amount;
				this->interest_paid[to_underlying(flow.lender)] -= flow.amount;
			} else {
				if (GetLenderProfile(flow.lender).basis == LenderLimitBasis::UpstreamMaxLoan) c.crown_loan += flow.amount;
				this->principal[to_underlying(flow.lender)] += flow.amount;
			}
		}
		this->events.insert(this->events.end(), settlement.events.begin(), settlement.events.end());
		const std::optional<std::string> problem = this->market.FindInconsistency();
		INFO("inconsistency: " << problem.value_or("none"));
		REQUIRE_FALSE(problem.has_value());
	}

	/**
	 * Make a request.
	 * @param id The company.
	 * @param lender The bank.
	 * @param action Draw or repay.
	 * @param amount The principal.
	 * @return The request with the company's figures now.
	 */
	BankRequest Request(CompanyID id, Lender lender, BankAction action, Money amount) const
	{
		return {id, lender, action, amount, this->Accounts(id), this->context};
	}

	/**
	 * Quote a request.
	 * @param id The company.
	 * @param lender The bank.
	 * @param action Draw or repay.
	 * @param amount The principal.
	 * @return The quote.
	 */
	BankQuote Quote(CompanyID id, Lender lender, BankAction action, Money amount) const
	{
		return this->market.Quote(this->Request(id, lender, action, amount));
	}

	/**
	 * Execute an allowed request and book it.
	 * @param id The company.
	 * @param lender The bank.
	 * @param action Draw or repay.
	 * @param amount The principal.
	 */
	void Do(CompanyID id, Lender lender, BankAction action, Money amount)
	{
		const BankRequest request = this->Request(id, lender, action, amount);
		const BankQuote quote = this->market.Quote(request);
		INFO("refusal " << int{to_underlying(quote.refusal)});
		REQUIRE(quote.IsAllowed());
		const BankPreview preview = this->market.Preview(request);
		const Money cash_before = this->companies[id.base()].cash;
		const BankSettlement settlement = this->market.Execute(request);
		this->Apply(settlement);
		/* A repayment in full settles the interest accrued so far: the month's end charges only what accrues afterwards. */
		for (const BankCashFlow &flow : settlement.flows) {
			if (flow.kind == BankFlowKind::Interest) this->balance_days[id.base()][to_underlying(flow.lender)] = 0;
		}
		/* The preview is exactly what the execution did; the quote predicted the cash. */
		CHECK(this->companies[id.base()].cash - cash_before == quote.cash);
		CHECK(preview.grade_after == this->market.Get(id).record.grade);
		CHECK(preview.total_debt_after == GetTotalDebt(this->market.GetBalanceSheet(id, this->Accounts(id))));
		CHECK(preview.arrears_after == this->market.GetArrears(id));
	}

	/** Play one day: every balance accrues. */
	void Day()
	{
		for (size_t i = 0; i < this->companies.size(); i++) {
			const CompanyID id{static_cast<CompanyID::BaseType>(i)};
			if (!this->market.HasCompany(id)) continue;
			const TestBankCompany &c = this->companies[i];
			this->market.AccrueDay(id, c.crown_loan, std::max<Money>(-c.cash, 0));
			for (size_t l = 0; l < LENDER_COUNT; l++) {
				const bool upstream = GetLenderProfile(static_cast<Lender>(l)).basis == LenderLimitBasis::UpstreamMaxLoan;
				this->balance_days[i][l] += upstream ? c.crown_loan : this->market.Get(id).facilities[l].drawn;
			}
			this->overdraft_days[i] += std::max<Money>(-c.cash, 0);
		}
	}

	/**
	 * End the month: the companies earn their month's income, the quarter closes on a quarter month,
	 * and the banks do their monthly (and quarterly) work. Checks that the interest charged is exactly
	 * the interest the test computes from its own record of the daily balances: paid, or added to the
	 * principal when the cash did not cover it.
	 */
	void EndMonth()
	{
		for (TestBankCompany &c : this->companies) {
			c.cash += c.income;
			c.quarter_profit += c.income;
		}
		this->month++;
		this->context.today = TimerGameEconomy::Date{static_cast<int32_t>(this->month * TEST_DAYS_PER_MONTH)};
		const bool new_quarter = this->month % 3 == 0;
		if (new_quarter) {
			for (TestBankCompany &c : this->companies) {
				std::copy_backward(c.profit.begin(), c.profit.end() - 1, c.profit.end());
				c.profit[0] = c.quarter_profit;
				c.quarter_profit = 0;
				if (c.quarters < UINT8_MAX) c.quarters++;
			}
		}
		for (size_t i = 0; i < this->companies.size(); i++) {
			const CompanyID id{static_cast<CompanyID::BaseType>(i)};
			if (!this->market.HasCompany(id)) continue;

			/* What the month's interest must be, from the test's own record. */
			std::array<Money, LENDER_COUNT> expected{};
			std::array<Money, LENDER_COUNT> drawn_before{};
			for (size_t l = 0; l < LENDER_COUNT; l++) {
				const BankFacility &facility = this->market.Get(id).facilities[l];
				expected[l] = GetMonthInterest(this->balance_days[i][l], facility.rate, TEST_DAYS_PER_MONTH);
				drawn_before[l] = facility.drawn;
			}
			expected[to_underlying(Lender::CrownSavings)] += GetMonthInterest(this->overdraft_days[i], this->market.Get(id).facilities[to_underlying(Lender::CrownSavings)].rate, TEST_DAYS_PER_MONTH);
			const std::array<Money, LENDER_COUNT> paid_before = this->interest_paid;
			const std::array<Money, LENDER_COUNT> principal_before = this->principal;

			this->Apply(this->market.RunMonth(id, this->Accounts(id), this->context, TEST_DAYS_PER_MONTH, new_quarter));

			for (size_t l = 0; l < LENDER_COUNT; l++) {
				const Money paid = this->interest_paid[l] - paid_before[l];
				/* Principal flows only repay here; what the drawn amount grew beyond them is unpaid interest. */
				const Money capitalised = this->market.Get(id).facilities[l].drawn - drawn_before[l] - (this->principal[l] - principal_before[l]);
				INFO("company " << i << " bank " << l << " month " << this->month);
				REQUIRE(paid + capitalised == expected[l]);
				REQUIRE(capitalised >= 0);
				this->balance_days[i][l] = 0;
			}
			this->overdraft_days[i] = 0;
		}
		if (!new_quarter) return;
		for (size_t i = 0; i < this->companies.size(); i++) {
			const CompanyID id{static_cast<CompanyID::BaseType>(i)};
			if (this->market.HasCompany(id)) this->Apply(this->market.RunQuarter(id, this->Accounts(id), this->context));
		}
	}

	/**
	 * Play whole months.
	 * @param months How many.
	 */
	void Months(int months)
	{
		for (int m = 0; m < months; m++) {
			for (uint d = 0; d < TEST_DAYS_PER_MONTH; d++) this->Day();
			this->EndMonth();
		}
	}

	/**
	 * Count the events of a kind for a company.
	 * @param id The company.
	 * @param kind The kind.
	 * @return How many there were.
	 */
	int Count(CompanyID id, CreditEventKind kind) const
	{
		return static_cast<int>(std::ranges::count_if(this->events, [&](const CreditEvent &e) { return e.company == id && e.kind == kind; }));
	}

	/**
	 * Get a company's facility.
	 * @param id The company.
	 * @param lender The bank.
	 * @return The facility.
	 */
	const BankFacility &Facility(CompanyID id, Lender lender) const
	{
		return this->market.Get(id).facilities[to_underlying(lender)];
	}

	/**
	 * Get the terms of a company's facility.
	 * @param id The company.
	 * @param lender The bank.
	 * @return The terms.
	 */
	BankFacilityTerms Terms(CompanyID id, Lender lender) const
	{
		return this->market.GetFacilityTerms(id, lender, this->Accounts(id), this->context);
	}

	std::array<Money, LENDER_COUNT> interest_paid{}; ///< Interest paid to each bank so far.
	std::array<Money, LENDER_COUNT> principal{}; ///< Net principal each bank lent so far (draws less repayments).

private:
	std::array<std::array<Money, LENDER_COUNT>, MAX_COMPANIES> balance_days{}; ///< The test's own record of the daily balances this month.
	std::array<Money, MAX_COMPANIES> overdraft_days{}; ///< The test's own record of the daily overdrafts this month.
};

/**
 * A healthy company with three years of accounts: vehicles of 1M, 20k income a month.
 * @return Its figures.
 */
static TestBankCompany HealthyCompany()
{
	TestBankCompany company;
	company.cash = 200'000;
	company.vehicles = 1'000'000;
	company.crown_loan = 100'000;
	company.income = 20'000;
	company.quarters = 12;
	return company;
}

TEST_CASE("Banks - the Crown Savings Bank is upstream's loan", "[corporate]")
{
	TestBanks banks;
	const CompanyID id = banks.Add(HealthyCompany(), 60'000);

	/* Upstream's rules: steps of LOAN_INTERVAL, upstream's maximum loan. */
	CHECK(banks.Quote(id, Lender::CrownSavings, BankAction::Draw, LOAN_INTERVAL).IsAllowed());
	CHECK(banks.Quote(id, Lender::CrownSavings, BankAction::Draw, LOAN_INTERVAL + 1).refusal == BankRefusal::LoanStep);
	CHECK(banks.Quote(id, Lender::CrownSavings, BankAction::Draw, 400'000).IsAllowed());
	CHECK(banks.Quote(id, Lender::CrownSavings, BankAction::Draw, 410'000).refusal == BankRefusal::AboveLimit);
	CHECK(banks.Quote(id, Lender::CrownSavings, BankAction::Repay, LOAN_INTERVAL / 2).refusal == BankRefusal::LoanStep);
	CHECK(banks.Quote(id, Lender::CrownSavings, BankAction::Repay, 110'000).refusal == BankRefusal::RepayTooMuch);
	CHECK(banks.Quote(id, Lender::CrownSavings, BankAction::Draw, 0).refusal == BankRefusal::InvalidAmount);
	banks.Do(id, Lender::CrownSavings, BankAction::Draw, 400'000);
	CHECK(banks.companies[id.base()].crown_loan == 500'000);
	CHECK(banks.Quote(id, Lender::CrownSavings, BankAction::Draw, LOAN_INTERVAL).refusal == BankRefusal::MaximumLoan);
	banks.companies[id.base()].cash = 5'000;
	CHECK(banks.Quote(id, Lender::CrownSavings, BankAction::Repay, LOAN_INTERVAL).refusal == BankRefusal::NotEnoughCash);

	/* Its rate: the base rate plus the margin the interest setting gives, never below the floor. */
	const LenderProfile &crown = GetLenderProfile(Lender::CrownSavings);
	CHECK(GetLenderRate(crown, BasisPoints{500}, CreditGrade::CCC, 2).total == BasisPoints{500 + 200 - CROWN_REFERENCE_BASE_RATE.base()});
	CHECK(GetLenderRate(crown, BasisPoints{900}, CreditGrade::AAA, 4).total == BasisPoints{900 + 400 - CROWN_REFERENCE_BASE_RATE.base()});
	const BankRate trough = GetLenderRate(crown, BasisPoints{200}, CreditGrade::D, 2);
	CHECK(trough.total == crown.min_rate);
	CHECK(trough.base + trough.margin + trough.spread + trough.floor == trough.total);

	/* It charges into the overdraft, never into arrears, and charges the overdraft too. */
	banks.companies[id.base()].cash = 0;
	banks.companies[id.base()].income = 0;
	banks.Months(2);
	CHECK(banks.companies[id.base()].cash < 0);
	CHECK(banks.market.GetArrears(id) == 0);
	CHECK(banks.interest_paid[to_underlying(Lender::CrownSavings)] > 2 * GetMonthlyInterest(500'000, banks.Facility(id, Lender::CrownSavings).rate) - 2);
	CHECK(banks.Count(id, CreditEventKind::Call) == 0);
}

TEST_CASE("Banks - rates are built from the base rate, the margin and the spread", "[corporate]")
{
	for (size_t g = 0; g < CREDIT_GRADE_COUNT; g++) {
		const CreditGrade grade = static_cast<CreditGrade>(g);
		for (BasisPoints base : {BasisPoints{200}, BasisPoints{525}, BasisPoints{1'000}}) {
			const BankRate union_rate = GetLenderRate(GetLenderProfile(Lender::UnionCommercial), base, grade, 2);
			CHECK(union_rate.total == base + BasisPoints{200} + GetCreditSpread(grade));
			const BankRate meridian_rate = GetLenderRate(GetLenderProfile(Lender::MeridianCapital), base, grade, 2);
			CHECK(meridian_rate.total == base + BasisPoints{500} + GetCreditSpread(grade));
			CHECK(meridian_rate.base + meridian_rate.margin + meridian_rate.spread + meridian_rate.floor == meridian_rate.total);
			CHECK(GetLenderRate(GetLenderProfile(Lender::CrownSavings), base, grade, 2).spread == BASIS_POINTS_NONE);
		}
	}
}

TEST_CASE("Banks - limits come from the asset value, the appetite, the grade and the other debt", "[corporate]")
{
	TestBanks banks;
	TestBankCompany company = HealthyCompany();
	company.crown_loan = 200'000;
	const CompanyID id = banks.Add(company, 50'000);
	REQUIRE(IsCreditGradeAtLeast(banks.market.Get(id).record.grade, CreditGrade::A));

	/* Asset value: vehicles 1M and four years of earnings before interest (50k a quarter plus no interest paid). */
	const BankFacilityTerms union_terms = banks.Terms(id, Lender::UnionCommercial);
	CHECK(union_terms.limit.asset_value == 1'000'000 + 4 * 200'000);
	CHECK(union_terms.limit.ceiling == 720'000);
	CHECK(union_terms.limit.other_debt == 200'000);
	CHECK(union_terms.available == 520'000);
	CHECK(union_terms.draw_refusal == BankRefusal::None);
	const BankFacilityTerms meridian_terms = banks.Terms(id, Lender::MeridianCapital);
	CHECK(meridian_terms.limit.ceiling == 1'080'000);
	CHECK(meridian_terms.available == 880'000);
	CHECK(meridian_terms.covenants.applies);
	CHECK_FALSE(meridian_terms.covenants.breached);

	/* The appetite scales the limits, Meridian's more strongly. */
	banks.context.credit_appetite = BasisPoints{7'000};
	CHECK(banks.Terms(id, Lender::UnionCommercial).limit.ceiling == 504'000);
	CHECK(banks.Terms(id, Lender::MeridianCapital).limit.ceiling == 1'080'000 * 55 / 100);
	banks.context.credit_appetite = BASIS_POINTS_FULL;

	/* The first draw opens a committed line at the offer; the line is reviewed in a year. */
	banks.Do(id, Lender::UnionCommercial, BankAction::Draw, 300'000);
	CHECK(banks.Facility(id, Lender::UnionCommercial).line == 520'000);
	CHECK(banks.Facility(id, Lender::UnionCommercial).review_months == 12);
	CHECK(banks.Count(id, CreditEventKind::LineOpened) == 1);
	CHECK(banks.Quote(id, Lender::UnionCommercial, BankAction::Draw, 220'001).refusal == BankRefusal::AboveLimit);

	/* The banks share the total debt their ceilings apply to: Meridian lends up to its ceiling, then Union's room is gone. */
	CHECK(banks.Terms(id, Lender::MeridianCapital).available == 1'080'000 - 500'000);
	banks.Do(id, Lender::MeridianCapital, BankAction::Draw, 580'000);
	CHECK(banks.Terms(id, Lender::UnionCommercial).available == 0);
	CHECK(banks.Quote(id, Lender::UnionCommercial, BankAction::Draw, 1).refusal == BankRefusal::AboveLimit);
	/* ... and the Crown Savings Bank, outside them, still lends to its own limit. */
	CHECK(banks.Quote(id, Lender::CrownSavings, BankAction::Draw, 300'000).IsAllowed());

	/* No assets, no asset-based lending. */
	TestBankCompany bare;
	bare.cash = 50'000;
	const CompanyID poor = banks.Add(bare, 0);
	CHECK(banks.Quote(poor, Lender::UnionCommercial, BankAction::Draw, 1).refusal == BankRefusal::NoAssetValue);
}

TEST_CASE("Banks - interest on the average daily balance, against the borrower", "[corporate]")
{
	TestBanks banks;
	const CompanyID id = banks.Add(HealthyCompany(), 60'000);
	const CompanyID late = banks.Add(HealthyCompany(), 60'000);
	banks.Do(id, Lender::UnionCommercial, BankAction::Draw, 300'000);
	for (uint d = 0; d < TEST_DAYS_PER_MONTH / 2; d++) banks.Day();
	banks.Do(late, Lender::UnionCommercial, BankAction::Draw, 300'000);
	for (uint d = TEST_DAYS_PER_MONTH / 2; d < TEST_DAYS_PER_MONTH; d++) banks.Day();

	const BasisPoints rate = banks.Facility(id, Lender::UnionCommercial).rate;
	REQUIRE(rate == banks.Facility(late, Lender::UnionCommercial).rate);
	const Money before = banks.interest_paid[to_underlying(Lender::UnionCommercial)];
	banks.EndMonth();
	const Money charged = banks.interest_paid[to_underlying(Lender::UnionCommercial)] - before;
	/* A full month for the one, half a month for the other; each rounded up. */
	const Money full = GetMonthlyInterest(300'000, rate);
	const Money half = MulDivSaturating(300'000 * 15, rate.base(), 12 * 10'000 * 30, Rounding::Up);
	CHECK(charged == full + half);

	/* A repayment in full settles the interest accrued so far (a fortnight here), so nothing is left owing. */
	const Money accrued = MulDivSaturating(300'000 * 15, banks.Facility(late, Lender::UnionCommercial).rate.base(), 12 * 10'000 * 30, Rounding::Up);
	for (uint d = 0; d < TEST_DAYS_PER_MONTH / 2; d++) banks.Day();
	const BankQuote payoff = banks.Quote(late, Lender::UnionCommercial, BankAction::Repay, 300'000);
	CHECK(payoff.interest == accrued);
	CHECK(payoff.cash == -(300'000 + accrued));
	CHECK(banks.Quote(late, Lender::UnionCommercial, BankAction::Repay, 299'999).interest == 0);
	banks.Do(late, Lender::UnionCommercial, BankAction::Repay, 300'000);
	banks.companies[late.base()].cash = 0;
	banks.companies[late.base()].income = 0;
	for (uint d = TEST_DAYS_PER_MONTH / 2; d < TEST_DAYS_PER_MONTH; d++) banks.Day();
	banks.EndMonth();
	CHECK_FALSE(banks.market.IsInArrears(late));
	CHECK(banks.Facility(late, Lender::UnionCommercial).drawn == 0);

	/* Rounding against the borrower: a single pound for a single day still costs a pound. */
	CHECK(GetMonthInterest(1, BasisPoints{1}, TEST_DAYS_PER_MONTH) == 1);
	CHECK(GetMonthInterest(0, BasisPoints{1'000}, TEST_DAYS_PER_MONTH) == 0);
	CHECK(GetMonthInterest(1'000, BasisPoints{1'000}, 0) == 0);
}

TEST_CASE("Banks - the yearly review cuts the line, and an excess not repaid in time is overdue", "[corporate]")
{
	TestBanks banks;
	const CompanyID id = banks.Add(HealthyCompany(), 60'000);
	banks.Do(id, Lender::UnionCommercial, BankAction::Draw, 400'000);
	banks.Months(2);
	CHECK(banks.Count(id, CreditEventKind::LineCut) == 0);

	/* The business collapses: the vehicles are sold off and it loses money. The rating falls below Union's BB. */
	TestBankCompany &c = banks.companies[id.base()];
	c.vehicles = 50'000;
	c.income = -30'000;
	c.cash = 400'000;
	banks.Months(9);
	REQUIRE_FALSE(IsCreditGradeAtLeast(banks.market.Get(id).record.grade, CreditGrade::BB));
	CHECK(banks.Quote(id, Lender::UnionCommercial, BankAction::Draw, 1).refusal == BankRefusal::GradeTooLow);
	CHECK(banks.Facility(id, Lender::UnionCommercial).due == 0);

	/* The review a year after the line opened cuts it to nothing: the drawn amount is due within six months. */
	banks.Months(1);
	CHECK(banks.Count(id, CreditEventKind::LineCut) == 1);
	CHECK(banks.Facility(id, Lender::UnionCommercial).line == 0);
	const Money due = banks.Facility(id, Lender::UnionCommercial).due;
	CHECK(due == banks.Facility(id, Lender::UnionCommercial).drawn);
	CHECK(banks.Facility(id, Lender::UnionCommercial).due_months == GetLenderProfile(Lender::UnionCommercial).excess_months);

	/* It repays part; its income pays the interest but not the rest, which is not there at the deadline and goes into arrears. */
	c.cash += 100'000;
	banks.Do(id, Lender::UnionCommercial, BankAction::Repay, 100'000);
	CHECK(banks.Facility(id, Lender::UnionCommercial).due == due - 100'000);
	c.cash = 0;
	c.income = 10'000;
	banks.Months(5);
	CHECK(banks.market.GetArrears(id) == 0);
	banks.Months(1);
	CHECK(banks.Count(id, CreditEventKind::ArrearsStarted) == 1);
	CHECK(banks.market.GetArrears(id) > 0);
	CHECK(banks.market.GetArrears(id) <= due - 100'000);
	CHECK(banks.Facility(id, Lender::UnionCommercial).due == 0);
	CHECK(banks.market.Get(id).record.grade == CreditGrade::C);
	CHECK(banks.market.Get(id).record.arrears_since == banks.context.today);
	CHECK(banks.Quote(id, Lender::MeridianCapital, BankAction::Draw, 1).refusal == BankRefusal::InArrears);
	CHECK(banks.Quote(id, Lender::CrownSavings, BankAction::Draw, LOAN_INTERVAL).IsAllowed());

	/* Cured by paying: the Crown Savings Bank lends to anyone, and the money goes to the arrears. */
	const Money arrears = banks.market.GetArrears(id);
	const Money crown = (arrears / LOAN_INTERVAL + 1) * LOAN_INTERVAL;
	banks.Do(id, Lender::CrownSavings, BankAction::Draw, std::min<Money>(crown, c.crown_limit - c.crown_loan));
	banks.Do(id, Lender::UnionCommercial, BankAction::Repay, std::min<Money>(arrears, c.cash));
	CHECK(banks.Count(id, CreditEventKind::ArrearsCured) == 1);
	CHECK(banks.market.GetArrears(id) == 0);
	CHECK(banks.market.Get(id).record.months_since_arrears == 0);
}

TEST_CASE("Banks - a covenant breach calls the loan; unpaid, it ends in default", "[corporate]")
{
	TestBanks banks;
	TestBankCompany company = HealthyCompany();
	company.crown_loan = 0;
	const CompanyID id = banks.Add(company, 60'000);
	banks.Do(id, Lender::MeridianCapital, BankAction::Draw, 800'000);
	/* The money is spent on track, which no lender counts. */
	banks.companies[id.base()].cash = 0;
	banks.Months(3);
	CHECK(banks.Count(id, CreditEventKind::Call) == 0);

	/* The vehicles are lost: leverage beyond Meridian's 70 %. The quarterly review finds the breach. */
	banks.companies[id.base()].vehicles = 0;
	banks.Months(3);
	REQUIRE(banks.Count(id, CreditEventKind::Call) == 1);
	CHECK(banks.Facility(id, Lender::MeridianCapital).called);
	CHECK(banks.Quote(id, Lender::MeridianCapital, BankAction::Draw, 1).refusal == BankRefusal::LoanCalled);
	CHECK(banks.Terms(id, Lender::MeridianCapital).covenants.breached);

	/* Three months' notice; the income does not cover the loan: what is not paid is overdue. */
	banks.Months(2);
	CHECK(banks.market.GetArrears(id) == 0);
	banks.Months(1);
	CHECK(banks.Count(id, CreditEventKind::ArrearsStarted) == 1);
	CHECK(banks.market.Get(id).record.grade == CreditGrade::C);
	/* After the grace period: default. */
	banks.Months(CREDIT_DEFAULT_GRACE_MONTHS);
	CHECK(banks.Count(id, CreditEventKind::Default) == 1);
	CHECK(banks.market.Get(id).record.grade == CreditGrade::D);

	/* The founder rescues the company with cash: it repays everything, and the call is settled. */
	banks.companies[id.base()].cash += 2'000'000;
	banks.Do(id, Lender::MeridianCapital, BankAction::Repay, banks.Facility(id, Lender::MeridianCapital).drawn);
	CHECK(banks.Count(id, CreditEventKind::ArrearsCured) == 1);
	CHECK_FALSE(banks.Facility(id, Lender::MeridianCapital).called);
	CHECK(banks.Facility(id, Lender::MeridianCapital).drawn == 0);
	CHECK(banks.market.Get(id).record.grade != CreditGrade::D);
	/* The track record remembers. */
	CHECK(banks.market.Get(id).record.months_since_arrears == 0);
}

TEST_CASE("Banks - a missed interest payment is added to the loan and overdue", "[corporate]")
{
	TestBanks banks;
	const CompanyID id = banks.Add(HealthyCompany(), 60'000);
	banks.Do(id, Lender::MeridianCapital, BankAction::Draw, 500'000);
	banks.companies[id.base()].cash = 0;
	banks.companies[id.base()].income = 0;
	banks.Months(1);
	const Money drawn = banks.Facility(id, Lender::MeridianCapital).drawn;
	CHECK(drawn > 500'000);
	CHECK(banks.market.GetArrears(id) == drawn - 500'000);
	CHECK(banks.Count(id, CreditEventKind::PaymentMissed) == 1);
	CHECK(banks.Count(id, CreditEventKind::ArrearsStarted) == 1);
	CHECK(banks.market.Get(id).record.grade == CreditGrade::C);

	/* The business earns again: the banks collect the arrears from the cash as it comes in. */
	banks.companies[id.base()].income = 100'000;
	banks.Months(1);
	CHECK(banks.market.GetArrears(id) == 0);
	CHECK(banks.Count(id, CreditEventKind::ArrearsCured) == 1);
}

TEST_CASE("Banks - a draw never raises the rating", "[corporate]")
{
	uint64_t state = 99;
	auto random = [&state](int64_t lo, int64_t hi) {
		state = state * 6364136223846793005ULL + 1442695040888963407ULL;
		return lo + static_cast<int64_t>((state >> 16) % static_cast<uint64_t>(hi - lo + 1));
	};
	int draws = 0;
	for (int i = 0; i < 300; i++) {
		TestBanks banks;
		banks.context.credit_appetite = BasisPoints{static_cast<int32_t>(random(6'000, 12'000))};
		banks.context.base_rate = BasisPoints{static_cast<int32_t>(random(8, 40) * 25)};
		TestBankCompany company;
		company.cash = random(-100'000, 1'000'000);
		company.vehicles = random(0, 3'000'000);
		company.crown_loan = random(0, 50) * LOAN_INTERVAL;
		company.quarterly_costs = random(0, 400'000);
		company.quarters = static_cast<uint8_t>(random(0, 20));
		const CompanyID id = banks.Add(company, random(-50'000, 300'000));
		/* Some debt at the banks already. */
		for (Lender lender : {Lender::UnionCommercial, Lender::MeridianCapital}) {
			const BankFacilityTerms terms = banks.Terms(id, lender);
			if (terms.draw_refusal == BankRefusal::None && random(0, 1) == 1) {
				const Money amount = random(1, static_cast<int64_t>(terms.available));
				if (banks.Quote(id, lender, BankAction::Draw, amount).IsAllowed()) banks.Do(id, lender, BankAction::Draw, amount);
			}
		}
		for (Lender lender : {Lender::CrownSavings, Lender::UnionCommercial, Lender::MeridianCapital}) {
			const BankFacilityTerms terms = banks.Terms(id, lender);
			if (terms.available <= 0) continue;
			Money amount = random(1, static_cast<int64_t>(terms.available));
			if (lender == Lender::CrownSavings) amount = std::max<Money>(amount / LOAN_INTERVAL, 1) * LOAN_INTERVAL;
			const BankRequest request = banks.Request(id, lender, BankAction::Draw, amount);
			if (!banks.market.Quote(request).IsAllowed()) continue;
			const int before = AssessCredit(banks.market.GetAssessmentInputs(id, banks.Accounts(id), banks.context)).score;
			const CreditGrade grade_before = banks.market.Get(id).record.grade;
			banks.Do(id, lender, BankAction::Draw, amount);
			const int after = AssessCredit(banks.market.GetAssessmentInputs(id, banks.Accounts(id), banks.context)).score;
			INFO("draw " << amount << " from " << to_underlying(lender) << ": " << before << " -> " << after);
			REQUIRE(after <= before);
			REQUIRE(IsCreditGradeAtLeast(grade_before, banks.market.Get(id).record.grade));
			draws++;
		}
	}
	CHECK(draws > 200);
}

TEST_CASE("Banks - extreme amounts saturate instead of overflowing", "[corporate]")
{
	TestBanks banks;
	TestBankCompany giant;
	giant.cash = Money::max() / 4;
	giant.vehicles = Money::max() / 4;
	giant.crown_limit = Money::max() / 4;
	giant.quarters = 12;
	giant.income = 0;
	const CompanyID id = banks.Add(giant, Money::max() / 64);
	const BankFacilityTerms terms = banks.Terms(id, Lender::MeridianCapital);
	CHECK(terms.limit.ceiling > 0);
	/* Drawing more than the cash can hold is refused. */
	CHECK(banks.Quote(id, Lender::MeridianCapital, BankAction::Draw, Money::max()).refusal != BankRefusal::None);
	banks.companies[id.base()].cash = Money::max() - 10;
	CHECK(banks.Quote(id, Lender::UnionCommercial, BankAction::Draw, 100).refusal == BankRefusal::TooMuchCash);
	/* Huge balances: the interest saturates and nothing breaks. */
	banks.companies[id.base()].cash = Money::max() / 4;
	banks.Do(id, Lender::UnionCommercial, BankAction::Draw, Money::max() / 1'000);
	banks.Months(1);
	CHECK(GetMonthInterest(Money::max(), BasisPoints{1'500}, 1) > 0);
	CHECK(GetLenderCeiling(GetLenderProfile(Lender::MeridianCapital), Money::max(), BasisPoints{12'500}, CreditGrade::AAA) > 0);
}

TEST_CASE("Banks - debts move with a merger", "[corporate]")
{
	TestBanks banks;
	const CompanyID acquirer = banks.Add(HealthyCompany(), 60'000);
	const CompanyID target = banks.Add(HealthyCompany(), 60'000);
	banks.Do(acquirer, Lender::UnionCommercial, BankAction::Draw, 100'000);
	banks.Do(target, Lender::UnionCommercial, BankAction::Draw, 200'000);
	banks.Do(target, Lender::MeridianCapital, BankAction::Draw, 50'000);
	const Money total = banks.market.GetBankDebt(acquirer) + banks.market.GetBankDebt(target);
	banks.market.TransferDebts(target, acquirer);
	CHECK(banks.market.GetBankDebt(acquirer) == total);
	CHECK(banks.market.GetBankDebt(target) == 0);
	CHECK(banks.Facility(acquirer, Lender::UnionCommercial).line == banks.Terms(acquirer, Lender::UnionCommercial).limit.line);
	CHECK(banks.market.WriteOff(target).events.empty());
	/* A bankruptcy sale writes the debts off. */
	CHECK(banks.market.WriteOff(acquirer).events.size() == 2);
	CHECK(banks.market.GetBankDebt(acquirer) == 0);
}

TEST_CASE("Banks - the Crown rate averages upstream's interest over the cycle", "[corporate]")
{
	uint64_t state = 4242;
	auto next = [&state]() {
		state = state * 6364136223846793005ULL + 1442695040888963407ULL;
		return static_cast<uint32_t>(state >> 32);
	};
	ClimateState climate = MakeNewGameClimateState(next());
	constexpr int MONTHS = 120'000;
	std::array<int64_t, 3> sums{};
	BasisPoints lowest = BasisPoints{10'000};
	BasisPoints highest = BASIS_POINTS_NONE;
	for (int m = 0; m < MONTHS; m++) {
		climate = AdvanceClimateMonth(climate, {next(), next(), next(), next(), next()});
		for (uint8_t setting = 2; setting <= 4; setting++) {
			const BasisPoints rate = GetLenderRate(GetLenderProfile(Lender::CrownSavings), climate.base_rate, CreditGrade::BBB, setting).total;
			sums[setting - 2] += rate.base();
			if (setting == 2) {
				lowest = std::min(lowest, rate);
				highest = std::max(highest, rate);
			}
		}
	}
	for (uint8_t setting = 2; setting <= 4; setting++) {
		const int64_t average = sums[setting - 2] / MONTHS;
		INFO("setting " << int{setting} << "%: the Crown rate averages " << average << " basis points");
		CHECK(std::abs(average - setting * BASIS_POINTS_PER_PERCENT) <= 15);
	}
	/* It hurts in a boom and eases in a slump. */
	CHECK(lowest == GetLenderProfile(Lender::CrownSavings).min_rate);
	CHECK(highest >= BasisPoints{500});
}

TEST_CASE("Banks - a prudent and an over-leveraged company through a cycle", "[corporate]")
{
	TestBanks banks;
	/* Both earn 30k a month in good times, and have vehicles of 1.5M and two years of accounts. */
	TestBankCompany base;
	base.cash = 300'000;
	base.vehicles = 1'500'000;
	base.crown_loan = 100'000;
	base.income = 30'000;
	base.quarters = 8;
	const CompanyID prudent = banks.Add(base, 90'000);
	const CompanyID leveraged = banks.Add(base, 90'000);
	REQUIRE(IsCreditGradeAtLeast(banks.market.Get(prudent).record.grade, CreditGrade::A));

	/* Expansion: cheap, plentiful credit. The prudent company uses a sixth of its Union line and keeps the cash;
	 * the leveraged one borrows all it can from both banks and sinks it into track, which no lender counts. */
	banks.context = {BasisPoints{550}, BasisPoints{11'000}, 2, banks.context.today};
	banks.Do(prudent, Lender::UnionCommercial, BankAction::Draw, banks.Terms(prudent, Lender::UnionCommercial).available / 6);
	banks.Do(leveraged, Lender::UnionCommercial, BankAction::Draw, banks.Terms(leveraged, Lender::UnionCommercial).available);
	banks.Do(leveraged, Lender::MeridianCapital, BankAction::Draw, banks.Terms(leveraged, Lender::MeridianCapital).available);
	banks.companies[leveraged.base()].cash = 0;
	banks.Months(6);

	/* Boom: rates up, appetite turning. */
	banks.context.base_rate = BasisPoints{900};
	banks.context.credit_appetite = BasisPoints{9'000};
	banks.Months(6);
	const BasisPoints boom_crown = banks.Facility(prudent, Lender::CrownSavings).rate;

	/* Recession and depression: earnings fall to a third, vehicles age, banks are grudging, rates come down. */
	banks.context.base_rate = BasisPoints{400};
	banks.context.credit_appetite = BasisPoints{7'500};
	for (const CompanyID id : {prudent, leveraged}) {
		banks.companies[id.base()].income = 10'000;
		banks.companies[id.base()].vehicles = 900'000;
	}
	banks.Months(12);
	banks.context.base_rate = BasisPoints{250};
	banks.context.credit_appetite = BasisPoints{7'000};
	banks.Months(12);
	const BasisPoints slump_crown = banks.Facility(prudent, Lender::CrownSavings).rate;
	CHECK(slump_crown < boom_crown);

	/* The prudent company kept its line and cheap money: no cut below its drawing, no call, no arrears. */
	CHECK(banks.Count(prudent, CreditEventKind::Call) == 0);
	CHECK(banks.Count(prudent, CreditEventKind::ArrearsStarted) == 0);
	CHECK(banks.Facility(prudent, Lender::UnionCommercial).due == 0);
	CHECK(banks.Facility(prudent, Lender::UnionCommercial).line >= banks.Facility(prudent, Lender::UnionCommercial).drawn);
	CHECK(IsCreditGradeAtLeast(banks.market.Get(prudent).record.grade, CreditGrade::BBB));

	/* The leveraged one was downgraded, cut, called, and ended in arrears. */
	CHECK(banks.Count(leveraged, CreditEventKind::RatingChanged) >= 1);
	CHECK(banks.Count(leveraged, CreditEventKind::LineCut) >= 1);
	CHECK(banks.Count(leveraged, CreditEventKind::Call) == 1);
	CHECK(banks.Count(leveraged, CreditEventKind::ArrearsStarted) >= 1);
	CHECK(banks.market.IsInArrears(leveraged));
	CHECK_FALSE(IsCreditGradeAtLeast(banks.market.Get(leveraged).record.grade, CreditGrade::CCC));
}
