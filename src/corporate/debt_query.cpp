/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file debt_query.cpp Queries of the debt instruments for the GUI, the finance director and other systems (see debt_func.h). */

#include "../stdafx.h"
#include "restructured_loan_calc.h"
#include "debt_base.h"

#include "../company_base.h"
#include "../settings_type.h"
#include "../strings_func.h"
#include "../timer/timer_game_economy.h"

#include "../table/strings.h"

#include "../safeguards.h"

/**
 * Check whether loans between companies may be offered, asked for and accepted: banking is on and the
 * game's setting allows them. Loans already made run to maturity either way.
 * @return True while companies may lend to each other.
 */
bool AreCompanyLoansEnabled()
{
	return IsBankingEnabled() && _settings_game.corporate.company_loans;
}

/* For the other systems. */

/**
 * Get how many shares of an issuer a company has pledged (seized ones included): none of them may be
 * sold, pledged again or cancelled by a merger.
 * @param holder The holding company.
 * @param issuer The issuer.
 * @return The shares pledged.
 */
int64_t GetPledgedShares(CompanyID holder, CompanyID issuer)
{
	if (!IsBankingEnabled()) return 0;
	return _debt_market.liens.GetPledged(holder, {AssetKind::Shares, issuer, 0});
}

/**
 * Get what a company's loans to other companies are worth to it: an asset of its balance sheet, its
 * book value and upstream's company value.
 * @param company The lender.
 * @return The value; zero without banking.
 */
Money GetCompanyLoanReceivablesValue(CompanyID company)
{
	if (!IsBankingEnabled()) return 0;
	return _debt_market.GetReceivablesValue(company, _credit_market, GetPledgeAssets());
}

/**
 * Get what a company owes its bondholders and other companies.
 * @param company The company.
 * @return The debt; zero without banking.
 */
Money GetCompanyInstrumentDebt(CompanyID company)
{
	if (!IsBankingEnabled()) return 0;
	return _debt_market.GetDebt(company);
}

/**
 * Get what a company owes its bondholders and other companies that is overdue.
 * @param company The company.
 * @return The arrears; zero without banking.
 */
Money GetCompanyInstrumentArrears(CompanyID company)
{
	if (!IsBankingEnabled()) return 0;
	return _debt_market.GetArrears(company);
}

/**
 * Add the debt market's part to a company's figures (the banks' shell gathers the rest).
 * @param company The company.
 * @param accounts Its figures.
 */
void AddDebtInstrumentsToAccounts(CompanyID company, CompanyAccounts &accounts)
{
	if (!IsBankingEnabled()) return;
	_debt_market.FillAccounts(company, accounts, _credit_market, GetPledgeAssets());
}

/**
 * Move a company's instruments to the company that absorbs it in a stock exchange merger.
 * @param from The absorbed company.
 * @param to The acquirer.
 */
void TransferDebtInstruments(CompanyID from, CompanyID to)
{
	ApplyDebtSettlement(_debt_market.TransferCompany(from, to));
}

/**
 * Settle the pledges of shares bought out in a stock exchange merger: their proceeds pay the debts
 * they secured. Called by the stock exchange after it paid the holders.
 * @param issuer The company merged.
 * @param price What every share was paid.
 */
void SettleBoughtOutPledges(CompanyID issuer, SharePrice price)
{
	if (!IsBankingEnabled()) return;
	const GameDebtEnvironment env(StockQueryBasis::Now);
	ApplyDebtSettlement(_debt_market.SettleBoughtOutShares(issuer, price, _credit_market, env, GetCreditContext()));
}

/**
 * Pay the dividend on seized shares of a company to the creditors that seized them (their auctions
 * still run, but what the shares earn belongs to the debts they secure).
 * @param issuer The company whose dividend was paid.
 * @param dividend The dividend per share.
 */
void PayDividendsOnSeizedShares(CompanyID issuer, SharePrice dividend)
{
	if (!IsBankingEnabled()) return;
	ApplyDebtSettlement(_debt_market.ApplySeizedDividends(issuer, dividend, _credit_market));
}

/* Bonds. */

/**
 * Get the terms a company would get for a bond of every term today: the coupon and its build-up, the
 * largest and smallest issue, the fee, the first coupon and the maturity, and why it could not issue.
 * @param company The company.
 * @param basis Whether to walk the vehicles now or take their value at the last valuation.
 * @return One offer per term, in #BOND_TERMS_YEARS order.
 */
std::array<BondTermOffer, BOND_TERM_COUNT> GetBondTermsOnOffer(CompanyID company, StockQueryBasis basis)
{
	std::array<BondTermOffer, BOND_TERM_COUNT> offers{};
	const DebtRefusal actor = CheckDebtActor(company);
	const GameDebtEnvironment env(basis);
	const CreditContext context = GetCreditContext();
	for (size_t i = 0; i < BOND_TERM_COUNT; i++) {
		BondTermOffer &offer = offers[i];
		offer.term_years = BOND_TERMS_YEARS[i];
		offer.min_face = BOND_MIN_FACE;
		offer.fee = BOND_UNDERWRITING_FEE;
		if (actor != DebtRefusal::None) {
			offer.refusal = actor;
			continue;
		}
		const BondQuote quote = _debt_market.QuoteBondIssue(company, offer.term_years, BOND_MIN_FACE, _credit_market, env, context);
		offer.refusal = quote.refusal;
		offer.coupon = quote.IsAllowed() || quote.refusal == DebtRefusal::AboveLeverageCap ? quote.coupon : GetBondCoupon(context.base_rate, GetCompanyCreditGrade(company), offer.term_years);
		offer.max_face = quote.max_face;
		offer.first_coupon = quote.first_coupon;
		offer.maturity = quote.maturity;
	}
	return offers;
}

/**
 * Get a company's bonds with their next coupon and what redeeming each would cost now.
 * @param company The issuer.
 * @return The bonds, in the order of their numbers.
 */
std::vector<BondInfo> GetCompanyBonds(CompanyID company)
{
	std::vector<BondInfo> list;
	if (CheckDebtActor(company) != DebtRefusal::None) return list;
	const GameDebtEnvironment env(StockQueryBasis::LastValuation);
	const CreditContext context = GetCreditContext();
	for (const Bond &bond : _debt_market.bonds.bonds) {
		if (bond.issuer != company) continue;
		BondInfo info;
		info.bond = bond;
		if (!bond.HasMatured()) {
			info.next_coupon_amount = GetBondAccruedCoupon(bond.face, bond.coupon, (bond.next_coupon - bond.accrual_start).base(), (bond.next_coupon - bond.period_start).base());
			if (bond.next_coupon >= bond.maturity) info.next_coupon_amount += bond.face;
		}
		info.redemption = _debt_market.QuoteBondRedemption(company, bond.id, env, context);
		list.push_back(info);
	}
	return list;
}

/**
 * Check and price an action on bonds exactly as #CMD_BOND would.
 * @param company The issuer.
 * @param action Issue or redeem.
 * @param subject The term in years (issue) or the bond (redemption).
 * @param amount The face value (issue).
 * @param basis Whether to walk the vehicles now (commands) or take their value at the last valuation (windows).
 * @return The quote.
 */
BondQuote QuoteBondAction(CompanyID company, BondAction action, uint32_t subject, Money amount, StockQueryBasis basis)
{
	const DebtRefusal actor = CheckDebtActor(company);
	if (actor != DebtRefusal::None) return BondQuote::Refused(actor);
	const GameDebtEnvironment env(basis);
	const CreditContext context = GetCreditContext();
	switch (action) {
		case BondAction::Issue:
			if (subject > UINT8_MAX) return BondQuote::Refused(DebtRefusal::InvalidTerm);
			return _debt_market.QuoteBondIssue(company, static_cast<uint8_t>(subject), amount, _credit_market, env, context);
		case BondAction::Redeem: return _debt_market.QuoteBondRedemption(company, subject, env, context);
		default: return BondQuote::Refused(DebtRefusal::InvalidAction);
	}
}

/**
 * Preview an action on bonds: its quote and what it leaves behind, from an execution on copies of the
 * debt market and the banks.
 * @param company The issuer.
 * @param action Issue or redeem.
 * @param subject The term in years (issue) or the bond (redemption).
 * @param amount The face value (issue).
 * @param basis Whether to walk the vehicles now or take their value at the last valuation.
 * @return The preview; only the quote for a refused action.
 */
BondPreview PreviewBondAction(CompanyID company, BondAction action, uint32_t subject, Money amount, StockQueryBasis basis)
{
	BondPreview preview;
	preview.quote = QuoteBondAction(company, action, subject, amount, basis);
	if (!preview.quote.IsAllowed()) return preview;

	DebtMarket debt = _debt_market;
	CreditMarket banks = _credit_market;
	const GameDebtEnvironment env(basis, debt, banks);
	const CreditContext context = GetCreditContext();
	const DebtSettlement settlement = action == BondAction::Issue ?
			debt.IssueBond(company, static_cast<uint8_t>(subject), amount, banks, env, context) :
			debt.RedeemBond(company, subject, banks, env, context);
	CompanyAccounts after = env.GetAccounts(company);
	ApplyCashToCompanyAccounts(after, preview.quote.cash);
	const CompanyBalanceSheet sheet = banks.GetBalanceSheet(company, after);
	preview.total_debt_after = GetTotalDebt(sheet);
	preview.annual_interest_after = GetAnnualInterestCost(sheet);
	preview.grade_after = banks.Get(company).record.grade;
	preview.score_after = banks.Get(company).record.score;
	for (const CreditEvent &event : settlement.bank.events) {
		if (event.kind == CreditEventKind::Call) preview.loan_called = true;
	}
	return preview;
}

/* Loans between companies. */

/**
 * Check an action on a loan between companies at the level of the switches and the parties.
 * @param company The acting company.
 * @param action The action.
 * @return DebtRefusal::None, or why it is refused before its terms are checked.
 */
static DebtRefusal CheckCompanyLoanActor(CompanyID company, CompanyLoanAction action)
{
	const DebtRefusal actor = CheckDebtActor(company);
	if (actor != DebtRefusal::None) return actor;
	const bool makes_a_loan = action == CompanyLoanAction::Offer || action == CompanyLoanAction::Request || action == CompanyLoanAction::Accept;
	if (makes_a_loan && !_settings_game.corporate.company_loans) return DebtRefusal::CompanyLoansDisabled;
	if (to_underlying(action) >= to_underlying(CompanyLoanAction::End)) return DebtRefusal::InvalidAction;
	return DebtRefusal::None;
}

/**
 * Get the offers and requests a company made and received, with whether it could accept each one
 * addressed to it now.
 * @param company The company.
 * @return The offers, in the order of their numbers.
 */
std::vector<LoanOfferInfo> GetLoanOffers(CompanyID company)
{
	std::vector<LoanOfferInfo> list;
	if (CheckDebtActor(company) != DebtRefusal::None) return list;
	const GameDebtEnvironment env(StockQueryBasis::LastValuation);
	const CreditContext context = GetCreditContext();
	for (const Offer<LoanProposal> &offer : _debt_market.offers.offers) {
		if (offer.from != company && offer.to != company) continue;
		LoanOfferInfo info;
		info.id = offer.id;
		info.from = offer.from;
		info.to = offer.to;
		info.proposal = offer.payload;
		info.made = offer.made;
		info.expires = offer.expires;
		info.accept_refusal = offer.to == company ? CheckCompanyLoanActor(company, CompanyLoanAction::Accept) : DebtRefusal::NotAddressee;
		if (info.accept_refusal == DebtRefusal::None) info.accept_refusal = _debt_market.QuoteLoanAcceptance(company, offer.id, offer.payload.terms, _credit_market, env, context).refusal;
		list.push_back(info);
	}
	return list;
}

/**
 * Get the loans a company made and took, with their interest, their value to the lender and their security.
 * @param company The company.
 * @return The loans, in the order of their numbers.
 */
std::vector<CompanyLoanInfo> GetCompanyLoans(CompanyID company)
{
	std::vector<CompanyLoanInfo> list;
	if (CheckDebtActor(company) != DebtRefusal::None) return list;
	for (const CompanyLoan &loan : _debt_market.loans.loans) {
		if (loan.lender != company && loan.borrower != company) continue;
		const DebtRef debt{DebtKind::CompanyLoan, loan.borrower, Lender::End, loan.id};
		CompanyLoanInfo info;
		info.loan = loan;
		info.monthly_interest = GetMonthlyInterest(loan.principal, loan.rate);
		info.value_to_lender = _debt_market.GetLoanValue(loan, _credit_market, GetPledgeAssets());
		info.liens = _debt_market.liens.OnDebt(debt);
		info.collateral_value = _debt_market.GetCollateralValue(debt, GetPledgeAssets());
		info.in_default = loan.arrears > 0 && loan.arrears_months >= COMPANY_LOAN_SEIZURE_MONTHS;
		list.push_back(info);
	}
	return list;
}

/**
 * Check and price an action on a loan between companies exactly as #CMD_COMPANY_LOAN would.
 * @param company The acting company.
 * @param action The action.
 * @param counterparty The other company (offer, request).
 * @param subject The offer (accept, decline, withdraw) or the loan (repay).
 * @param terms The terms (offer, request), as seen (accept); the amount in CompanyLoanTerms::principal (repay).
 * @param basis Whether to walk the vehicles now (commands) or take their value at the last valuation (windows).
 * @return The quote.
 */
CompanyLoanQuote QuoteCompanyLoanAction(CompanyID company, CompanyLoanAction action, CompanyID counterparty, uint32_t subject, const CompanyLoanTerms &terms, StockQueryBasis basis)
{
	const DebtRefusal actor = CheckCompanyLoanActor(company, action);
	if (actor != DebtRefusal::None) return CompanyLoanQuote::Refused(actor);
	const GameDebtEnvironment env(basis);
	const CreditContext context = GetCreditContext();
	switch (action) {
		case CompanyLoanAction::Offer:
		case CompanyLoanAction::Request:
			return _debt_market.QuoteLoanProposal(company, counterparty, action == CompanyLoanAction::Offer, terms, _credit_market, env, context);
		case CompanyLoanAction::Accept: return _debt_market.QuoteLoanAcceptance(company, subject, terms, _credit_market, env, context);
		case CompanyLoanAction::Decline:
		case CompanyLoanAction::Withdraw: return CompanyLoanQuote::Refused(_debt_market.QuoteLoanAnswer(company, subject, action, context));
		case CompanyLoanAction::Repay: return _debt_market.QuoteLoanRepayment(company, subject, terms.principal, env, context);
		default: return CompanyLoanQuote::Refused(DebtRefusal::InvalidAction);
	}
}

/**
 * Preview an action on a loan between companies: its quote and what it leaves behind for the
 * borrower and the lender, from an execution on copies of the debt market and the banks.
 * @param company The acting company.
 * @param action The action.
 * @param counterparty The other company (offer, request).
 * @param subject The offer or the loan.
 * @param terms The terms, or the amount repaid.
 * @param basis Whether to walk the vehicles now or take their value at the last valuation.
 * @return The preview; only the quote for a refused action.
 */
CompanyLoanPreview PreviewCompanyLoanAction(CompanyID company, CompanyLoanAction action, CompanyID counterparty, uint32_t subject, const CompanyLoanTerms &terms, StockQueryBasis basis)
{
	CompanyLoanPreview preview;
	preview.quote = QuoteCompanyLoanAction(company, action, counterparty, subject, terms, basis);
	if (!preview.quote.IsAllowed()) return preview;

	DebtMarket debt = _debt_market;
	CreditMarket banks = _credit_market;
	const GameDebtEnvironment env(basis, debt, banks);
	const CreditContext context = GetCreditContext();
	DebtSettlement settlement;
	switch (action) {
		case CompanyLoanAction::Accept: settlement = debt.AcceptLoan(company, subject, terms, banks, env, context); break;
		case CompanyLoanAction::Repay: settlement = debt.RepayLoan(company, subject, terms.principal, banks, env, context); break;
		default: break;
	}
	const CompanyID borrower = preview.quote.borrower != CompanyID::Invalid() ? preview.quote.borrower : company;
	const CompanyID lender = preview.quote.lender;
	if (env.IsCompany(borrower)) {
		CompanyAccounts after = env.GetAccounts(borrower);
		for (const DebtCashFlow &flow : settlement.flows) {
			if (flow.party == DebtParty::Company && flow.company == borrower) ApplyCashToCompanyAccounts(after, flow.amount);
		}
		preview.borrower_debt_after = GetTotalDebt(banks.GetBalanceSheet(borrower, after));
		preview.borrower_grade_after = banks.Get(borrower).record.grade;
		preview.borrower_score_after = banks.Get(borrower).record.score;
	}
	if (env.IsCompany(lender)) preview.lender_receivables_after = debt.GetReceivablesValue(lender, banks, GetPledgeAssets());
	for (const CreditEvent &event : settlement.bank.events) {
		if (event.kind == CreditEventKind::Call) preview.loan_called = true;
	}
	return preview;
}

/* Liens. */

/**
 * Describe a lien for its owner's and its creditor's windows.
 * @param lien The lien.
 * @param env The game.
 * @param context The climate.
 * @return The description.
 */
static LienInfo DescribeLien(const Lien &lien, const GameDebtEnvironment &env, const CreditContext &context)
{
	LienInfo info;
	info.lien = lien;
	info.value = GetPledgeAssets().GetValue(lien.asset);
	if (lien.creditor.kind == CreditorKind::Bank && IsValidLender(lien.creditor.lender)) info.lending_value = GetCollateralLendingValue(GetLenderProfile(lien.creditor.lender), info.value);
	info.owed = _debt_market.GetOwed(lien.debt, _credit_market);
	info.release_refusal = _debt_market.QuoteRelease(lien.owner, lien.id, _credit_market, env, context).refusal;
	return info;
}

/**
 * Get the liens a company is party to: as the pledgor and as the creditor.
 * @param company The company.
 * @return The liens, in the order of their numbers.
 */
std::vector<LienInfo> GetCompanyLiens(CompanyID company)
{
	std::vector<LienInfo> list;
	if (CheckDebtActor(company) != DebtRefusal::None) return list;
	const GameDebtEnvironment env(StockQueryBasis::LastValuation);
	const CreditContext context = GetCreditContext();
	for (const Lien &lien : _debt_market.liens.liens) {
		const bool creditor = lien.creditor.kind == CreditorKind::Company && lien.creditor.company == company;
		if (lien.owner == company || creditor) list.push_back(DescribeLien(lien, env, context));
	}
	return list;
}

/**
 * Get the liens securing a debt.
 * @param debt The debt.
 * @return The liens, in the order of their numbers.
 */
std::vector<LienInfo> GetLiensOnDebt(const DebtRef &debt)
{
	std::vector<LienInfo> list;
	if (!IsBankingEnabled()) return list;
	const GameDebtEnvironment env(StockQueryBasis::LastValuation);
	const CreditContext context = GetCreditContext();
	for (uint32_t id : _debt_market.liens.OnDebt(debt)) list.push_back(DescribeLien(*_debt_market.liens.Find(id), env, context));
	return list;
}

/**
 * Get how much of a company's holding of another company's shares is pledged.
 * @param holder The holding company.
 * @param issuer The issuer.
 * @return Held, pledged and free shares, and the liens.
 */
HoldingPledgeStatus GetHoldingPledgeStatus(CompanyID holder, CompanyID issuer)
{
	HoldingPledgeStatus status;
	const AssetRef shares{AssetKind::Shares, issuer, 0};
	status.held = ShareCount{GetShareAssets().GetHolding(holder, shares)};
	status.pledged = ShareCount{GetPledgedShares(holder, issuer)};
	status.free = std::max(status.held - status.pledged, ShareCount{0});
	if (!IsBankingEnabled()) return status;
	for (const Lien &lien : _debt_market.liens.liens) {
		if (lien.owner == holder && lien.asset.kind == AssetKind::Shares && lien.asset.issuer == issuer) status.liens.push_back(lien.id);
	}
	return status;
}

/**
 * Check an action on collateral or in an auction exactly as #CMD_COLLATERAL would.
 * @param company The acting company.
 * @param action The action.
 * @param subject The lien (release) or the auction (bid, withdraw).
 * @param lender The bank (pledge).
 * @param asset The shares (pledge).
 * @param amount The bid.
 * @param basis Whether to walk the vehicles now (commands) or take their value at the last valuation (windows).
 * @return DebtRefusal::None, or why the action is refused.
 */
DebtRefusal QuoteCollateralAction(CompanyID company, CollateralAction action, uint32_t subject, Lender lender, const AssetRef &asset, Money amount, StockQueryBasis basis)
{
	const DebtRefusal actor = CheckDebtActor(company);
	if (actor != DebtRefusal::None) return actor;
	const GameDebtEnvironment env(basis);
	const CreditContext context = GetCreditContext();
	switch (action) {
		case CollateralAction::Pledge: return _debt_market.QuotePledge(company, lender, asset, _credit_market, env, context).refusal;
		case CollateralAction::Release: return _debt_market.QuoteRelease(company, subject, _credit_market, env, context).refusal;
		case CollateralAction::Bid: return _debt_market.QuoteBid(company, subject, amount, _credit_market, env, context);
		case CollateralAction::WithdrawBid: return _debt_market.QuoteWithdrawBid(company, subject, context);
		default: return DebtRefusal::InvalidAction;
	}
}

/**
 * Preview a pledge or a release: the value and lending value of the asset, and what the bank would
 * lend afterwards.
 * @param company The pledging company.
 * @param action CollateralAction::Pledge or CollateralAction::Release.
 * @param subject The lien (release).
 * @param lender The bank (pledge).
 * @param asset The shares (pledge).
 * @param basis Whether to walk the vehicles now or take their value at the last valuation.
 * @return The preview.
 */
CollateralPreview PreviewCollateralAction(CompanyID company, CollateralAction action, uint32_t subject, Lender lender, const AssetRef &asset, StockQueryBasis basis)
{
	CollateralPreview preview;
	preview.quote.refusal = CheckDebtActor(company);
	if (preview.quote.refusal != DebtRefusal::None) return preview;
	const GameDebtEnvironment env(basis);
	const CreditContext context = GetCreditContext();
	if (action == CollateralAction::Pledge) {
		preview.quote = _debt_market.QuotePledge(company, lender, asset, _credit_market, env, context);
	} else if (action == CollateralAction::Release) {
		preview.quote = _debt_market.QuoteRelease(company, subject, _credit_market, env, context);
		const Lien *lien = _debt_market.liens.Find(subject);
		if (lien != nullptr) lender = lien->creditor.lender;
	} else {
		preview.quote.refusal = DebtRefusal::InvalidAction;
		return preview;
	}
	if (IsValidLender(lender)) {
		const BankFacilityTerms terms = GetBankFacilityTerms(company, lender, basis);
		preview.available_after = std::max<Money>(preview.quote.limit_after - terms.drawn, 0);
	}
	return preview;
}

/* Auctions. */

/**
 * Get every open auction as a company sees it: the lot, its value now, the reserve, the closing date,
 * how many bid (not what), the company's own bid, and whether it could bid the reserve now.
 * @param viewer The company looking; an invalid company sees the auctions without a bid.
 * @return The auctions, in the order of their numbers.
 */
std::vector<AuctionInfo> GetAuctions(CompanyID viewer)
{
	std::vector<AuctionInfo> list;
	if (!IsBankingEnabled()) return list;
	const GameDebtEnvironment env(StockQueryBasis::LastValuation);
	const CreditContext context = GetCreditContext();
	for (const Auction &auction : _debt_market.auctions.auctions) {
		AuctionInfo info;
		info.id = auction.id;
		info.reason = auction.reason;
		info.asset = auction.asset;
		info.seller = auction.seller;
		if (!auction.claims.empty()) info.creditor = auction.claims.front().creditor;
		info.opened = auction.opened;
		info.closes = auction.closes;
		info.reserve = auction.reserve;
		info.value_now = GetPledgeAssets().GetValue(auction.asset);
		if (auction.asset.kind == AssetKind::Shares) info.stake = GetStockStakeShare(ShareCount{auction.asset.quantity}, GetStockShareholders(auction.asset.issuer).total);
		info.bids = auction.bids.size();
		const AuctionBid *bid = _debt_market.auctions.FindBid(auction.id, viewer);
		if (bid != nullptr) info.own_bid = bid->amount;
		info.bid_refusal = CheckDebtActor(viewer);
		if (info.bid_refusal == DebtRefusal::None) info.bid_refusal = _debt_market.QuoteBid(viewer, auction.id, auction.reserve, _credit_market, env, context);
		list.push_back(info);
	}
	return list;
}

/* What is owed. */

/**
 * Get a company's debts by when they fall due: overdue amounts, revolving bank debt, and principal
 * with a date by economy year (bank deadlines, bond maturities, loans from companies).
 * @param company The company.
 * @return The ladder.
 */
DebtMaturityLadder GetDebtMaturityLadder(CompanyID company)
{
	DebtMaturityLadder ladder;
	if (CheckDebtActor(company) != DebtRefusal::None) return ladder;
	std::map<TimerGameEconomy::Year, DebtMaturityRung> rungs;
	auto rung = [&](TimerGameEconomy::Date date) -> DebtMaturityRung & {
		const TimerGameEconomy::Year year = TimerGameEconomy::ConvertDateToYMD(date).year;
		DebtMaturityRung &entry = rungs[year];
		entry.year = year;
		return entry;
	};
	for (const DebtClaim &claim : GetCompanyDebtClaims(company)) {
		ladder.overdue += claim.overdue;
		const Money principal = claim.principal - claim.overdue;
		if (principal <= 0) continue;
		switch (claim.debt.kind) {
			case DebtKind::BankLoan: {
				const BankFacilityTerms terms = GetBankFacilityTerms(company, claim.debt.lender, StockQueryBasis::LastValuation);
				if (terms.due > 0 && !terms.called) {
					rung(terms.due_date).banks += std::min(terms.due, principal);
					ladder.revolving += principal - std::min(terms.due, principal);
				} else if (terms.called) {
					rung(terms.due_date).banks += principal;
				} else {
					ladder.revolving += principal;
				}
				break;
			}
			case DebtKind::Bond: rung(claim.maturity).bonds += principal; break;
			case DebtKind::CompanyLoan: rung(claim.maturity).loans += principal; break;
			case DebtKind::Restructured: {
				/* One claim per creditor's share; its installments fall due monthly until maturity. */
				const TimerGameEconomy::YearMonthDay first = TimerGameEconomy::ConvertDateToYMD(claim.next_payment);
				for (const RestructuredYearDue &due : GetRestructuredPrincipalByYear(principal, first.year, first.month, GetRestructuredPaymentsLeft(claim.next_payment, claim.maturity))) {
					rung(TimerGameEconomy::ConvertYMDToDate(due.year, 0, 1)).restructured += due.principal;
				}
				break;
			}
			default: break;
		}
	}
	for (const auto &[year, entry] : rungs) ladder.years.push_back(entry);
	return ladder;
}

/**
 * Get every claim on a company with its creditor, seniority, schedule, security and default state
 * (DebtMarket::GetClaims()): what an insolvency procedure ranks and settles.
 * @param company The company.
 * @return The claims, in the order of collection: banks, bonds, loans from companies.
 */
std::vector<DebtClaim> GetCompanyDebtClaims(CompanyID company)
{
	if (CheckDebtActor(company) != DebtRefusal::None) return {};
	return _debt_market.GetClaims(company, Company::Get(company)->current_loan, _credit_market, GetPledgeAssets(), GetCreditContext());
}

/* Words. */

/**
 * Get the error message of a refused action, for the commands.
 * @param refusal The refusal.
 * @return The message.
 */
StringID GetDebtRefusalMessage(DebtRefusal refusal)
{
	static constexpr std::array<StringID, to_underlying(DebtRefusal::End)> MESSAGES{
		STR_ERROR_DEBT_INVALID_ACTION, STR_ERROR_DEBT_BANKING_DISABLED, STR_ERROR_DEBT_COMPANY_LOANS_DISABLED, STR_ERROR_DEBT_INVALID_COMPANY,
		STR_ERROR_DEBT_INVALID_ACTION, STR_ERROR_DEBT_INVALID_AMOUNT, STR_ERROR_DEBT_INVALID_TERM, STR_ERROR_DEBT_INVALID_RATE, STR_ERROR_DEBT_OWN_COMPANY,
		STR_ERROR_DEBT_NOT_LISTED, STR_ERROR_DEBT_GRADE_TOO_LOW, STR_ERROR_DEBT_IN_ARREARS, STR_ERROR_DEBT_ABOVE_LEVERAGE_CAP, STR_ERROR_DEBT_BELOW_MINIMUM,
		STR_ERROR_DEBT_TOO_MANY_BONDS, STR_ERROR_DEBT_UNKNOWN_BOND, STR_ERROR_DEBT_NOT_ENOUGH_CASH, STR_ERROR_DEBT_TOO_MUCH_CASH, STR_ERROR_DEBT_TOO_MANY_OFFERS,
		STR_ERROR_DEBT_UNKNOWN_OFFER, STR_ERROR_DEBT_NOT_ADDRESSEE, STR_ERROR_DEBT_NOT_PROPOSER, STR_ERROR_DEBT_OFFER_EXPIRED, STR_ERROR_DEBT_TERMS_CHANGED,
		STR_ERROR_DEBT_BORROWER_DOWNGRADED, STR_ERROR_DEBT_RATE_BELOW_BASE, STR_ERROR_DEBT_UNKNOWN_LOAN, STR_ERROR_DEBT_NOT_BORROWER, STR_ERROR_DEBT_NOTHING_TO_REPAY,
		STR_ERROR_DEBT_REPAY_TOO_MUCH, STR_ERROR_DEBT_INVALID_SECURITY, STR_ERROR_DEBT_NOT_ENOUGH_FREE_ASSETS, STR_ERROR_DEBT_NO_PLEDGES_TAKEN, STR_ERROR_DEBT_TOO_MANY_LIENS,
		STR_ERROR_DEBT_UNKNOWN_LIEN, STR_ERROR_DEBT_NOT_RELEASABLE, STR_ERROR_DEBT_LIEN_SEIZED, STR_ERROR_DEBT_COLLATERAL_NEEDED, STR_ERROR_DEBT_UNKNOWN_AUCTION,
		STR_ERROR_DEBT_AUCTION_CLOSED, STR_ERROR_DEBT_BELOW_RESERVE, STR_ERROR_DEBT_EXCLUDED_BIDDER, STR_ERROR_DEBT_NO_BID,
		STR_ERROR_INSOLVENCY_COURT_ORDER, STR_ERROR_INSOLVENCY_UNKNOWN_LOAN,
	};
	return to_underlying(refusal) < MESSAGES.size() ? MESSAGES[to_underlying(refusal)] : STR_ERROR_DEBT_INVALID_ACTION;
}

/**
 * Get a refusal as a sentence for a window or tooltip, with the instrument's own rules filled in.
 * @param refusal The refusal; not DebtRefusal::None.
 * @return The sentence.
 */
std::string GetDebtRefusalReason(DebtRefusal refusal)
{
	switch (refusal) {
		case DebtRefusal::BankingDisabled: return GetString(STR_DEBT_REFUSAL_BANKING_DISABLED);
		case DebtRefusal::CompanyLoansDisabled: return GetString(STR_DEBT_REFUSAL_COMPANY_LOANS_DISABLED);
		case DebtRefusal::InvalidCompany: return GetString(STR_DEBT_REFUSAL_INVALID_COMPANY);
		case DebtRefusal::InvalidAmount: return GetString(STR_DEBT_REFUSAL_INVALID_AMOUNT);
		case DebtRefusal::InvalidTerm: return GetString(STR_DEBT_REFUSAL_INVALID_TERM, BOND_TERMS_YEARS[0], BOND_TERMS_YEARS[1], BOND_TERMS_YEARS[2], COMPANY_LOAN_MIN_TERM_MONTHS, COMPANY_LOAN_MAX_TERM_MONTHS);
		case DebtRefusal::InvalidRate: return GetString(STR_DEBT_REFUSAL_INVALID_RATE, COMPANY_LOAN_MAX_MARGIN.base(), 2);
		case DebtRefusal::OwnCompany: return GetString(STR_DEBT_REFUSAL_OWN_COMPANY);
		case DebtRefusal::NotListed: return GetString(STR_DEBT_REFUSAL_NOT_LISTED);
		case DebtRefusal::GradeTooLow: return GetString(STR_DEBT_REFUSAL_GRADE_TOO_LOW, std::string{GetCreditGradeName(BOND_MIN_GRADE)});
		case DebtRefusal::InArrears: return GetString(STR_DEBT_REFUSAL_IN_ARREARS);
		case DebtRefusal::AboveLeverageCap: return GetString(STR_DEBT_REFUSAL_ABOVE_LEVERAGE_CAP, BOND_MAX_LEVERAGE.base() / BASIS_POINTS_PER_PERCENT);
		case DebtRefusal::BelowMinimum: return GetString(STR_DEBT_REFUSAL_BELOW_MINIMUM, BOND_MIN_FACE, COMPANY_LOAN_MIN_PRINCIPAL);
		case DebtRefusal::TooManyBonds: return GetString(STR_DEBT_REFUSAL_TOO_MANY_BONDS, BOND_MAX_OUTSTANDING);
		case DebtRefusal::UnknownBond: return GetString(STR_DEBT_REFUSAL_UNKNOWN_BOND);
		case DebtRefusal::NotEnoughCash: return GetString(STR_DEBT_REFUSAL_NOT_ENOUGH_CASH);
		case DebtRefusal::TooMuchCash: return GetString(STR_DEBT_REFUSAL_TOO_MUCH_CASH);
		case DebtRefusal::TooManyOffers: return GetString(STR_DEBT_REFUSAL_TOO_MANY_OFFERS, COMPANY_LOAN_MAX_OPEN_OFFERS);
		case DebtRefusal::UnknownOffer: return GetString(STR_DEBT_REFUSAL_UNKNOWN_OFFER);
		case DebtRefusal::NotAddressee: return GetString(STR_DEBT_REFUSAL_NOT_ADDRESSEE);
		case DebtRefusal::NotProposer: return GetString(STR_DEBT_REFUSAL_NOT_PROPOSER);
		case DebtRefusal::OfferExpired: return GetString(STR_DEBT_REFUSAL_OFFER_EXPIRED);
		case DebtRefusal::TermsChanged: return GetString(STR_DEBT_REFUSAL_TERMS_CHANGED);
		case DebtRefusal::BorrowerDowngraded: return GetString(STR_DEBT_REFUSAL_BORROWER_DOWNGRADED);
		case DebtRefusal::RateBelowBase: return GetString(STR_DEBT_REFUSAL_RATE_BELOW_BASE);
		case DebtRefusal::UnknownLoan: return GetString(STR_DEBT_REFUSAL_UNKNOWN_LOAN);
		case DebtRefusal::NotBorrower: return GetString(STR_DEBT_REFUSAL_NOT_BORROWER);
		case DebtRefusal::NothingToRepay: return GetString(STR_DEBT_REFUSAL_NOTHING_TO_REPAY);
		case DebtRefusal::RepayTooMuch: return GetString(STR_DEBT_REFUSAL_REPAY_TOO_MUCH);
		case DebtRefusal::InvalidSecurity: return GetString(STR_DEBT_REFUSAL_INVALID_SECURITY);
		case DebtRefusal::NotEnoughFreeAssets: return GetString(STR_DEBT_REFUSAL_NOT_ENOUGH_FREE_ASSETS);
		case DebtRefusal::NoPledgesTaken: return GetString(STR_DEBT_REFUSAL_NO_PLEDGES_TAKEN);
		case DebtRefusal::TooManyLiens: return GetString(STR_DEBT_REFUSAL_TOO_MANY_LIENS, DEBT_MAX_LIENS_PER_COMPANY);
		case DebtRefusal::UnknownLien: return GetString(STR_DEBT_REFUSAL_UNKNOWN_LIEN);
		case DebtRefusal::NotReleasable: return GetString(STR_DEBT_REFUSAL_NOT_RELEASABLE);
		case DebtRefusal::LienSeized: return GetString(STR_DEBT_REFUSAL_LIEN_SEIZED);
		case DebtRefusal::CollateralNeeded: return GetString(STR_DEBT_REFUSAL_COLLATERAL_NEEDED);
		case DebtRefusal::UnknownAuction: return GetString(STR_DEBT_REFUSAL_UNKNOWN_AUCTION);
		case DebtRefusal::AuctionClosed: return GetString(STR_DEBT_REFUSAL_AUCTION_CLOSED);
		case DebtRefusal::BelowReserve: return GetString(STR_DEBT_REFUSAL_BELOW_RESERVE);
		case DebtRefusal::ExcludedBidder: return GetString(STR_DEBT_REFUSAL_EXCLUDED_BIDDER);
		case DebtRefusal::NoBid: return GetString(STR_DEBT_REFUSAL_NO_BID);
		case DebtRefusal::CourtOrder: return GetString(STR_INSOLVENCY_REFUSAL_COURT_ORDER_DEBT);
		case DebtRefusal::UnknownRestructuredLoan: return GetString(STR_INSOLVENCY_REFUSAL_UNKNOWN_LOAN);
		default: return GetString(STR_DEBT_REFUSAL_INVALID_ACTION);
	}
}

/**
 * Get the name of a refusal, for debug output and the console.
 * @param refusal The refusal.
 * @return Its name.
 */
std::string_view GetDebtRefusalName(DebtRefusal refusal)
{
	static constexpr std::array<std::string_view, to_underlying(DebtRefusal::End)> NAMES{
		"allowed", "banking disabled", "company loans disabled", "invalid company", "invalid action", "invalid amount", "invalid term", "invalid rate", "own company",
		"not listed", "grade too low", "in arrears", "above leverage cap", "below minimum", "too many bonds", "unknown bond", "not enough cash", "too much cash",
		"too many offers", "unknown offer", "not addressee", "not proposer", "offer expired", "terms changed", "borrower downgraded", "rate below base rate",
		"unknown loan", "not borrower", "nothing to repay", "repay too much", "invalid security", "not enough free assets", "no pledges taken", "too many liens",
		"unknown lien", "not releasable", "lien seized", "collateral needed", "unknown auction", "auction closed", "below reserve", "excluded bidder", "no bid",
		"court order", "unknown restructured loan",
	};
	return to_underlying(refusal) < NAMES.size() ? NAMES[to_underlying(refusal)] : "invalid";
}
