/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_debt_market.cpp Scenario tests of the debt market with the banks and the stock
 * exchange's model in a small test economy: a bond through coupons to maturity, a missed maturity into
 * arrears and default, a loan offered, accepted, served and repaid, an offer that lapses, a pledge to a
 * company and to a bank through default, seizure and a contested auction to the split of the proceeds,
 * an auction nobody bids in, collateral kept, mergers and removals, and every exploit of the brief.
 * Every step checks the invariants and that money is conserved exactly among the companies, the banks,
 * the public and the fees.
 */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../corporate/debt_market.h"
#include "../corporate/insolvency_court.h"
#include "../corporate/pledge_shares.h"

#include "../safeguards.h"

/**
 * The calendar of the tests.
 * @param date The date.
 * @param months Months ahead.
 * @return The first day of that month.
 */
static TimerGameEconomy::Date DebtTestMonthStart(TimerGameEconomy::Date date, uint months)
{
	const TimerGameEconomy::YearMonthDay ymd = TimerGameEconomy::ConvertDateToYMD(date);
	const uint month = ymd.month + months;
	return TimerGameEconomy::ConvertYMDToDate(ymd.year + static_cast<int32_t>(month / 12), static_cast<TimerGameEconomy::Month>(month % 12), 1);
}

/** A company of the test economy. */
struct TestDebtCompany {
	Money cash = 0; ///< Cash at hand.
	Money vehicles = 0; ///< Vehicles at sale value.
	Money quarterly_profit = 0; ///< Profit of every past quarter.
};

/** The test economy: the three models, the companies, and the bookkeeping that checks them. */
class TestDebtEconomy : public DebtEnvironment {
public:
	CreditMarket banks; ///< The banks.
	DebtMarket debt; ///< The debt market under test.
	StockMarket stocks; ///< The stock exchange (shares as collateral).
	ShareAssets shares{stocks}; ///< Shares as pledgeable assets.
	PledgeAssets assets; ///< The classes of assets.
	std::vector<TestDebtCompany> companies; ///< The companies; the index is the CompanyID.
	CreditContext context; ///< Climate, date and calendar.
	Money outside = 0; ///< What the banks, the public and the fees received from the companies, net.
	Money start_money = 0; ///< The companies' cash at the start.
	std::vector<DebtEvent> events; ///< Every event so far.
	std::vector<CreditEvent> credit_events; ///< Every credit event so far.

	/** Start the economy on 1 January 2000 at a base rate of 5 %. */
	TestDebtEconomy()
	{
		this->assets.Set(AssetKind::Shares, &this->shares);
		this->context.base_rate = BasisPoints{500};
		this->context.interest_setting = 2;
		this->context.today = TimerGameEconomy::ConvertYMDToDate(TimerGameEconomy::Year{2000}, 0, 1);
		this->context.days_in_month = 31;
		this->context.month_start = DebtTestMonthStart;
	}

	/**
	 * Found a company with three years of steady profits, listed at a share price, and rate it.
	 * @param cash Its cash.
	 * @param vehicles Its vehicles.
	 * @param quarterly_profit Its profit every quarter.
	 * @param price Its share price (fair value; the sentiment is neutral).
	 * @return Its ID.
	 */
	CompanyID Add(Money cash, Money vehicles, Money quarterly_profit, SharePrice price = SharePrice{10 * SHARE_PRICE_SCALE})
	{
		const CompanyID id{static_cast<CompanyID::BaseType>(this->companies.size())};
		this->companies.push_back({cash, vehicles, quarterly_profit});
		this->start_money += cash;
		this->banks.AddCompany(id);
		this->stocks.AddCompany(id);
		StockIssuer &issuer = this->stocks.issuers.Get(id);
		issuer.listed = true;
		issuer.public_shares = ShareCount{100'000};
		issuer.total_shares = issuer.founder_shares + issuer.public_shares;
		issuer.valuation.fair_value = price;
		this->banks.Reprice(id, this->context);
		this->banks.Rate(id, this->GetAccounts(id), this->context, CreditReviewKind::Initial);
		this->banks.Reprice(id, this->context);
		return id;
	}

	/**
	 * Let a company buy shares of another from the float, outside the test's money (it set up the holdings).
	 * @param holder The buyer.
	 * @param issuer The issuer.
	 * @param count The shares.
	 */
	void Give(CompanyID holder, CompanyID issuer, int64_t count)
	{
		StockIssuer &target = this->stocks.issuers.Get(issuer);
		target.public_shares -= ShareCount{count};
		target.holdings[holder] += ShareCount{count};
	}

	bool IsCompany(CompanyID company) const override { return company < this->companies.size() && this->banks.HasCompany(company); }
	bool IsListed(CompanyID company) const override { return this->stocks.HasCompany(company) && this->stocks.Get(company).listed; }
	Money GetAvailableCash(CompanyID company) const override { return this->companies[company.base()].cash; }
	const PledgeAssets &GetAssets() const override { return this->assets; }

	/**
	 * Get a company's figures as the shell would gather them.
	 * @param company The company.
	 * @return The figures, the debt market's part included.
	 */
	CompanyAccounts GetAccounts(CompanyID company) const override
	{
		const TestDebtCompany &c = this->companies[company.base()];
		CompanyAccounts accounts;
		accounts.cash = c.cash;
		accounts.available_cash = c.cash;
		accounts.vehicles = c.vehicles;
		accounts.shareholdings = this->stocks.GetHoldingsFairValue(company);
		accounts.quarters = 12;
		accounts.quarterly_profit.fill(c.quarterly_profit);
		accounts.quarterly_costs = 50'000;
		accounts.crown_limit = 500'000;
		this->debt.FillAccounts(company, accounts, this->banks, this->assets);
		return accounts;
	}

	/**
	 * Book a settlement as the shell does and check the invariants and the conservation of money.
	 * @param settlement The settlement.
	 */
	void Apply(const DebtSettlement &settlement)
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
		this->events.insert(this->events.end(), settlement.events.begin(), settlement.events.end());
		this->credit_events.insert(this->credit_events.end(), settlement.bank.events.begin(), settlement.bank.events.end());
		Money sum = 0;
		for (const BankCashFlow &flow : settlement.bank.flows) sum += flow.amount;
		Money flows = 0;
		for (const DebtCashFlow &flow : settlement.flows) flows += flow.amount;
		CHECK(flows == 0); // every settlement of the instruments sums to zero on its own
		this->CheckInvariants();
	}

	/** Check every model's invariants and that no money was created or destroyed. */
	void CheckInvariants() const
	{
		const std::optional<std::string> debt_problem = this->debt.FindInconsistency();
		INFO("debt: " << debt_problem.value_or("none"));
		REQUIRE_FALSE(debt_problem.has_value());
		const std::optional<std::string> bank_problem = this->banks.FindInconsistency();
		INFO("banks: " << bank_problem.value_or("none"));
		REQUIRE_FALSE(bank_problem.has_value());
		const std::optional<std::string> stock_problem = this->stocks.FindInconsistency();
		INFO("stocks: " << stock_problem.value_or("none"));
		REQUIRE_FALSE(stock_problem.has_value());
		Money total = this->outside;
		for (const TestDebtCompany &c : this->companies) total += c.cash;
		CHECK(total == this->start_money);
	}

	/**
	 * Play a month: every day accrues, then the monthly work of every company, the seizures, the
	 * auctions that close and the offers that lapse.
	 */
	void Month()
	{
		const TimerGameEconomy::Date next = DebtTestMonthStart(this->context.today, 1);
		const uint days = static_cast<uint>((next - this->context.today).base());
		for (uint day = 0; day < days; day++) {
			for (size_t i = 0; i < this->companies.size(); i++) {
				const CompanyID id{static_cast<CompanyID::BaseType>(i)};
				this->banks.AccrueDay(id, 0, std::max<Money>(-this->companies[i].cash, 0));
			}
			this->debt.AccrueDay(this->banks);
		}
		this->context.today = next;
		const bool new_quarter = TimerGameEconomy::ConvertDateToYMD(next).month % 3 == 0;
		for (size_t i = 0; i < this->companies.size(); i++) {
			const CompanyID id{static_cast<CompanyID::BaseType>(i)};
			if (!this->banks.HasCompany(id)) continue;
			this->Apply(this->debt.RunMonth(id, this->GetAccounts(id), this->banks, this->assets, this->context, days, new_quarter));
		}
		this->Apply(this->debt.SeizeDefaulted(this->banks, *this, this->context));
		for (uint32_t auction : this->debt.auctions.GetDue(this->context.today)) this->Apply(this->debt.CloseAuction(auction, this->banks, *this, this->context));
		this->Apply(this->debt.LapseOffers(this->context));
	}

	/**
	 * Count the events of a kind so far.
	 * @param kind The kind.
	 * @return The number.
	 */
	size_t Count(DebtEventKind kind) const
	{
		return static_cast<size_t>(std::ranges::count(this->events, kind, &DebtEvent::kind));
	}

	/**
	 * Get a company's net assets (the stock exchange's book value) from its balance sheet.
	 * @param company The company.
	 * @return The net assets.
	 */
	Money NetAssets(CompanyID company) const
	{
		return GetNetAssets(this->banks.GetBalanceSheet(company, this->GetAccounts(company)));
	}

	/**
	 * Get a company's credit score as a review would give it now.
	 * @param company The company.
	 * @return The score.
	 */
	int Score(CompanyID company) const
	{
		return AssessCredit(this->banks.GetAssessmentInputs(company, this->GetAccounts(company), this->context)).score;
	}

	/**
	 * Make terms of a loan.
	 * @param principal The principal.
	 * @param months The term.
	 * @param security The security, if any.
	 * @param keep Whether the lender keeps the collateral on a default.
	 * @return The terms, at the base rate plus 3 %.
	 */
	CompanyLoanTerms Terms(Money principal, uint16_t months, AssetRef security = {}, bool keep = false) const
	{
		return {principal, BasisPoints{this->context.base_rate.base() + 300}, months, security, keep};
	}

	/**
	 * Offer a loan and have it accepted.
	 * @param lender The lender.
	 * @param borrower The borrower.
	 * @param terms The terms.
	 * @return The loan's number.
	 */
	uint32_t Lend(CompanyID lender, CompanyID borrower, const CompanyLoanTerms &terms)
	{
		REQUIRE(this->debt.QuoteLoanProposal(lender, borrower, true, terms, this->banks, *this, this->context).IsAllowed());
		this->Apply(this->debt.ProposeLoan(lender, borrower, true, terms, this->banks, *this, this->context));
		const uint32_t offer = this->debt.offers.offers.back().id;
		const CompanyLoanQuote quote = this->debt.QuoteLoanAcceptance(borrower, offer, terms, this->banks, *this, this->context);
		INFO("acceptance refused: " << int{to_underlying(quote.refusal)});
		REQUIRE(quote.IsAllowed());
		this->Apply(this->debt.AcceptLoan(borrower, offer, terms, this->banks, *this, this->context));
		return this->debt.loans.loans.back().id;
	}
};

TEST_CASE("Debt market - a bond through its coupons to maturity, on the balance sheet and in the rating", "[corporate]")
{
	TestDebtEconomy economy;
	const CompanyID issuer = economy.Add(3'000'000, 4'000'000, 300'000);
	const CreditGrade grade = economy.banks.Get(issuer).record.grade;
	REQUIRE(IsCreditGradeAtLeast(grade, BOND_MIN_GRADE));

	const BondQuote quote = economy.debt.QuoteBondIssue(issuer, 5, 1'000'000, economy.banks, economy, economy.context);
	REQUIRE(quote.IsAllowed());
	CHECK(quote.coupon.spread == GetCreditSpread(grade));
	const Money assets_before = economy.NetAssets(issuer);
	economy.Apply(economy.debt.IssueBond(issuer, 5, 1'000'000, economy.banks, economy, economy.context));
	/* One balance sheet: the bond is a debt position; net assets fall only by the fee. */
	const CompanyBalanceSheet sheet = economy.banks.GetBalanceSheet(issuer, economy.GetAccounts(issuer));
	CHECK(GetTotalDebt(sheet) == 1'000'000);
	CHECK(std::ranges::count(sheet.debts, DebtKind::Bond, &DebtPosition::kind) == 1);
	CHECK(economy.NetAssets(issuer) == assets_before - quote.fee);
	CHECK(GetAnnualInterestCost(sheet) == ApplyBasisPoints(1'000'000, quote.coupon.total, Rounding::Up));
	/* Borrowing never raises the grade. */
	CHECK(IsCreditGradeAtLeast(grade, economy.banks.Get(issuer).record.grade));

	Money interest_recorded = 0;
	for (int month = 0; month < 61; month++) {
		economy.Month();
		interest_recorded += economy.banks.Get(issuer).interest_paid[0];
	}
	CHECK(economy.debt.bonds.bonds.empty());
	CHECK(economy.Count(DebtEventKind::CouponPaid) == 10);
	CHECK(economy.Count(DebtEventKind::BondRepaid) == 1);
	CHECK(economy.Count(DebtEventKind::PaymentMissed) == 0);
	CHECK(interest_recorded > 0); // the coupons joined the interest record: earnings before interest add them back
	CHECK_FALSE(economy.banks.Get(issuer).record.in_arrears);
}

TEST_CASE("Debt market - a maturity the company cannot pay: arrears, default, no new credit", "[corporate]")
{
	TestDebtEconomy economy;
	const CompanyID issuer = economy.Add(2'000'000, 4'000'000, 300'000);
	economy.Apply(economy.debt.IssueBond(issuer, 5, 1'000'000, economy.banks, economy, economy.context));
	/* Fast forward to the month before maturity, then spend the cash. */
	Bond &bond = economy.debt.bonds.bonds.front();
	economy.context.today = DebtTestMonthStart(bond.maturity, 0) - 31;
	bond.accrual_start = bond.period_start = DebtTestMonthStart(bond.maturity, 0) - 184;
	bond.next_coupon = bond.maturity;
	economy.outside += economy.companies[issuer.base()].cash;
	economy.companies[issuer.base()].cash = 0;
	economy.Month();
	CHECK(economy.debt.GetArrears(issuer) > 1'000'000);
	CHECK(economy.banks.Get(issuer).record.in_arrears);
	CHECK(economy.banks.Get(issuer).record.grade == CreditGrade::C);
	CHECK(std::ranges::count(economy.credit_events, CreditEventKind::ArrearsStarted, &CreditEvent::kind) == 1);
	/* No new credit but the Crown's, no bonds, no lending. */
	CHECK(economy.debt.QuoteBondIssue(issuer, 5, 100'000, economy.banks, economy, economy.context).refusal == DebtRefusal::InArrears);
	const CompanyID other = economy.Add(1'000'000, 1'000'000, 100'000);
	CHECK(economy.debt.QuoteLoanProposal(issuer, other, true, economy.Terms(50'000, 12), economy.banks, economy, economy.context).refusal == DebtRefusal::InArrears);
	for (int month = 0; month < CREDIT_DEFAULT_GRACE_MONTHS; month++) economy.Month();
	CHECK(economy.banks.Get(issuer).record.grade == CreditGrade::D);
	CHECK(std::ranges::count(economy.credit_events, CreditEventKind::Default, &CreditEvent::kind) == 1);
	const std::vector<DebtClaim> claims = economy.debt.GetClaims(issuer, 0, economy.banks, economy.assets, economy.context);
	REQUIRE(claims.size() == 1);
	CHECK(claims[0].in_default);
	CHECK(claims[0].creditor.kind == CreditorKind::Public);
	CHECK(claims[0].seniority == DebtSeniority::Senior);

	/* The cash returns: everything overdue is collected and the arrears are cured. */
	economy.companies[issuer.base()].cash += 3'000'000;
	economy.start_money += 3'000'000;
	economy.Month();
	CHECK(economy.debt.bonds.bonds.empty());
	CHECK_FALSE(economy.banks.Get(issuer).record.in_arrears);
	CHECK(std::ranges::count(economy.credit_events, CreditEventKind::ArrearsCured, &CreditEvent::kind) == 1);
}

TEST_CASE("Debt market - a loan offered, accepted, served and repaid; an offer that lapses", "[corporate]")
{
	TestDebtEconomy economy;
	const CompanyID lender = economy.Add(2'000'000, 2'000'000, 200'000);
	const CompanyID borrower = economy.Add(200'000, 2'000'000, 150'000);
	const Money lender_assets = economy.NetAssets(lender);
	const Money borrower_assets = economy.NetAssets(borrower);
	const uint32_t loan = economy.Lend(lender, borrower, economy.Terms(500'000, 12));
	CHECK(economy.companies[borrower.base()].cash == 700'000);
	CHECK(economy.companies[lender.base()].cash == 1'500'000);
	/* The borrower's balance sheet has the debt and the cash; the lender's a receivable worth at most its face value. */
	CHECK(economy.NetAssets(borrower) == borrower_assets);
	CHECK(economy.NetAssets(lender) <= lender_assets);
	CHECK(economy.debt.GetReceivablesValue(lender, economy.banks, economy.assets) <= 500'000);

	for (int month = 0; month < 3; month++) economy.Month();
	CHECK(economy.Count(DebtEventKind::LoanInterestPaid) == 3);
	CHECK(economy.companies[lender.base()].cash > 1'500'000);
	/* Early repayment in full with the interest accrued this month. */
	const CompanyLoanQuote repay = economy.debt.QuoteLoanRepayment(borrower, loan, 500'000, economy, economy.context);
	REQUIRE(repay.IsAllowed());
	economy.Apply(economy.debt.RepayLoan(borrower, loan, 500'000, economy.banks, economy, economy.context));
	CHECK(economy.debt.loans.loans.empty());

	/* An offer nobody answers stands longer than a month (a monthly reviewer sees it), then lapses. */
	economy.Apply(economy.debt.ProposeLoan(lender, borrower, true, economy.Terms(100'000, 12), economy.banks, economy, economy.context));
	const uint32_t offer = economy.debt.offers.offers.back().id;
	economy.Month();
	CHECK(economy.debt.offers.Find(offer) != nullptr);
	economy.Month();
	CHECK(economy.debt.offers.Find(offer) == nullptr);
	CHECK(economy.Count(DebtEventKind::OfferLapsed) == 1);
	/* A request by the borrower, accepted by the lender, works the same way. */
	economy.Apply(economy.debt.ProposeLoan(borrower, lender, false, economy.Terms(100'000, 12), economy.banks, economy, economy.context));
	const uint32_t request = economy.debt.offers.offers.back().id;
	CHECK(economy.debt.QuoteLoanAcceptance(borrower, request, economy.Terms(100'000, 12), economy.banks, economy, economy.context).refusal == DebtRefusal::NotAddressee);
	economy.Apply(economy.debt.AcceptLoan(lender, request, economy.Terms(100'000, 12), economy.banks, economy, economy.context));
	CHECK(economy.debt.loans.loans.size() == 1);
	CHECK(economy.debt.loans.loans.front().lender == lender);
}

TEST_CASE("Debt market - stale and invalid acceptances are refused", "[corporate]")
{
	TestDebtEconomy economy;
	const CompanyID lender = economy.Add(2'000'000, 2'000'000, 200'000);
	const CompanyID borrower = economy.Add(200'000, 2'000'000, 150'000);
	const CompanyID issuer = economy.Add(500'000, 1'000'000, 50'000);
	economy.Give(borrower, issuer, 2'000);
	const CompanyLoanTerms terms = economy.Terms(300'000, 24, {AssetKind::Shares, issuer, 1'500});
	economy.Apply(economy.debt.ProposeLoan(lender, borrower, true, terms, economy.banks, economy, economy.context));
	const uint32_t offer = economy.debt.offers.offers.back().id;
	auto refusal = [&](const CompanyLoanTerms &seen) { return economy.debt.QuoteLoanAcceptance(borrower, offer, seen, economy.banks, economy, economy.context).refusal; };
	CHECK(refusal(terms) == DebtRefusal::None);

	/* What was seen is what is on offer. */
	CompanyLoanTerms other = terms;
	other.principal += 1;
	CHECK(refusal(other) == DebtRefusal::TermsChanged);
	other = terms;
	other.security.quantity = 1'000;
	CHECK(refusal(other) == DebtRefusal::TermsChanged);
	/* The borrower's rating fell since the offer. */
	CreditRecord &record = economy.banks.companies.Get(borrower).record;
	const CreditGrade grade = record.grade;
	record.grade = CreditGrade::CCC;
	CHECK(refusal(terms) == DebtRefusal::BorrowerDowngraded);
	record.grade = grade;
	/* The base rate rose above the offered rate. */
	economy.context.base_rate = BasisPoints{terms.rate.base() + 25};
	CHECK(refusal(terms) == DebtRefusal::RateBelowBase);
	economy.context.base_rate = BasisPoints{500};
	/* The pledged shares were sold meanwhile. */
	economy.stocks.issuers.Get(issuer).holdings[borrower] = ShareCount{1'000};
	economy.stocks.issuers.Get(issuer).public_shares += ShareCount{1'000};
	CHECK(refusal(terms) == DebtRefusal::NotEnoughFreeAssets);
	economy.Give(borrower, issuer, 1'000);
	/* The lender spent its cash. */
	economy.companies[lender.base()].cash = 1'000;
	CHECK(refusal(terms) == DebtRefusal::NotEnoughCash);
	economy.companies[lender.base()].cash = 2'000'000;
	/* Only the addressee, only before it lapses. */
	CHECK(economy.debt.QuoteLoanAcceptance(lender, offer, terms, economy.banks, economy, economy.context).refusal == DebtRefusal::NotAddressee);
	economy.context.today = economy.context.today + COMPANY_LOAN_OFFER_DAYS;
	CHECK(refusal(terms) == DebtRefusal::OfferExpired);
	economy.context.today = economy.context.today - COMPANY_LOAN_OFFER_DAYS;
	CHECK(refusal(terms) == DebtRefusal::None);

	/* Proposals out of bounds. */
	auto propose = [&](const CompanyLoanTerms &t) { return economy.debt.QuoteLoanProposal(lender, borrower, true, t, economy.banks, economy, economy.context).refusal; };
	CHECK(propose(economy.Terms(COMPANY_LOAN_MIN_PRINCIPAL - 1, 12)) == DebtRefusal::BelowMinimum);
	CHECK(propose(economy.Terms(0, 12)) == DebtRefusal::InvalidAmount);
	CHECK(propose(economy.Terms(100'000, 3)) == DebtRefusal::InvalidTerm);
	CHECK(propose({100'000, BasisPoints{100}, 12, {}, false}) == DebtRefusal::InvalidRate);
	CHECK(propose({100'000, BasisPoints{500 + COMPANY_LOAN_MAX_MARGIN.base() + 1}, 12, {}, false}) == DebtRefusal::InvalidRate);
	CHECK(propose(economy.Terms(100'000, 12, {AssetKind::Shares, borrower, 100})) == DebtRefusal::InvalidSecurity); // its own shares
	CHECK(propose(economy.Terms(100'000, 12, {AssetKind::Shares, lender, 100}, true)) == DebtRefusal::InvalidSecurity); // the lender cannot keep its own shares
	/* Nor lend against them at all: on a default its own shares would be sold to pay itself, and a sale of the lender buys them out after its estate is paid. */
	CHECK(propose(economy.Terms(100'000, 12, {AssetKind::Shares, lender, 100})) == DebtRefusal::InvalidSecurity);
	CHECK(propose(economy.Terms(100'000, 12, {}, true)) == DebtRefusal::InvalidSecurity);
	CHECK(propose(economy.Terms(5'000'000, 12)) == DebtRefusal::NotEnoughCash);
	CHECK(economy.debt.QuoteLoanProposal(lender, lender, true, economy.Terms(100'000, 12), economy.banks, economy, economy.context).refusal == DebtRefusal::OwnCompany);
	for (size_t i = economy.debt.offers.CountMadeBy(lender); i < COMPANY_LOAN_MAX_OPEN_OFFERS; i++) {
		economy.Apply(economy.debt.ProposeLoan(lender, borrower, true, economy.Terms(20'000, 12), economy.banks, economy, economy.context));
	}
	CHECK(propose(economy.Terms(20'000, 12)) == DebtRefusal::TooManyOffers);
	/* Withdraw and decline. */
	CHECK(economy.debt.QuoteLoanAnswer(borrower, offer, CompanyLoanAction::Withdraw, economy.context) == DebtRefusal::NotProposer);
	CHECK(economy.debt.QuoteLoanAnswer(lender, offer, CompanyLoanAction::Decline, economy.context) == DebtRefusal::NotAddressee);
	economy.Apply(economy.debt.AnswerLoan(borrower, offer, CompanyLoanAction::Decline, economy.context));
	CHECK(economy.debt.offers.Find(offer) == nullptr);
	CHECK(economy.Count(DebtEventKind::OfferDeclined) == 1);
}

TEST_CASE("Debt market - pledge to a company, default, seizure, contested auction, proceeds split", "[corporate]")
{
	TestDebtEconomy economy;
	const CompanyID lender = economy.Add(3'000'000, 2'000'000, 200'000);
	const CompanyID borrower = economy.Add(100'000, 1'000'000, 0);
	const CompanyID issuer = economy.Add(500'000, 1'000'000, 50'000, SharePrice{50 * SHARE_PRICE_SCALE});
	const CompanyID bidder_a = economy.Add(2'000'000, 1'000'000, 100'000);
	const CompanyID bidder_b = economy.Add(2'000'000, 1'000'000, 100'000);
	economy.Give(borrower, issuer, 5'000); // worth 250,000
	const uint32_t loan = economy.Lend(lender, borrower, economy.Terms(150'000, 24, {AssetKind::Shares, issuer, 4'000}));
	CHECK(economy.debt.liens.GetPledged(borrower, {AssetKind::Shares, issuer, 0}) == 4'000);
	/* The pledged shares cannot be pledged again; the free ones can. */
	CHECK(economy.debt.QuotePledge(borrower, Lender::MeridianCapital, {AssetKind::Shares, issuer, 1'001}, economy.banks, economy, economy.context).refusal == DebtRefusal::NotEnoughFreeAssets);
	CHECK(economy.debt.QuotePledge(borrower, Lender::MeridianCapital, {AssetKind::Shares, issuer, 1'000}, economy.banks, economy, economy.context).IsAllowed());
	CHECK(economy.debt.QuoteRelease(borrower, economy.debt.liens.liens.front().id, economy.banks, economy, economy.context).refusal == DebtRefusal::NotReleasable);
	/* The secured loan is worth its face value to the lender even as the borrower weakens. */
	CHECK(economy.debt.GetReceivablesValue(lender, economy.banks, economy.assets) == 150'000);

	/* The borrower spends its cash and pays nothing: three months in arrears, then the seizure. */
	economy.outside += economy.companies[borrower.base()].cash;
	economy.companies[borrower.base()].cash = 0;
	for (int month = 0; month < COMPANY_LOAN_SEIZURE_MONTHS; month++) economy.Month();
	REQUIRE(economy.Count(DebtEventKind::Seized) == 1);
	REQUIRE(economy.debt.auctions.auctions.size() == 1);
	const Auction &auction = economy.debt.auctions.auctions.front();
	const uint32_t id = auction.id;
	CHECK(auction.reserve == GetAuctionReserve(200'000));
	CHECK(economy.debt.liens.liens.front().state == LienState::Seized);
	CHECK(economy.debt.QuoteRelease(borrower, economy.debt.liens.liens.front().id, economy.banks, economy, economy.context).refusal == DebtRefusal::NotReleasable);

	/* Who may bid: not the defaulter, not its creditor, not the issuer of the shares, not with too little cash. */
	auto bid = [&](CompanyID company, Money amount) { return economy.debt.QuoteBid(company, id, amount, economy.banks, economy, economy.context); };
	CHECK(bid(borrower, 300'000) == DebtRefusal::ExcludedBidder);
	CHECK(bid(lender, 300'000) == DebtRefusal::ExcludedBidder);
	CHECK(bid(issuer, 300'000) == DebtRefusal::ExcludedBidder);
	CHECK(bid(bidder_a, auction.reserve - 1) == DebtRefusal::BelowReserve);
	CHECK(bid(bidder_a, 3'000'000) == DebtRefusal::NotEnoughCash);
	economy.Apply(economy.debt.Bid(bidder_a, id, 180'000, economy.banks, economy, economy.context));
	economy.Apply(economy.debt.Bid(bidder_b, id, 210'000, economy.banks, economy, economy.context));
	economy.Apply(economy.debt.Bid(bidder_a, id, 205'000, economy.banks, economy, economy.context));

	const Money owed = economy.debt.loans.Find(loan)->principal;
	const Money lender_cash = economy.companies[lender.base()].cash;
	const Money borrower_cash = economy.companies[borrower.base()].cash;
	economy.Month();
	CHECK(economy.Count(DebtEventKind::AuctionAwarded) == 1);
	/* The highest bid won and paid; the shares moved, bypassing the monthly volume. */
	CHECK(economy.companies[bidder_b.base()].cash == 2'000'000 - 210'000);
	CHECK(economy.companies[bidder_a.base()].cash == 2'000'000);
	CHECK(economy.stocks.Get(issuer).holdings[bidder_b] == ShareCount{4'000});
	CHECK(economy.stocks.Get(issuer).holdings[borrower] == ShareCount{1'000});
	/* The proceeds less the fee went to the lender up to what was owed (a month's unpaid interest more than
	 * before), the surplus to the borrower; the loan is repaid in full. */
	const AuctionOutcome outcome = GetAuctionOutcome(bidder_b, 210'000);
	const Money to_lender = economy.companies[lender.base()].cash - lender_cash;
	const Money to_borrower = economy.companies[borrower.base()].cash - borrower_cash;
	CHECK(to_lender + to_borrower == outcome.net);
	CHECK(to_lender > owed);
	CHECK(to_borrower > 0);
	CHECK(economy.debt.loans.loans.empty());
	CHECK(economy.debt.liens.liens.empty());
	CHECK_FALSE(economy.banks.Get(borrower).record.in_arrears);
}

TEST_CASE("Debt market - auctions closed together: one bidder never wins two lots with the cash for one", "[corporate]")
{
	/* The court closes every auction of a company it settles in one settlement that is applied afterwards
	 * (InsolvencyCourt::CloseAuctionsOf()): the cash a bidder won one lot with must not pay for the next. */
	TestDebtEconomy economy;
	const CompanyID lender_a = economy.Add(3'000'000, 2'000'000, 200'000);
	const CompanyID lender_b = economy.Add(3'000'000, 2'000'000, 200'000);
	const CompanyID borrower = economy.Add(0, 1'000'000, 0);
	const CompanyID issuer_a = economy.Add(500'000, 1'000'000, 50'000, SharePrice{50 * SHARE_PRICE_SCALE});
	const CompanyID issuer_b = economy.Add(500'000, 1'000'000, 50'000, SharePrice{50 * SHARE_PRICE_SCALE});
	const CompanyID bidder = economy.Add(300'000, 1'000'000, 100'000);
	economy.Give(borrower, issuer_a, 4'000); // worth 200,000
	economy.Give(borrower, issuer_b, 4'000);
	economy.Lend(lender_a, borrower, economy.Terms(150'000, 24, {AssetKind::Shares, issuer_a, 4'000}));
	economy.Lend(lender_b, borrower, economy.Terms(150'000, 24, {AssetKind::Shares, issuer_b, 4'000}));
	economy.outside += economy.companies[borrower.base()].cash;
	economy.companies[borrower.base()].cash = 0;
	for (int month = 0; month < COMPANY_LOAN_SEIZURE_MONTHS; month++) economy.Month();
	REQUIRE(economy.debt.auctions.auctions.size() == 2);
	std::vector<uint32_t> ids;
	for (const Auction &auction : economy.debt.auctions.auctions) ids.push_back(auction.id);
	const Money bid = economy.debt.auctions.auctions.front().reserve + 10'000;
	REQUIRE(bid <= 300'000);
	REQUIRE(bid * 2 > 300'000);
	for (uint32_t id : ids) economy.Apply(economy.debt.Bid(bidder, id, bid, economy.banks, economy, economy.context));

	DebtSettlement together;
	CompanyMoney committed{};
	for (uint32_t id : ids) AppendDebtSettlement(together, economy.debt.CloseAuction(id, economy.banks, economy, economy.context, &committed));
	economy.Apply(together);
	CHECK(economy.Count(DebtEventKind::AuctionAwarded) == 1);
	CHECK(economy.Count(DebtEventKind::SoldToPublic) == 1);
	CHECK(committed[bidder] == bid);
	CHECK(economy.companies[bidder.base()].cash == 300'000 - bid);
	CHECK(economy.companies[bidder.base()].cash >= 0);
}

TEST_CASE("Debt market - nobody bids: the public buys at the reserve; a lender may keep the shares", "[corporate]")
{
	TestDebtEconomy economy;
	const CompanyID lender = economy.Add(3'000'000, 2'000'000, 200'000);
	const CompanyID borrower = economy.Add(0, 1'000'000, 0);
	const CompanyID issuer = economy.Add(500'000, 1'000'000, 50'000, SharePrice{20 * SHARE_PRICE_SCALE});
	economy.Give(borrower, issuer, 5'000); // worth 100,000
	const uint32_t first = economy.Lend(lender, borrower, economy.Terms(150'000, 12, {AssetKind::Shares, issuer, 5'000}));
	economy.outside += economy.companies[borrower.base()].cash;
	economy.companies[borrower.base()].cash = 0;
	for (int month = 0; month <= COMPANY_LOAN_SEIZURE_MONTHS; month++) economy.Month();
	CHECK(economy.Count(DebtEventKind::SoldToPublic) == 1);
	/* The public paid the reserve; the lender got the net proceeds; the rest stays owed and unsecured. */
	CHECK(economy.stocks.Get(issuer).holdings[borrower] == ShareCount{0});
	const CompanyLoan *rest = economy.debt.loans.Find(first);
	REQUIRE(rest != nullptr);
	CHECK(rest->principal > 0);
	CHECK(economy.debt.liens.liens.empty());
	CHECK(economy.debt.GetClaims(borrower, 0, economy.banks, economy.assets, economy.context).front().liens.empty());

	/* A lender that keeps collateral takes shares worth what is owed, rounded up to whole shares; the rest is released. */
	TestDebtEconomy keeping;
	const CompanyID k_lender = keeping.Add(3'000'000, 2'000'000, 200'000);
	const CompanyID k_borrower = keeping.Add(0, 1'000'000, 0);
	const CompanyID k_issuer = keeping.Add(500'000, 1'000'000, 50'000, SharePrice{20 * SHARE_PRICE_SCALE});
	keeping.Give(k_borrower, k_issuer, 20'000); // worth 400,000
	keeping.Lend(k_lender, k_borrower, keeping.Terms(100'000, 12, {AssetKind::Shares, k_issuer, 20'000}, true));
	keeping.outside += keeping.companies[k_borrower.base()].cash;
	keeping.companies[k_borrower.base()].cash = 0;
	for (int month = 0; month < COMPANY_LOAN_SEIZURE_MONTHS; month++) keeping.Month();
	CHECK(keeping.Count(DebtEventKind::CollateralKept) == 1);
	CHECK(keeping.debt.loans.loans.empty());
	const ShareCount kept = keeping.stocks.Get(k_issuer).holdings[k_lender];
	CHECK(kept > ShareCount{5'000}); // owed (100,000 plus three months of interest) at 20 a share
	CHECK(kept < ShareCount{5'300});
	CHECK(keeping.stocks.Get(k_issuer).holdings[k_borrower] == ShareCount{20'000} - kept);
	CHECK(keeping.debt.liens.liens.empty());
}

TEST_CASE("Debt market - shares pledged to a bank raise its limit; a default makes it seize them", "[corporate]")
{
	TestDebtEconomy economy;
	const CompanyID borrower = economy.Add(0, 1'000'000, 25'000);
	const CompanyID issuer = economy.Add(500'000, 1'000'000, 50'000, SharePrice{100 * SHARE_PRICE_SCALE});
	const CompanyID bidder = economy.Add(5'000'000, 1'000'000, 100'000);
	economy.Give(borrower, issuer, 5'000); // worth 500,000
	const BankFacilityTerms before = economy.banks.GetFacilityTerms(borrower, Lender::MeridianCapital, economy.GetAccounts(borrower), economy.context);
	CHECK(before.limit.secured_extension == 0);
	CHECK(economy.debt.QuotePledge(borrower, Lender::CrownSavings, {AssetKind::Shares, issuer, 5'000}, economy.banks, economy, economy.context).refusal == DebtRefusal::NoPledgesTaken);
	const LienQuote pledge = economy.debt.QuotePledge(borrower, Lender::MeridianCapital, {AssetKind::Shares, issuer, 5'000}, economy.banks, economy, economy.context);
	REQUIRE(pledge.IsAllowed());
	CHECK(pledge.lending_value == 300'000); // 60 % of 500,000
	economy.Apply(economy.debt.Pledge(borrower, Lender::MeridianCapital, {AssetKind::Shares, issuer, 5'000}, economy.banks, economy, economy.context));
	const BankFacilityTerms after = economy.banks.GetFacilityTerms(borrower, Lender::MeridianCapital, economy.GetAccounts(borrower), economy.context);
	CHECK(after.limit.collateral == 300'000);
	CHECK(after.limit.secured_extension > 0);
	CHECK(after.limit.ceiling == before.limit.ceiling + after.limit.secured_extension);
	CHECK(after.available > before.available);
	CHECK(pledge.limit_after == after.limit.limit);
	/* The secured ceiling stops at 80 % of the asset value however much is pledged. */
	CHECK(after.limit.ceiling <= ApplyBasisPoints(after.limit.asset_value, GetLenderProfile(Lender::MeridianCapital).secured_advance, Rounding::Down));

	/* Borrow it all; the release is refused while the bank relies on the collateral. */
	BankRequest draw{borrower, Lender::MeridianCapital, BankAction::Draw, after.available, economy.GetAccounts(borrower), economy.context};
	REQUIRE(economy.banks.Quote(draw).IsAllowed());
	DebtSettlement drawn;
	drawn.bank = economy.banks.Execute(draw);
	economy.Apply(drawn);
	const uint32_t lien = economy.debt.liens.liens.front().id;
	CHECK(economy.debt.QuoteRelease(borrower, lien, economy.banks, economy, economy.context).refusal == DebtRefusal::CollateralNeeded);
	/* The pledged shares cannot be sold or cancelled by a merger. */
	const ShareCount pledged{economy.debt.liens.GetPledged(borrower, {AssetKind::Shares, issuer, 0})};
	StockTradeRequest sale{borrower, StockTradeAction::Sell, issuer, ShareCount{100}, 0, pledged};
	CHECK(economy.stocks.QuoteTrade(sale).refusal == StockRefusal::Pledged);
	CHECK(economy.stocks.GetTradeRange(sale).refusal == StockRefusal::Pledged);

	/* The cash is spent: arrears, default after the grace period, and Meridian seizes at once. */
	economy.outside += economy.companies[borrower.base()].cash;
	economy.companies[borrower.base()].cash = 0;
	int months = 0;
	while (economy.Count(DebtEventKind::Seized) == 0 && months < 12) {
		economy.Month();
		months++;
	}
	CHECK(months == CREDIT_DEFAULT_GRACE_MONTHS + 1);
	CHECK(economy.banks.Get(borrower).record.grade == CreditGrade::D);
	REQUIRE(economy.debt.auctions.auctions.size() == 1);
	const uint32_t auction = economy.debt.auctions.auctions.front().id;
	economy.Apply(economy.debt.Bid(bidder, auction, 450'000, economy.banks, economy, economy.context));
	economy.Month();
	CHECK(economy.Count(DebtEventKind::AuctionAwarded) == 1);
	CHECK(economy.stocks.Get(issuer).holdings[bidder] == ShareCount{5'000});
	/* The collateral covered only part of the loan: the whole net proceeds repaid the bank, nothing was left
	 * for the borrower, and the rest of the loan stays owed (and overdue). */
	const Money net = GetAuctionOutcome(bidder, 450'000).net;
	const bool repaid = std::ranges::any_of(economy.credit_events, [&](const CreditEvent &e) {
		return e.kind == CreditEventKind::Repay && e.company == borrower && e.lender == Lender::MeridianCapital && e.amount == net;
	});
	CHECK(repaid);
	CHECK(economy.companies[borrower.base()].cash == 0);
	CHECK(economy.banks.Get(borrower).facilities[to_underlying(Lender::MeridianCapital)].drawn > 0);
	CHECK(economy.debt.liens.liens.empty());
}

TEST_CASE("Debt market - exploits: loans in a circle create no assets, earnings, rating or score", "[corporate]")
{
	TestDebtEconomy economy;
	const CompanyID a = economy.Add(2'000'000, 2'000'000, 150'000);
	const CompanyID b = economy.Add(2'000'000, 2'000'000, 150'000);
	const Money assets_a = economy.NetAssets(a);
	const Money assets_b = economy.NetAssets(b);
	const int score_a = economy.Score(a);
	const int score_b = economy.Score(b);
	const Money asset_value_a = GetAssetValue(economy.banks.GetBalanceSheet(a, economy.GetAccounts(a)));
	const Money debt_a = GetTotalDebt(economy.banks.GetBalanceSheet(a, economy.GetAccounts(a)));

	/* A lends B a million and B lends A a million, at a high rate. */
	CompanyLoanTerms terms = economy.Terms(1'000'000, 60);
	terms.rate = BasisPoints{economy.context.base_rate.base() + COMPANY_LOAN_MAX_MARGIN.base()};
	economy.Lend(a, b, terms);
	economy.Lend(b, a, terms);
	/* No assets from nothing: book values do not rise. */
	CHECK(economy.NetAssets(a) <= assets_a);
	CHECK(economy.NetAssets(b) <= assets_b);
	/* Debt rose by a million, the asset value by at most a million: lenders count a circle as more debt. */
	const CompanyBalanceSheet sheet = economy.banks.GetBalanceSheet(a, economy.GetAccounts(a));
	CHECK(GetTotalDebt(sheet) == debt_a + 1'000'000);
	CHECK(GetAssetValue(sheet) <= asset_value_a + 1'000'000);
	/* No rating from nothing. */
	CHECK(economy.Score(a) <= score_a);
	CHECK(economy.Score(b) <= score_b);

	/* Interest paid in a circle: the payer's interest is an expense added back in the earnings before
	 * interest; the receiver's is not earnings (a capital flow), so neither EBIT nor the retained earnings
	 * (which pay dividends into the founder's fortune) grow. */
	CHECK(_ledger_categories[to_underlying(LedgerCategory::LoanInterestReceived)].flow_class == LedgerFlowClass::Capital);
	CHECK(_ledger_categories[to_underlying(LedgerCategory::LoanInterestPaid)].flow_class == LedgerFlowClass::OperatingExpense);
	CHECK(_ledger_categories[to_underlying(LedgerCategory::CompanyLoans)].flow_class == LedgerFlowClass::Capital);
	const Money cash_a = economy.companies[a.base()].cash;
	const Money cash_b = economy.companies[b.base()].cash;
	for (int month = 0; month < 3; month++) economy.Month();
	CHECK(economy.companies[a.base()].cash == cash_a); // the same interest both ways
	CHECK(economy.companies[b.base()].cash == cash_b);
	CHECK(economy.banks.Get(a).interest_paid[0] + economy.banks.Get(a).interest_paid[1] > 0); // recorded: EBIT adds it back, interest cover falls
	CHECK(economy.Score(a) <= score_a);
}

TEST_CASE("Debt market - exploits: a defaulter neither lends nor bids; a loan's money is no profit", "[corporate]")
{
	TestDebtEconomy economy;
	const CompanyID rich = economy.Add(3'000'000, 2'000'000, 200'000);
	const CompanyID defaulter = economy.Add(500'000, 2'000'000, 100'000);
	const CompanyID friend_company = economy.Add(100'000, 2'000'000, 100'000);
	/* The defaulter owes a bond it cannot pay. */
	economy.Apply(economy.debt.IssueBond(defaulter, 5, 200'000, economy.banks, economy, economy.context));
	economy.debt.bonds.bonds.front().coupons_overdue = 10'000;
	CHECK(economy.debt.IsInArrears(defaulter, economy.banks));
	/* It may not move its cash to a friend as a loan while its creditors wait. */
	CHECK(economy.debt.QuoteLoanProposal(defaulter, friend_company, true, economy.Terms(100'000, 12), economy.banks, economy, economy.context).refusal == DebtRefusal::InArrears);
	CHECK(economy.debt.QuoteLoanProposal(friend_company, defaulter, false, economy.Terms(100'000, 12), economy.banks, economy, economy.context).refusal == DebtRefusal::InArrears);
	/* A loan to a company in arrears is allowed (a rescue), but valued at the borrower's grade. */
	CHECK(economy.debt.QuoteLoanProposal(rich, defaulter, true, economy.Terms(100'000, 12), economy.banks, economy, economy.context).IsAllowed());
}

TEST_CASE("Debt market - the issuer of pledged shares is merged away: the buyout repays the debt", "[corporate]")
{
	TestDebtEconomy economy;
	const CompanyID lender = economy.Add(3'000'000, 2'000'000, 200'000);
	const CompanyID borrower = economy.Add(100'000, 1'000'000, 50'000);
	const CompanyID issuer = economy.Add(500'000, 1'000'000, 50'000, SharePrice{30 * SHARE_PRICE_SCALE});
	economy.Give(borrower, issuer, 4'000);
	economy.Lend(lender, borrower, economy.Terms(80'000, 24, {AssetKind::Shares, issuer, 4'000}));
	/* A merger of the issuer paid every holder 35 a share: 140,000 for the pledged shares, which the merger
	 * paid the borrower (the stock exchange books it); the debt market passes the debt's share to the lender. */
	economy.companies[borrower.base()].cash += 140'000;
	economy.start_money += 140'000;
	economy.stocks.issuers.Get(issuer).holdings[borrower] = ShareCount{0};
	economy.stocks.issuers.Get(issuer).public_shares += ShareCount{4'000};
	const Money lender_cash = economy.companies[lender.base()].cash;
	economy.Apply(economy.debt.SettleBoughtOutShares(issuer, SharePrice{35 * SHARE_PRICE_SCALE}, economy.banks, economy, economy.context));
	CHECK(economy.companies[lender.base()].cash == lender_cash + 80'000);
	CHECK(economy.debt.loans.loans.empty());
	CHECK(economy.debt.liens.liens.empty());

	/* The acquirer of an issuer whose shares it pledged may not merge it: the merger would cancel the collateral. */
	StockMergerRequest merger;
	merger.acquirer = borrower;
	merger.target = issuer;
	merger.acquirer_pledged = ShareCount{1};
	StockIssuer &target = economy.stocks.issuers.Get(issuer);
	target.public_shares = ShareCount{0};
	target.holdings[borrower] = ShareCount{15'000};
	target.total_shares = target.founder_shares + target.holdings[borrower];
	CHECK(economy.stocks.QuoteMerger(merger).refusal == StockRefusal::Pledged);
	merger.acquirer_pledged = ShareCount{0};
	CHECK(economy.stocks.QuoteMerger(merger).refusal != StockRefusal::Pledged);
}

TEST_CASE("Debt market - mergers and removals carry or end every instrument", "[corporate]")
{
	TestDebtEconomy economy;
	const CompanyID a = economy.Add(3'000'000, 2'000'000, 200'000);
	const CompanyID b = economy.Add(1'000'000, 2'000'000, 100'000);
	const CompanyID c = economy.Add(1'000'000, 2'000'000, 100'000);
	const CompanyID issuer = economy.Add(500'000, 1'000'000, 50'000);
	economy.Give(b, issuer, 1'000);
	economy.Apply(economy.debt.IssueBond(b, 10, 200'000, economy.banks, economy, economy.context));
	economy.Lend(a, b, economy.Terms(100'000, 24, {AssetKind::Shares, issuer, 1'000}));
	economy.Lend(b, c, economy.Terms(50'000, 24));
	economy.Apply(economy.debt.ProposeLoan(c, b, true, economy.Terms(30'000, 12), economy.banks, economy, economy.context));

	/* A absorbs B: B's bond and loan to C are A's now; the loan between A and B is gone, its lien released. */
	const DebtSettlement merge = economy.debt.TransferCompany(b, a);
	economy.Apply(merge);
	CHECK(economy.debt.bonds.bonds.front().issuer == a);
	REQUIRE(economy.debt.loans.loans.size() == 1);
	CHECK(economy.debt.loans.loans.front().lender == a);
	CHECK(economy.debt.liens.liens.empty());
	CHECK(economy.debt.offers.offers.empty());
	CHECK(std::ranges::count(merge.events, DebtEventKind::LoanForgiven, &DebtEvent::kind) == 1);

	/* C is deleted: its debt to A is written off. */
	const DebtSettlement removal = economy.debt.RemoveCompany(c, CompanyID::Invalid(), economy.banks, economy.assets);
	economy.Apply(removal);
	CHECK(economy.debt.loans.loans.empty());
	CHECK(std::ranges::count(removal.events, DebtEventKind::DebtWrittenOff, &DebtEvent::kind) == 1);
	/* A is deleted: its bond is written off. */
	economy.Apply(economy.debt.RemoveCompany(a, CompanyID::Invalid(), economy.banks, economy.assets));
	CHECK(economy.debt.bonds.bonds.empty());
}

TEST_CASE("Debt market - a borrower that ceases to exist leaves its collateral to the lending company", "[corporate]")
{
	TestDebtEconomy economy;
	const CompanyID lender = economy.Add(3'000'000, 2'000'000, 200'000);
	const CompanyID borrower = economy.Add(100'000, 1'000'000, 50'000);
	const CompanyID issuer = economy.Add(500'000, 1'000'000, 50'000, SharePrice{10 * SHARE_PRICE_SCALE});
	economy.Give(borrower, issuer, 20'000); // worth 200,000
	economy.Lend(lender, borrower, economy.Terms(50'000, 24, {AssetKind::Shares, issuer, 20'000}));
	const DebtSettlement removal = economy.debt.RemoveCompany(borrower, CompanyID::Invalid(), economy.banks, economy.assets);
	economy.Apply(removal);
	CHECK(economy.stocks.Get(issuer).holdings[lender] == ShareCount{5'000}); // worth what was owed
	CHECK(economy.stocks.Get(issuer).holdings[borrower] == ShareCount{15'000});
	CHECK(economy.debt.loans.loans.empty());
	CHECK(economy.debt.liens.liens.empty());
}
