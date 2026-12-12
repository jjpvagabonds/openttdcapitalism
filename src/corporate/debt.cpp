/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file debt.cpp The shell around the debt market: inputs from the game, settlements through the
 * ledger (and the banks' and the stock exchange's shells), lifecycle and periodic work, diagnostics.
 *
 * The monthly debt service of every company runs here, over all its creditors in order of seniority:
 * the banks' monthly work (credit_market.h), the bonds, the loans from companies, then the one record
 * of arrears. After every company's month, defaulted collateral is seized and due auctions close.
 * Daily: loans between companies accrue interest; offers that lapsed are taken off the book.
 */

#include "../stdafx.h"
#include "bank_base.h"
#include "corporate_gui.h"
#include "corporate_save_version.h"
#include "corporate_text.h"
#include "debt_base.h"
#include "insolvency_func.h"
#include "ledger_func.h"
#include "stock_calc.h"

#include "../company_base.h"
#include "../company_func.h"
#include "../debug.h"
#include "../settings_type.h"
#include "../timer/timer_game_economy.h"

#include "../safeguards.h"

DebtMarket _debt_market;

/** Economy months per quarter, as upstream's timer manager counts them: quarters start in months 0, 3, 6 and 9. */
static constexpr int DEBT_MONTHS_PER_QUARTER = 3;

/* The game as the debt market reads it. */

/**
 * Check whether a company exists and deals with the banks.
 * @param company The company.
 * @return True when it may deal in debt.
 */
bool GameDebtEnvironment::IsCompany(CompanyID company) const
{
	return Company::IsValidID(company) && this->banks.HasCompany(company);
}

/**
 * Check whether a company is listed on the stock exchange.
 * @param company The company.
 * @return True when listed.
 */
bool GameDebtEnvironment::IsListed(CompanyID company) const
{
	return IsStockExchangeEnabled() && GetStockQuote(company).listed;
}

/**
 * Get the cash a company may spend (infinite money counts).
 * @param company The company.
 * @return The cash; zero for a company that does not exist.
 */
Money GameDebtEnvironment::GetAvailableCash(CompanyID company) const
{
	return Company::IsValidID(company) ? GetAvailableMoney(company) : Money{0};
}

/**
 * Get a company's complete figures, the instruments of this environment's debt market included.
 * @param company The company; must exist.
 * @return The figures.
 */
CompanyAccounts GameDebtEnvironment::GetAccounts(CompanyID company) const
{
	CompanyAccounts accounts = GatherBaseCompanyAccounts(company, this->basis);
	this->debt.FillAccounts(company, accounts, this->banks, this->GetAssets());
	return accounts;
}

/**
 * Get the classes of pledgeable assets of the game.
 * @return The classes.
 */
const PledgeAssets &GameDebtEnvironment::GetAssets() const
{
	return GetPledgeAssets();
}

/**
 * Get the court order a company is under (insolvency_court.h), from its credit record.
 * @param company The company.
 * @return The restriction; none for a company the banks do not know.
 */
CourtRestriction GameDebtEnvironment::GetCourt(CompanyID company) const
{
	return this->banks.HasCompany(company) ? this->banks.Get(company).record.court : CourtRestriction::None;
}

/**
 * Get the classes of pledgeable assets of the game: shareholdings (industries join in M3).
 * @return The classes.
 */
const PledgeAssets &GetPledgeAssets()
{
	static const PledgeAssets assets = []() {
		PledgeAssets classes;
		classes.Set(AssetKind::Shares, &GetShareAssets());
		return classes;
	}();
	return assets;
}

/**
 * Check whether a company may deal in debt instruments at all.
 * @param company The company.
 * @return DebtRefusal::None, or why not.
 */
DebtRefusal CheckDebtActor(CompanyID company)
{
	if (!IsBankingEnabled()) return DebtRefusal::BankingDisabled;
	if (!Company::IsValidID(company) || !_credit_market.HasCompany(company)) return DebtRefusal::InvalidCompany;
	return DebtRefusal::None;
}

/* Diagnostics. */

/**
 * Get the name of an event of the debt instruments, for the log.
 * @param kind The event.
 * @return Its name.
 */
std::string_view GetDebtEventName(DebtEventKind kind)
{
	static constexpr std::array<std::string_view, to_underlying(DebtEventKind::End)> NAMES{
		"issues bond", "pays coupon of bond", "repays bond at maturity", "redeems bond", "misses a payment of", "pays overdue amounts of",
		"offers a loan as offer", "asks for a loan as request", "accepts offer", "borrows loan", "declines offer", "withdraws offer", "offer lapsed:", "offer void:",
		"pays interest of loan", "repays loan", "repays in full loan", "debt written off:", "loan forgiven:",
		"pledges as lien", "lien released:", "collateral seized under lien", "lender keeps collateral of loan", "auction opened:", "bids in auction", "withdraws its bid in auction",
		"auction won:", "auction sold to the public:", "auction cancelled:", "lien lapsed:", "proceeds paid from",
		"restructured loan made", "pays restructured loan", "repays early restructured loan", "claim settled by the court:", "loan sold to the public:", "dividend on seized shares paid to creditor under lien",
	};
	return to_underlying(kind) < NAMES.size() ? NAMES[to_underlying(kind)] : "invalid";
}

/**
 * Describe an asset in a few words, for the log.
 * @param asset The asset.
 * @return E.g. "1500 shares of company 2"; empty for none.
 */
static std::string DescribeAsset(const AssetRef &asset)
{
	if (asset.kind != AssetKind::Shares) return {};
	return fmt::format(", {} shares of company {}", asset.quantity, asset.issuer);
}

/**
 * Log an event of the debt instruments at debug level 1.
 * @param event The event.
 */
static void LogDebtEvent(const DebtEvent &event)
{
	const std::string other = event.other == CompanyID::Invalid() ? std::string{} : fmt::format(", company {}", event.other);
	const std::string bank = event.lender == Lender::End ? std::string{} : fmt::format(", {}", GetLenderName(event.lender));
	Debug(corporate, 1, "Debt: company {} {} #{}{}{}: {}{}; total debt {}, arrears {}", event.company, GetDebtEventName(event.kind), event.id, other, bank,
			FormatLogMoney(event.amount), DescribeAsset(event.asset), FormatLogMoney(GetCompanyTotalDebt(event.company)), FormatLogMoney(GetCompanyArrears(event.company)));
}

/**
 * Report a broken invariant of the debt market; only a bug or a damaged savegame causes one.
 * @param when What just happened, for the message.
 */
static void CheckDebtConsistency(std::string_view when)
{
	const std::optional<std::string> problem = _debt_market.FindInconsistency();
	if (problem.has_value()) Debug(corporate, 0, "Debt: inconsistent debt market {}: {}", when, *problem);
}

/**
 * Describe the whole state of the debt instruments, one line per bond, loan, offer, lien and auction,
 * for the comparisons of the determinism and multiplayer checks and the round trip of a savegame.
 * @param lines The lines to append to.
 */
static void DumpDebtMarket(std::vector<std::string> &lines)
{
	const DebtMarket &m = _debt_market;
	lines.push_back(fmt::format("Debt loaded: next bond {} loan {} offer {} lien {} auction {} restructured {}", m.bonds.next_id, m.loans.next_id, m.offers.next_id, m.liens.next_id, m.auctions.next_id, m.restructured.next_id));
	for (const Bond &b : m.bonds.bonds) {
		lines.push_back(fmt::format("Debt loaded: bond {} issuer {} face {} coupon {} term {} dates {}/{}/{}/{}/{} overdue {}/{}", b.id, b.issuer, b.face, b.coupon.base(), b.term_years,
				b.issued, b.accrual_start, b.period_start, b.next_coupon, b.maturity, b.coupons_overdue, b.principal_overdue));
	}
	for (const CompanyLoan &l : m.loans.loans) {
		lines.push_back(fmt::format("Debt loaded: loan {} lender {} borrower {} principal {} arrears {} rate {} dates {}/{} accrual {} months {} keep {}", l.id, l.lender, l.borrower,
				l.principal, l.arrears, l.rate.base(), l.start, l.maturity, l.balance_days, l.arrears_months, l.keep_collateral));
	}
	for (const Offer<LoanProposal> &o : m.offers.offers) {
		const CompanyLoanTerms &t = o.payload.terms;
		lines.push_back(fmt::format("Debt loaded: offer {} from {} to {} dates {}/{} by lender {} terms {} {} {} security {}:{}:{} keep {} grade {}", o.id, o.from, o.to, o.made, o.expires,
				o.payload.by_lender, t.principal, t.rate.base(), t.term_months, to_underlying(t.security.kind), t.security.issuer, t.security.quantity, t.keep_collateral, to_underlying(o.payload.borrower_grade)));
	}
	for (const Lien &l : m.liens.liens) {
		lines.push_back(fmt::format("Debt loaded: lien {} owner {} creditor {}:{}:{} debt {}:{}:{}:{} asset {}:{}:{} state {} since {} auction {}", l.id, l.owner,
				to_underlying(l.creditor.kind), to_underlying(l.creditor.lender), l.creditor.company, to_underlying(l.debt.kind), l.debt.debtor, to_underlying(l.debt.lender), l.debt.id,
				to_underlying(l.asset.kind), l.asset.issuer, l.asset.quantity, to_underlying(l.state), l.since, l.auction));
	}
	for (const Auction &a : m.auctions.auctions) {
		std::string claims;
		for (const AuctionClaim &c : a.claims) claims += fmt::format(" {}:{}:{}:{}/{}:{}:{}", to_underlying(c.debt.kind), c.debt.debtor, to_underlying(c.debt.lender), c.debt.id, to_underlying(c.creditor.kind), to_underlying(c.creditor.lender), c.creditor.company);
		std::string bids;
		for (const AuctionBid &b : a.bids) bids += fmt::format(" {}:{}:{}", b.bidder, b.amount, b.placed);
		lines.push_back(fmt::format("Debt loaded: auction {} reason {} asset {}:{}:{} seller {} lien {} reserve {} dates {}/{} claims[{} ] bids[{} ]", a.id, to_underlying(a.reason),
				to_underlying(a.asset.kind), a.asset.issuer, a.asset.quantity, a.seller, a.lien, a.reserve, a.opened, a.closes, claims, bids));
	}
	for (const AuctionResult &r : m.auctions.results) {
		std::string bids;
		for (const AuctionBid &b : r.bids) bids += fmt::format(" {}:{}:{}", b.bidder, b.amount, b.placed);
		lines.push_back(fmt::format("Debt loaded: auction result {} reason {} asset {}:{}:{} seller {} reserve {} closed {} winner {} price {} cancelled {} bids[{} ]", r.id, to_underlying(r.reason),
				to_underlying(r.asset.kind), r.asset.issuer, r.asset.quantity, r.seller, r.reserve, r.closed, r.winner, r.price, r.cancelled, bids));
	}
	for (const RestructuredLoan &l : m.restructured.loans) {
		std::string shares;
		for (const RestructuredShare &s : l.shares) shares += fmt::format(" {}:{}:{}/{}:{}:{}", to_underlying(s.creditor.kind), to_underlying(s.creditor.lender), s.creditor.company, to_underlying(s.seniority), s.principal, s.arrears);
		lines.push_back(fmt::format("Debt loaded: restructured loan {} debtor {} dates {}/{}/{} rate {} months {} shares[{} ]", l.id, l.debtor, l.start, l.first_payment, l.maturity, l.rate.base(), l.arrears_months, shares));
	}
}

/** Yearly: one line per company with debt instruments, by instrument. */
static void LogDebtYear()
{
	for (const Company *c : Company::Iterate()) {
		const CompanyID id = c->index;
		size_t bonds = 0;
		Money face = 0;
		TimerGameEconomy::Date next_maturity{};
		for (const Bond &bond : _debt_market.bonds.bonds) {
			if (bond.issuer != id) continue;
			bonds++;
			face += bond.face;
			if (next_maturity == TimerGameEconomy::Date{} || bond.maturity < next_maturity) next_maturity = bond.maturity;
		}
		size_t borrowed = 0;
		size_t lent = 0;
		Money owed = 0;
		Money lent_face = 0;
		for (const CompanyLoan &loan : _debt_market.loans.loans) {
			if (loan.borrower == id) {
				borrowed++;
				owed += loan.principal;
			}
			if (loan.lender == id) {
				lent++;
				lent_face += loan.principal;
			}
		}
		const size_t liens = _debt_market.liens.CountOf(id);
		const size_t offers = _debt_market.offers.CountMadeBy(id);
		if (bonds + borrowed + lent + liens + offers == 0) continue;
		const TimerGameEconomy::YearMonthDay maturity = TimerGameEconomy::ConvertDateToYMD(next_maturity);
		Debug(corporate, 1, "Debt {}: company {}: bonds {} face {}{}; owes companies {} on {} loans; lent {} on {} loans, worth {}; {} liens; {} open offers; arrears {}",
				TimerGameEconomy::year, id, bonds, FormatLogMoney(face), bonds > 0 ? fmt::format(" (next maturity {}-{:02})", maturity.year, maturity.month + 1) : std::string{},
				FormatLogMoney(owed), borrowed, FormatLogMoney(lent_face), lent, FormatLogMoney(GetCompanyLoanReceivablesValue(id)), liens, offers, FormatLogMoney(GetCompanyInstrumentArrears(id)));
	}
}

/* Settlements. */

/**
 * Apply a settlement of the debt market: the banks' part through the banks' shell, every company's
 * cash flow through the ledger, then log the events, move every asset through the system that owns
 * it (which logs and announces the stake changes), and announce the events.
 * @param settlement The settlement.
 */
void ApplyDebtSettlement(const DebtSettlement &settlement)
{
	ApplyBankSettlement(settlement.bank);
	for (const DebtCashFlow &flow : settlement.flows) {
		if (flow.party != DebtParty::Company) continue;
		BookCorporateCashFlow(flow.company, flow.category, flow.amount);
		/* Underwriting fees and redemption premiums are capital flows but real losses: not distributable. */
		if (flow.category == LedgerCategory::BondFees) ChargeStockRetainedEarnings(flow.company, -flow.amount);
	}
	for (const DebtEvent &event : settlement.events) LogDebtEvent(event);
	for (const AssetTransfer &transfer : settlement.transfers) {
		if (transfer.asset.kind == AssetKind::Shares) TransferStockShares(transfer.asset.issuer, transfer.from, transfer.to, ShareCount{transfer.asset.quantity});
	}
	for (const DebtEvent &event : settlement.events) AnnounceDebtEvent(event);
	if (!settlement.events.empty()) CheckDebtConsistency("after an operation");
	if (!settlement.flows.empty() || !settlement.events.empty() || !settlement.transfers.empty()) InvalidateCreditWindows(CI_CHANGED);
}

/**
 * Execute an action on bonds; the command has checked it.
 * @param company The issuer.
 * @param action Issue or redeem.
 * @param subject The term in years (issue) or the bond (redemption).
 * @param amount The face value (issue).
 */
void ExecuteBondAction(CompanyID company, BondAction action, uint32_t subject, Money amount)
{
	const GameDebtEnvironment env(StockQueryBasis::Now);
	const CreditContext context = GetCreditContext();
	if (action == BondAction::Issue) {
		ApplyDebtSettlement(_debt_market.IssueBond(company, static_cast<uint8_t>(subject), amount, _credit_market, env, context));
	} else {
		ApplyDebtSettlement(_debt_market.RedeemBond(company, subject, _credit_market, env, context));
	}
}

/**
 * Execute an action on a loan between companies; the command has checked it.
 * @param company The acting company.
 * @param action The action.
 * @param counterparty The other company (offer, request).
 * @param subject The offer (accept, decline, withdraw) or the loan (repay).
 * @param terms The terms (offer, request, accept); the amount repaid in CompanyLoanTerms::principal (repay).
 */
void ExecuteCompanyLoanAction(CompanyID company, CompanyLoanAction action, CompanyID counterparty, uint32_t subject, const CompanyLoanTerms &terms)
{
	const GameDebtEnvironment env(StockQueryBasis::Now);
	const CreditContext context = GetCreditContext();
	switch (action) {
		case CompanyLoanAction::Offer:
		case CompanyLoanAction::Request:
			ApplyDebtSettlement(_debt_market.ProposeLoan(company, counterparty, action == CompanyLoanAction::Offer, terms, _credit_market, env, context));
			break;
		case CompanyLoanAction::Accept:
			ApplyDebtSettlement(_debt_market.AcceptLoan(company, subject, terms, _credit_market, env, context));
			break;
		case CompanyLoanAction::Decline:
		case CompanyLoanAction::Withdraw:
			ApplyDebtSettlement(_debt_market.AnswerLoan(company, subject, action, context));
			break;
		case CompanyLoanAction::Repay:
			ApplyDebtSettlement(_debt_market.RepayLoan(company, subject, terms.principal, _credit_market, env, context));
			break;
		default: break;
	}
}

/**
 * Execute an action on collateral or in an auction; the command has checked it.
 * @param company The acting company.
 * @param action The action.
 * @param subject The lien (release) or the auction (bid, withdraw).
 * @param lender The bank (pledge).
 * @param asset The shares (pledge).
 * @param amount The bid.
 */
void ExecuteCollateralAction(CompanyID company, CollateralAction action, uint32_t subject, Lender lender, const AssetRef &asset, Money amount)
{
	const GameDebtEnvironment env(StockQueryBasis::Now);
	const CreditContext context = GetCreditContext();
	switch (action) {
		case CollateralAction::Pledge: ApplyDebtSettlement(_debt_market.Pledge(company, lender, asset, _credit_market, env, context)); break;
		case CollateralAction::Release: ApplyDebtSettlement(_debt_market.Release(company, subject, _credit_market, env, context)); break;
		case CollateralAction::Bid: ApplyDebtSettlement(_debt_market.Bid(company, subject, amount, _credit_market, env, context)); break;
		case CollateralAction::WithdrawBid: ApplyDebtSettlement(_debt_market.WithdrawBid(company, subject, context)); break;
		default: break;
	}
}

/**
 * Get what a merger does with the target's shares the acquirer pledged (DebtMarket::GetMergerPledgeTerms()):
 * the liens that end and what each bank is repaid so that the merged company's limit covers the rest.
 * @param acquirer The acquirer.
 * @param target The target.
 * @param basis Whether to walk the vehicles now (the merger's command) or take their value at the last valuation (windows).
 * @return The terms; empty when the acquirer pledged none of the target's shares or banking is off.
 */
MergerPledgeTerms GetMergerPledgeTerms(CompanyID acquirer, CompanyID target, StockQueryBasis basis)
{
	if (CheckDebtActor(acquirer) != DebtRefusal::None || !Company::IsValidID(target) || !_credit_market.HasCompany(target)) return {};
	if (GetPledgedShares(acquirer, target) <= 0) return {};
	const CompanyAccounts acquirer_accounts = GatherBaseCompanyAccounts(acquirer, basis);
	const CompanyAccounts target_accounts = GatherBaseCompanyAccounts(target, basis);
	/* Each company's shares held by the other cease to exist with the merger. */
	const Money cancelled = GetSharesValue(GetStockShareholders(target).companies[acquirer.base()], GetStockQuote(target).fair_value, Rounding::Down) +
			GetSharesValue(GetStockShareholders(acquirer).companies[target.base()], GetStockQuote(acquirer).fair_value, Rounding::Down);
	return _debt_market.GetMergerPledgeTerms(acquirer, target, CombineMergerAccounts(acquirer_accounts, target_accounts, 0, cancelled), _credit_market, GetPledgeAssets(), GetCreditContext());
}

/**
 * End the liens on a target's shares the acquirer pledged, before the merger cancels the shares, and
 * repay the banks what the merged company's limits do not cover; the merger's quote included it.
 * @param acquirer The acquirer.
 * @param target The target.
 */
void SettleMergerPledges(CompanyID acquirer, CompanyID target)
{
	const MergerPledgeTerms terms = GetMergerPledgeTerms(acquirer, target, StockQueryBasis::Now);
	if (terms.liens.empty()) return;
	Debug(corporate, 1, "Debt: company {} merges company {}: {} pledged shares of it cease to exist, banks repaid {}", acquirer, target, terms.shares.base(), FormatLogMoney(terms.total));
	ApplyDebtSettlement(_debt_market.ReleaseMergerPledges(acquirer, target, terms, _credit_market));
}

/* Lifecycle. */

/** Drop every instrument before a new game or a savegame load. */
static void ResetDebtMarket()
{
	_debt_market.Clear();
}

/**
 * A company is being bought through upstream's acquisition. The stock exchange's merger moved its
 * instruments to the acquirer already (TransferDebtInstruments()); in a bankruptcy sale its debts are
 * written off (after its secured lenders took their collateral) and the buyer takes over the loans it
 * made, as it takes over its shareholdings.
 * @param absorbed The company bought.
 * @param acquirer The buyer.
 */
static void SettleDebtAcquisition(CompanyID absorbed, CompanyID acquirer)
{
	ApplyDebtSettlement(_debt_market.RemoveCompany(absorbed, acquirer, _credit_market, GetPledgeAssets()));
}

/**
 * A company is being deleted: its debts are written off (after its secured lenders took their
 * collateral) and the loans it made are forgiven.
 * @param company The company.
 */
static void RemoveDebtCompany(CompanyID company)
{
	ApplyDebtSettlement(_debt_market.RemoveCompany(company, CompanyID::Invalid(), _credit_market, GetPledgeAssets()));
}

/**
 * Check the loaded instruments: a savegame without them (stock, or older than #CSV_DEBT_INSTRUMENTS)
 * has none, which is the right state; a complete savegame loads unchanged. Instruments of companies
 * that do not exist (a damaged savegame) are reported.
 */
static void AfterLoadDebtMarket()
{
	/* A damaged savegame may name companies that do not exist: their instruments end as a removal ends them. */
	for (CompanyID company = CompanyID::Begin(); company < MAX_COMPANIES; ++company) {
		if (Company::IsValidID(company)) continue;
		const DebtSettlement settlement = _debt_market.RemoveCompany(company, CompanyID::Invalid(), _credit_market, GetPledgeAssets());
		if (!settlement.events.empty() || !settlement.transfers.empty()) Debug(corporate, 0, "Debt: dropped the instruments of company {}, which does not exist", company);
	}
	CheckDebtConsistency("after load");

	if (_debug_corporate_level < 2) return;
	std::vector<std::string> lines;
	DumpDebtMarket(lines);
	for (const std::string &line : lines) Debug(corporate, 2, "{}", line);
}

/* Periodic work. */

/** Daily: loans between companies accrue interest; offers nobody answered in time lapse. */
static void DebtEconomyDay()
{
	if (!IsBankingEnabled()) return;
	_debt_market.AccrueDay(_credit_market);
	ApplyDebtSettlement(_debt_market.LapseOffers(GetCreditContext()));
	RemindLoanOffersLapsing();
}

/**
 * Monthly, after the climate has moved: every company's debt service in company order (the banks,
 * the bondholders, the lending companies, then the record of arrears, the rates and the line
 * reviews), then the seizure of defaulted collateral, then the auctions that close today.
 */
static void DebtEconomyMonth()
{
	if (!IsBankingEnabled()) return;
	const bool new_quarter = TimerGameEconomy::month % DEBT_MONTHS_PER_QUARTER == 0;
	const uint days = TimerGameEconomy::days_since_last_month;
	const CreditContext context = GetCreditContext();
	const CompanyFundamentalsTable fundamentals = GatherAllCompanyFundamentals();
	/* Before a default, the assets that can pay are used: free shareholdings are sold (insolvency_func.h). */
	for (const Company *c : Company::Iterate()) SellHoldingsBeforeDefault(c->index);
	for (const Company *c : Company::Iterate()) {
		if (!_credit_market.HasCompany(c->index)) continue;
		ApplyDebtSettlement(_debt_market.RunMonth(c->index, GatherCompanyAccounts(c->index, fundamentals[c->index]), _credit_market, GetPledgeAssets(), context, days, new_quarter));
	}

	const GameDebtEnvironment env(StockQueryBasis::Now);
	ApplyDebtSettlement(_debt_market.SeizeDefaulted(_credit_market, env, context));
	for (uint32_t id : _debt_market.auctions.GetDue(context.today)) ApplyDebtSettlement(_debt_market.CloseAuction(id, _credit_market, env, context));
	CheckDebtConsistency("after the month");
	/* Display only: the local company is told of bonds it cannot repay from its cash in time. */
	AdviseDebtMaturities(_local_company);
}

/** Yearly: log every company's debt instruments. */
static void DebtEconomyYear()
{
	if (IsBankingEnabled()) LogDebtYear();
}

extern const CorporateSubsystem _debt_subsystem{
	.name = "debt",
	.reset = ResetDebtMarket,
	.company_merged = SettleDebtAcquisition,
	.company_removed = RemoveDebtCompany,
	.after_load = AfterLoadDebtMarket,
	.economy_day = DebtEconomyDay,
	.economy_month = DebtEconomyMonth,
	.economy_year = DebtEconomyYear,
	.dump = DumpDebtMarket,
};
