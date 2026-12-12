/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file debt_market.cpp The debt market: the instruments besides the banks, tied to the banks' credit market. */

#include "../stdafx.h"
#include "debt_market.h"
#include "stock_calc.h"

#include "../safeguards.h"

/**
 * Append a bank settlement to a debt settlement.
 * @param settlement The debt settlement.
 * @param bank The bank settlement.
 */
static void AppendBankSettlement(DebtSettlement &settlement, const BankSettlement &bank)
{
	settlement.bank.flows.insert(settlement.bank.flows.end(), bank.flows.begin(), bank.flows.end());
	settlement.bank.events.insert(settlement.bank.events.end(), bank.events.begin(), bank.events.end());
}

/**
 * Make a bank creditor.
 * @param lender The bank.
 * @return The creditor.
 */
static Creditor BankCreditor(Lender lender)
{
	return {CreditorKind::Bank, lender, CompanyID::Invalid()};
}

/**
 * Make a company creditor.
 * @param company The company.
 * @return The creditor.
 */
static Creditor CompanyCreditor(CompanyID company)
{
	return {CreditorKind::Company, Lender::End, company};
}

/**
 * Name a loan between companies as a debt.
 * @param loan The loan.
 * @return The reference.
 */
static DebtRef LoanDebt(const CompanyLoan &loan)
{
	return {DebtKind::CompanyLoan, loan.borrower, Lender::End, loan.id};
}

/**
 * Get the company a creditor is, if it is one.
 * @param creditor The creditor.
 * @return The company, or CompanyID::Invalid() for a bank or the public.
 */
static CompanyID GetCreditorCompany(const Creditor &creditor)
{
	return creditor.kind == CreditorKind::Company ? creditor.company : CompanyID::Invalid();
}

/**
 * Get the court order a company is under, from its credit record.
 * @param company The company.
 * @param banks The credit market, which keeps the record.
 * @return The restriction; none for an unregistered company.
 */
static CourtRestriction GetCourt(CompanyID company, const CreditMarket &banks)
{
	return banks.HasCompany(company) ? banks.Get(company).record.court : CourtRestriction::None;
}

/**
 * Check a loan between companies against the court orders of its parties: in proceedings a company
 * neither lends nor borrows, and on probation it borrows only against collateral.
 * @param lender The lender.
 * @param borrower The borrower.
 * @param terms The terms (whether the loan is secured).
 * @param banks The credit market, which keeps the court orders.
 * @return DebtRefusal::CourtOrder, or DebtRefusal::None when no order forbids the loan.
 */
static DebtRefusal CheckLoanCourtOrders(CompanyID lender, CompanyID borrower, const CompanyLoanTerms &terms, const CreditMarket &banks)
{
	if (GetCourt(lender, banks) == CourtRestriction::Proceedings || GetCourt(borrower, banks) == CourtRestriction::Proceedings) return DebtRefusal::CourtOrder;
	if (GetCourt(borrower, banks) == CourtRestriction::Probation && !terms.security.IsValid()) return DebtRefusal::CourtOrder;
	return DebtRefusal::None;
}

/**
 * Turn a refusal of the offer protocol into a refusal of the debt market.
 * @param refusal The protocol's refusal.
 * @return The debt market's.
 */
static DebtRefusal ToDebtRefusal(OfferRefusal refusal)
{
	switch (refusal) {
		case OfferRefusal::None: return DebtRefusal::None;
		case OfferRefusal::NotAddressee: return DebtRefusal::NotAddressee;
		case OfferRefusal::NotProposer: return DebtRefusal::NotProposer;
		case OfferRefusal::Expired: return DebtRefusal::OfferExpired;
		default: return DebtRefusal::UnknownOffer;
	}
}

/** Drop every instrument. */
void DebtMarket::Clear()
{
	this->bonds.Clear();
	this->loans.Clear();
	this->offers.Clear();
	this->liens.Clear();
	this->auctions.Clear();
	this->restructured.Clear();
}

/* The balance sheet. */

/**
 * Complete a company's figures with the debt market's part, so its balance sheet holds everything:
 * its bonds and loans from companies as debt positions, its loans to companies as an asset (at what
 * they are worth), and the lending value of what it pledged to each bank.
 * @param company The company.
 * @param accounts Its figures; the debt market's fields are replaced.
 * @param banks The credit market (the borrowers' grades value the loans to them).
 * @param assets The pledgeable assets (the collateral's value).
 */
void DebtMarket::FillAccounts(CompanyID company, CompanyAccounts &accounts, const CreditMarket &banks, const PledgeAssets &assets) const
{
	accounts.other_debts.clear();
	this->bonds.AddPositions(company, accounts.other_debts);
	this->loans.AddPositions(company, accounts.other_debts);
	this->restructured.AddPositions(company, accounts.other_debts);
	accounts.receivables = this->GetReceivablesValue(company, banks, assets);
	/* Shares an open tender offer will buy count for the bank that finances it as if pledged (tender_book.h). */
	accounts.collateral = accounts.committed_collateral;
	for (const Lien &lien : this->liens.liens) {
		if (lien.owner != company || lien.creditor.kind != CreditorKind::Bank || !IsValidLender(lien.creditor.lender)) continue;
		accounts.collateral[to_underlying(lien.creditor.lender)] += GetCollateralLendingValue(GetLenderProfile(lien.creditor.lender), assets.GetValue(lien.asset));
	}
}

/**
 * Get what a company owes besides the banks: its bonds and its loans from companies.
 * @param company The company.
 * @return The debt.
 */
Money DebtMarket::GetDebt(CompanyID company) const
{
	return this->bonds.GetDebt(company) + this->loans.GetOwed(company) + this->restructured.GetOwed(company);
}

/**
 * Get what a company owes besides the banks that is overdue.
 * @param company The company.
 * @return The arrears to bondholders and companies.
 */
Money DebtMarket::GetArrears(CompanyID company) const
{
	return this->bonds.GetArrears(company) + this->loans.GetArrears(company) + this->restructured.GetArrears(company);
}

/**
 * Check whether a company is in arrears with any creditor.
 * @param company The company.
 * @param banks The credit market.
 * @return True when anything is overdue to a bank, its bondholders or a company.
 */
bool DebtMarket::IsInArrears(CompanyID company, const CreditMarket &banks) const
{
	return banks.GetArrears(company) > 0 || this->GetArrears(company) > 0;
}

/**
 * Get what a loan to another company is worth to its lender (GetCompanyLoanValue()): the borrower's
 * grade discounts it, its collateral backs it at the price of a forced sale.
 * @param loan The loan.
 * @param banks The credit market.
 * @param assets The pledgeable assets.
 * @return The value; never more than what is owed.
 */
Money DebtMarket::GetLoanValue(const CompanyLoan &loan, const CreditMarket &banks, const PledgeAssets &assets) const
{
	return GetCompanyLoanValue(loan.principal, GetDebtorRecovery(loan.borrower, banks), GetAuctionReserve(this->GetCollateralValue(LoanDebt(loan), assets)));
}

/**
 * Get the share of an unsecured claim on a company its creditors count on recovering
 * (GetCompanyLoanRecovery()): its grade and its leverage at its last review. Stored figures only, so
 * valuing one company's receivables never values another company's (no recursion through loans in a circle).
 * @param debtor The debtor.
 * @param banks The credit market.
 * @return The recovery; a D grade's for a company the banks do not know.
 */
BasisPoints DebtMarket::GetDebtorRecovery(CompanyID debtor, const CreditMarket &banks)
{
	if (!banks.HasCompany(debtor)) return GetCompanyLoanRecovery(CreditGrade::D, CREDIT_LEVERAGE_UNBACKED);
	const CreditRecord &record = banks.Get(debtor).record;
	return GetCompanyLoanRecovery(record.grade, record.values[to_underlying(CreditComponent::Leverage)]);
}

/**
 * Get what a company's loans to other companies are worth to it: its loans, and its shares of restructured
 * loans (what a court termed out of its claims is still owed to it), each at what the debtor's grade lets
 * it recover. Without the second, a lender's balance sheet lost the termed part of its claim at the
 * settlement and won it back installment by installment.
 * @param lender The company.
 * @param banks The credit market.
 * @param assets The pledgeable assets.
 * @return The value of its receivables.
 */
Money DebtMarket::GetReceivablesValue(CompanyID lender, const CreditMarket &banks, const PledgeAssets &assets) const
{
	Money value = 0;
	for (const CompanyLoan &loan : this->loans.loans) {
		if (loan.lender == lender) value += this->GetLoanValue(loan, banks, assets);
	}
	for (const RestructuredLoan &loan : this->restructured.loans) {
		const BasisPoints recovery = GetDebtorRecovery(loan.debtor, banks);
		for (const RestructuredShare &share : loan.shares) {
			if (share.creditor.kind == CreditorKind::Company && share.creditor.company == lender) value += GetCompanyLoanValue(share.principal, recovery, 0);
		}
	}
	return value;
}

/**
 * Get what the assets pledged for a debt are worth now.
 * @param debt The debt.
 * @param assets The pledgeable assets.
 * @return Their value; zero for an unsecured debt.
 */
Money DebtMarket::GetCollateralValue(const DebtRef &debt, const PledgeAssets &assets) const
{
	Money value = 0;
	for (const Lien &lien : this->liens.liens) {
		if (lien.debt == debt) value += assets.GetValue(lien.asset);
	}
	return value;
}

/**
 * Get what is owed on a debt.
 * @param debt The debt.
 * @param banks The credit market.
 * @return The principal, unpaid interest included; zero for a debt that does not exist.
 */
Money DebtMarket::GetOwed(const DebtRef &debt, const CreditMarket &banks) const
{
	switch (debt.kind) {
		case DebtKind::BankLoan:
			if (!banks.HasCompany(debt.debtor) || !IsValidLender(debt.lender)) return 0;
			return banks.Get(debt.debtor).facilities[to_underlying(debt.lender)].drawn;
		case DebtKind::Bond: {
			const Bond *bond = this->bonds.Find(debt.id);
			return bond != nullptr ? bond->face + bond->coupons_overdue : Money{0};
		}
		case DebtKind::CompanyLoan: {
			const CompanyLoan *loan = this->loans.Find(debt.id);
			return loan != nullptr ? loan->principal : Money{0};
		}
		case DebtKind::Restructured: {
			const RestructuredLoan *loan = this->restructured.Find(debt.id);
			return loan != nullptr ? loan->GetPrincipal() : Money{0};
		}
		default: return 0;
	}
}

/**
 * Get what is owed on a debt to one creditor: a restructured loan is owed to several, every other
 * debt to one.
 * @param debt The debt.
 * @param creditor The creditor.
 * @param banks The credit market.
 * @return The principal owed to the creditor, unpaid interest included.
 */
Money DebtMarket::GetOwedTo(const DebtRef &debt, const Creditor &creditor, const CreditMarket &banks) const
{
	if (debt.kind == DebtKind::Restructured) return this->restructured.GetOwedTo(debt.id, creditor);
	return this->GetOwed(debt, banks);
}

/**
 * Check whether the debt a lien secures is in default beyond its grace, so the creditor seizes the
 * asset: a bank once the company is in default (its arrears beyond the grace period) and the bank's
 * own loan is overdue, plus the bank's own patience (LenderProfile::seizure_months); a lending company
 * once its loan has been in arrears for #COMPANY_LOAN_SEIZURE_MONTHS.
 * @param lien The lien.
 * @param banks The credit market.
 * @return True when the asset is to be seized now.
 */
bool DebtMarket::IsDueForSeizure(const Lien &lien, const CreditMarket &banks) const
{
	if (lien.state != LienState::Pledged) return false;
	switch (lien.debt.kind) {
		case DebtKind::BankLoan: {
			if (!banks.HasCompany(lien.debt.debtor) || !IsValidLender(lien.debt.lender)) return false;
			const CompanyCredit &credit = banks.Get(lien.debt.debtor);
			const BankFacility &facility = credit.facilities[to_underlying(lien.debt.lender)];
			const uint grace = CREDIT_DEFAULT_GRACE_MONTHS + GetLenderProfile(lien.debt.lender).seizure_months;
			return facility.arrears > 0 && credit.record.in_arrears && credit.record.arrears_months >= grace;
		}
		case DebtKind::CompanyLoan: {
			const CompanyLoan *loan = this->loans.Find(lien.debt.id);
			return loan != nullptr && loan->arrears > 0 && loan->arrears_months >= COMPANY_LOAN_SEIZURE_MONTHS;
		}
		default: return false;
	}
}

/**
 * Enumerate every claim on a company: each bank facility, each bond and each loan from a company,
 * with its creditor, seniority, what is owed and overdue, the next payment, the maturity, the liens
 * securing it and their value, and whether it is in default. This is what an insolvency procedure
 * ranks and settles. Claims are listed in the order of collection: banks, bonds, loans from companies.
 * @param debtor The company.
 * @param crown_loan Upstream's loan, the Crown Savings Bank's principal.
 * @param banks The credit market.
 * @param assets The pledgeable assets.
 * @param context The date and the calendar.
 * @return The claims; only those with something owed.
 */
std::vector<DebtClaim> DebtMarket::GetClaims(CompanyID debtor, Money crown_loan, const CreditMarket &banks, const PledgeAssets &assets, const CreditContext &context) const
{
	std::vector<DebtClaim> claims;
	const bool registered = banks.HasCompany(debtor);
	const bool in_default = registered && banks.Get(debtor).record.in_arrears && banks.Get(debtor).record.arrears_months >= CREDIT_DEFAULT_GRACE_MONTHS;
	const TimerGameEconomy::Date next_month = context.month_start != nullptr ? context.month_start(context.today, 1) : context.today;
	auto add_security = [&](DebtClaim &claim) {
		claim.liens = this->liens.OnDebt(claim.debt);
		claim.collateral_value = this->GetCollateralValue(claim.debt, assets);
	};

	for (Lender lender = Lender::CrownSavings; lender != Lender::End; lender = static_cast<Lender>(to_underlying(lender) + 1)) {
		const bool upstream = GetLenderProfile(lender).basis == LenderLimitBasis::UpstreamMaxLoan;
		const BankFacility facility = registered ? banks.Get(debtor).facilities[to_underlying(lender)] : BankFacility{};
		DebtClaim claim;
		claim.debt = {DebtKind::BankLoan, debtor, lender, 0};
		claim.creditor = BankCreditor(lender);
		claim.seniority = DebtSeniority::Senior;
		claim.principal = upstream ? crown_loan : facility.drawn;
		if (claim.principal <= 0) continue;
		claim.overdue = facility.arrears;
		claim.rate = facility.rate;
		claim.next_payment = next_month;
		claim.next_payment_amount = GetMonthlyInterest(claim.principal, facility.rate);
		if ((facility.due > 0 || facility.called) && context.month_start != nullptr) claim.maturity = context.month_start(context.today, std::max<uint8_t>(facility.due_months, 1));
		claim.in_default = in_default && facility.arrears > 0;
		add_security(claim);
		claims.push_back(claim);
	}
	for (const Bond &bond : this->bonds.bonds) {
		if (bond.issuer != debtor) continue;
		DebtClaim claim;
		claim.debt = {DebtKind::Bond, debtor, Lender::End, bond.id};
		claim.creditor = {CreditorKind::Public, Lender::End, CompanyID::Invalid()};
		claim.seniority = DebtSeniority::Senior;
		claim.principal = bond.face + bond.coupons_overdue;
		claim.overdue = bond.coupons_overdue + bond.principal_overdue;
		claim.rate = bond.coupon;
		if (!bond.HasMatured()) {
			claim.next_payment = bond.next_coupon;
			claim.next_payment_amount = GetBondAccruedCoupon(bond.face, bond.coupon, (bond.next_coupon - bond.accrual_start).base(), (bond.next_coupon - bond.period_start).base());
			if (bond.next_coupon >= bond.maturity) claim.next_payment_amount += bond.face;
		}
		claim.maturity = bond.maturity;
		claim.in_default = in_default && claim.overdue > 0;
		add_security(claim);
		claims.push_back(claim);
	}
	for (const CompanyLoan &loan : this->loans.loans) {
		if (loan.borrower != debtor) continue;
		DebtClaim claim;
		claim.debt = LoanDebt(loan);
		claim.creditor = CompanyCreditor(loan.lender);
		claim.seniority = DebtSeniority::Junior;
		claim.principal = loan.principal;
		claim.overdue = loan.arrears;
		claim.rate = loan.rate;
		claim.next_payment = next_month;
		claim.next_payment_amount = GetMonthlyInterest(loan.principal, loan.rate) + (next_month >= loan.maturity ? loan.principal : Money{0});
		claim.maturity = loan.maturity;
		claim.in_default = loan.arrears > 0 && loan.arrears_months >= COMPANY_LOAN_SEIZURE_MONTHS;
		add_security(claim);
		claims.push_back(claim);
	}
	for (const RestructuredLoan &loan : this->restructured.loans) {
		if (loan.debtor != debtor) continue;
		const uint payments_left = GetRestructuredPaymentsLeft(std::max(next_month, loan.first_payment), loan.maturity);
		for (const RestructuredShare &share : loan.shares) {
			if (share.principal <= 0) continue;
			DebtClaim claim;
			claim.debt = {DebtKind::Restructured, debtor, Lender::End, loan.id};
			claim.creditor = share.creditor;
			claim.seniority = share.seniority;
			claim.principal = share.principal;
			claim.overdue = share.arrears;
			claim.rate = loan.rate;
			claim.next_payment = std::max(next_month, loan.first_payment);
			claim.next_payment_amount = share.arrears + GetRestructuredInstallment(share.principal - share.arrears, payments_left) + GetMonthlyInterest(share.principal, loan.rate);
			claim.maturity = loan.maturity;
			claim.in_default = in_default && share.arrears > 0;
			claims.push_back(claim);
		}
	}
	return claims;
}

/**
 * Get a company's figures as they are after a settlement: its figures from the game (which the books,
 * already changed, are part of), with the settlement's payments of the company applied to its cash.
 * @param company The company.
 * @param env The game.
 * @param settlement The settlement, not yet applied to the game.
 * @return The figures afterwards.
 */
CompanyAccounts DebtMarket::GetAccountsAfter(CompanyID company, const DebtEnvironment &env, const DebtSettlement &settlement) const
{
	CompanyAccounts accounts = env.GetAccounts(company);
	for (const DebtCashFlow &flow : settlement.flows) {
		if (flow.party == DebtParty::Company && flow.company == company) ApplyCashToCompanyAccounts(accounts, flow.amount);
	}
	for (const BankCashFlow &flow : settlement.bank.flows) {
		if (flow.company == company) ApplyCashToCompanyAccounts(accounts, flow.amount);
	}
	return accounts;
}

/* Bonds. */

/**
 * Gather an issue with the company's figures now.
 * @param company The issuer.
 * @param term_years The term.
 * @param face The face value.
 * @param banks The credit market.
 * @param env The game.
 * @param context The climate, the date and the calendar.
 * @return The request for the bond book.
 */
BondIssueRequest DebtMarket::MakeBondIssueRequest(CompanyID company, uint8_t term_years, Money face, const CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context) const
{
	const CompanyAccounts accounts = env.GetAccounts(company);
	const CompanyBalanceSheet sheet = banks.GetBalanceSheet(company, accounts);
	BondIssueRequest request;
	request.company = company;
	request.term_years = term_years;
	request.face = face;
	request.listed = env.IsListed(company);
	request.grade = banks.Get(company).record.grade;
	request.in_arrears = this->IsInArrears(company, banks);
	request.total_debt = GetTotalDebt(sheet);
	request.asset_value = GetAssetValue(sheet);
	request.cash = accounts.cash;
	request.context = context;
	return request;
}

/**
 * Check and price a bond issue.
 * @param company The issuer.
 * @param term_years The term.
 * @param face The face value.
 * @param banks The credit market.
 * @param env The game.
 * @param context The climate, the date and the calendar.
 * @return The quote.
 */
BondQuote DebtMarket::QuoteBondIssue(CompanyID company, uint8_t term_years, Money face, const CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context) const
{
	if (!env.IsCompany(company) || !banks.HasCompany(company)) return BondQuote::Refused(DebtRefusal::InvalidCompany);
	/* On probation no new unsecured borrowing; in proceedings nothing. */
	if (GetCourt(company, banks) != CourtRestriction::None) return BondQuote::Refused(DebtRefusal::CourtOrder);
	return this->bonds.QuoteIssue(this->MakeBondIssueRequest(company, term_years, face, banks, env, context));
}

/**
 * Issue a bond as quoted; then the issuer is reviewed as for borrowing (the grade can only fall).
 * @param company The issuer.
 * @param term_years The term.
 * @param face The face value.
 * @param banks The credit market.
 * @param env The game.
 * @param context The climate, the date and the calendar.
 * @return The settlement; empty when the issue is refused.
 */
DebtSettlement DebtMarket::IssueBond(CompanyID company, uint8_t term_years, Money face, CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context)
{
	DebtSettlement settlement;
	if (!this->QuoteBondIssue(company, term_years, face, banks, env, context).IsAllowed()) return settlement;
	this->bonds.ExecuteIssue(this->MakeBondIssueRequest(company, term_years, face, banks, env, context), settlement);
	AppendBankSettlement(settlement, banks.Rate(company, this->GetAccountsAfter(company, env, settlement), context, CreditReviewKind::Borrowing));
	return settlement;
}

/**
 * Check and price the early redemption of a bond.
 * @param company The issuer.
 * @param bond The bond.
 * @param env The game.
 * @param context The date.
 * @return The quote.
 */
BondQuote DebtMarket::QuoteBondRedemption(CompanyID company, uint32_t bond, const DebtEnvironment &env, const CreditContext &context) const
{
	if (!env.IsCompany(company)) return BondQuote::Refused(DebtRefusal::InvalidCompany);
	/* In proceedings no creditor is paid ahead of the others. */
	if (env.GetCourt(company) == CourtRestriction::Proceedings) return BondQuote::Refused(DebtRefusal::CourtOrder);
	return this->bonds.QuoteRedemption({company, bond, env.GetAvailableCash(company), context});
}

/**
 * Redeem a bond as quoted; the interest in the price joins the interest record, and the arrears are
 * brought up to date (a redemption pays what is overdue on the bond).
 * @param company The issuer.
 * @param bond The bond.
 * @param banks The credit market.
 * @param env The game.
 * @param context The date.
 * @return The settlement; empty when the redemption is refused.
 */
DebtSettlement DebtMarket::RedeemBond(CompanyID company, uint32_t bond, CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context)
{
	DebtSettlement settlement;
	if (!this->QuoteBondRedemption(company, bond, env, context).IsAllowed()) return settlement;
	banks.RecordInterestPaid(company, this->bonds.ExecuteRedemption({company, bond, env.GetAvailableCash(company), context}, settlement));
	banks.ReviewArrears(company, this->GetAccountsAfter(company, env, settlement), context, settlement.bank);
	return settlement;
}

/* Loans between companies. */

/**
 * Check the security of a loan: an asset of a third company that the borrower holds free of pledges and
 * the lender may hold. A lender never lends against its own shares, even to have them auctioned: on a
 * default they would be sold to pay the lender itself, and a sale of the lender in liquidation would buy
 * them out after its estate was paid out, leaving the proceeds with a company about to go.
 * @param borrower The borrower.
 * @param lender The lender.
 * @param terms The terms.
 * @param assets The pledgeable assets.
 * @return DebtRefusal::None, or why the security does not do.
 */
DebtRefusal DebtMarket::CheckSecurity(CompanyID borrower, CompanyID lender, const CompanyLoanTerms &terms, const PledgeAssets &assets) const
{
	if (!terms.security.IsValid()) return terms.keep_collateral ? DebtRefusal::InvalidSecurity : DebtRefusal::None;
	const PledgeableAssetClass *asset_class = assets.Get(terms.security.kind);
	if (terms.security.quantity <= 0 || asset_class == nullptr || !asset_class->Exists(terms.security)) return DebtRefusal::InvalidSecurity;
	if (!asset_class->MayHold(borrower, terms.security)) return DebtRefusal::InvalidSecurity;
	if (!asset_class->MayHold(lender, terms.security)) return DebtRefusal::InvalidSecurity;
	if (this->liens.CountOf(borrower) >= DEBT_MAX_LIENS_PER_COMPANY) return DebtRefusal::TooManyLiens;
	const int64_t free = asset_class->GetHolding(borrower, terms.security) - this->liens.GetPledged(borrower, terms.security);
	if (terms.security.quantity > free) return DebtRefusal::NotEnoughFreeAssets;
	return DebtRefusal::None;
}

/**
 * Check an offer (by the lender) or a request (by the borrower) of a loan: two companies, the terms
 * within the limits, a lender not in arrears (it pays its own creditors before it lends), security
 * the borrower holds free, and a lender that can pay now when it makes the offer.
 * @param proposer The company making it.
 * @param counterparty The company it is addressed to.
 * @param by_lender Whether the proposer lends (an offer) or borrows (a request).
 * @param terms The terms.
 * @param banks The credit market.
 * @param env The game.
 * @param context The base rate, the date and the calendar.
 * @return The quote: the terms, the maturity if made today, the monthly interest, when it lapses.
 */
CompanyLoanQuote DebtMarket::QuoteLoanProposal(CompanyID proposer, CompanyID counterparty, bool by_lender, const CompanyLoanTerms &terms, const CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context) const
{
	if (!env.IsCompany(proposer) || !env.IsCompany(counterparty) || !banks.HasCompany(proposer) || !banks.HasCompany(counterparty)) return CompanyLoanQuote::Refused(DebtRefusal::InvalidCompany);
	if (proposer == counterparty) return CompanyLoanQuote::Refused(DebtRefusal::OwnCompany);
	if (this->offers.CountMadeBy(proposer) >= COMPANY_LOAN_MAX_OPEN_OFFERS) return CompanyLoanQuote::Refused(DebtRefusal::TooManyOffers);
	if (DebtRefusal court = CheckLoanCourtOrders(by_lender ? proposer : counterparty, by_lender ? counterparty : proposer, terms, banks); court != DebtRefusal::None) return CompanyLoanQuote::Refused(court);

	CompanyLoanQuote quote;
	quote.lender = by_lender ? proposer : counterparty;
	quote.borrower = by_lender ? counterparty : proposer;
	quote.terms = terms;
	quote.monthly_interest = GetMonthlyInterest(terms.principal, terms.rate);
	quote.expires = context.today + COMPANY_LOAN_OFFER_DAYS;
	if (terms.principal <= 0) {
		quote.refusal = DebtRefusal::InvalidAmount;
	} else if (terms.principal < Money{COMPANY_LOAN_MIN_PRINCIPAL}) {
		quote.refusal = DebtRefusal::BelowMinimum;
	} else if (!IsCompanyLoanTermAllowed(terms.term_months)) {
		quote.refusal = DebtRefusal::InvalidTerm;
	} else if (!IsCompanyLoanRateAllowed(terms.rate, context.base_rate)) {
		quote.refusal = DebtRefusal::InvalidRate;
	} else if (this->IsInArrears(quote.lender, banks)) {
		quote.refusal = DebtRefusal::InArrears;
	} else if (DebtRefusal security = this->CheckSecurity(quote.borrower, quote.lender, terms, env.GetAssets()); security != DebtRefusal::None) {
		quote.refusal = security;
	} else if (by_lender && env.GetAvailableCash(quote.lender) < terms.principal) {
		quote.refusal = DebtRefusal::NotEnoughCash;
		quote.cash = -terms.principal;
	}
	if (quote.refusal == DebtRefusal::None || IsCompanyLoanTermAllowed(terms.term_months)) {
		assert(context.month_start != nullptr);
		quote.maturity = context.month_start(context.today, terms.term_months);
	}
	return quote;
}

/**
 * Make an offer or a request of a loan as quoted.
 * @param proposer The company making it.
 * @param counterparty The company it is addressed to.
 * @param by_lender Whether the proposer lends or borrows.
 * @param terms The terms.
 * @param banks The credit market.
 * @param env The game.
 * @param context The base rate and the date.
 * @return The settlement (an event); empty when refused.
 */
DebtSettlement DebtMarket::ProposeLoan(CompanyID proposer, CompanyID counterparty, bool by_lender, const CompanyLoanTerms &terms, const CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context)
{
	DebtSettlement settlement;
	const CompanyLoanQuote quote = this->QuoteLoanProposal(proposer, counterparty, by_lender, terms, banks, env, context);
	if (!quote.IsAllowed()) return settlement;
	LoanProposal proposal;
	proposal.by_lender = by_lender;
	proposal.terms = terms;
	proposal.borrower_grade = banks.Get(quote.borrower).record.grade;
	const uint32_t id = this->offers.Make(proposer, counterparty, proposal, context.today, quote.expires);
	AddDebtEvent(settlement, {by_lender ? DebtEventKind::LoanOffered : DebtEventKind::LoanRequested, proposer, counterparty, Lender::End, id, terms.principal, terms.security});
	return settlement;
}

/**
 * Check the acceptance of an offer or a request: the protocol (open, addressed to the acceptor, not
 * lapsed), the terms as the acceptor saw them, and whether they still stand: the rate within the
 * limits at today's base rate, the borrower not downgraded since a lender's offer, a lender not in
 * arrears that can pay, the security still held free.
 * @param by The accepting company.
 * @param offer The offer.
 * @param seen The terms the acceptor saw; they must be the offer's.
 * @param banks The credit market.
 * @param env The game.
 * @param context The base rate, the date and the calendar.
 * @return The quote; CompanyLoanQuote::cash is the acceptor's change of cash.
 */
CompanyLoanQuote DebtMarket::QuoteLoanAcceptance(CompanyID by, uint32_t offer, const CompanyLoanTerms &seen, const CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context) const
{
	const DebtRefusal protocol = ToDebtRefusal(this->offers.CheckAnswer(offer, by, context.today));
	if (protocol != DebtRefusal::None) return CompanyLoanQuote::Refused(protocol);
	const Offer<LoanProposal> &proposal = *this->offers.Find(offer);
	if (!(proposal.payload.terms == seen)) return CompanyLoanQuote::Refused(DebtRefusal::TermsChanged);

	CompanyLoanQuote quote;
	quote.lender = proposal.payload.by_lender ? proposal.from : proposal.to;
	quote.borrower = proposal.payload.by_lender ? proposal.to : proposal.from;
	if (!env.IsCompany(quote.lender) || !env.IsCompany(quote.borrower) || !banks.HasCompany(quote.lender) || !banks.HasCompany(quote.borrower)) return CompanyLoanQuote::Refused(DebtRefusal::InvalidCompany);
	const CompanyLoanTerms &terms = proposal.payload.terms;
	if (DebtRefusal court = CheckLoanCourtOrders(quote.lender, quote.borrower, terms, banks); court != DebtRefusal::None) return CompanyLoanQuote::Refused(court);
	quote.terms = terms;
	quote.monthly_interest = GetMonthlyInterest(terms.principal, terms.rate);
	quote.expires = proposal.expires;
	assert(context.month_start != nullptr);
	quote.maturity = context.month_start(context.today, terms.term_months);
	quote.cash = by == quote.lender ? -terms.principal : terms.principal;

	if (terms.rate < context.base_rate) {
		quote.refusal = DebtRefusal::RateBelowBase;
	} else if (!IsCompanyLoanRateAllowed(terms.rate, context.base_rate)) {
		quote.refusal = DebtRefusal::InvalidRate;
	} else if (proposal.payload.by_lender && !IsCreditGradeAtLeast(banks.Get(quote.borrower).record.grade, proposal.payload.borrower_grade)) {
		quote.refusal = DebtRefusal::BorrowerDowngraded;
	} else if (this->IsInArrears(quote.lender, banks)) {
		quote.refusal = DebtRefusal::InArrears;
	} else if (DebtRefusal security = this->CheckSecurity(quote.borrower, quote.lender, terms, env.GetAssets()); security != DebtRefusal::None) {
		quote.refusal = security;
	} else if (env.GetAvailableCash(quote.lender) < terms.principal) {
		quote.refusal = DebtRefusal::NotEnoughCash;
	} else if (env.GetAccounts(quote.borrower).cash > Money::max() - terms.principal) {
		quote.refusal = DebtRefusal::TooMuchCash;
	}
	return quote;
}

/**
 * Accept an offer or a request as quoted: the lender pays the borrower, the loan is made, the security
 * is pledged, and the borrower is reviewed as for borrowing.
 * @param by The accepting company.
 * @param offer The offer.
 * @param seen The terms the acceptor saw.
 * @param banks The credit market.
 * @param env The game.
 * @param context The base rate, the date and the calendar.
 * @return The settlement; empty when refused.
 */
DebtSettlement DebtMarket::AcceptLoan(CompanyID by, uint32_t offer, const CompanyLoanTerms &seen, CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context)
{
	DebtSettlement settlement;
	const CompanyLoanQuote quote = this->QuoteLoanAcceptance(by, offer, seen, banks, env, context);
	if (!quote.IsAllowed()) return settlement;

	const Offer<LoanProposal> proposal = this->offers.Take(offer);
	const CompanyLoanTerms &terms = proposal.payload.terms;
	const uint32_t id = this->loans.Make(quote.lender, quote.borrower, terms, context);
	AddDebtFlow(settlement, DebtParty::Company, quote.lender, LedgerCategory::CompanyLoans, -terms.principal);
	AddDebtFlow(settlement, DebtParty::Company, quote.borrower, LedgerCategory::CompanyLoans, terms.principal);
	AddDebtEvent(settlement, {DebtEventKind::OfferAccepted, by, proposal.from, Lender::End, offer, terms.principal, {}});
	AddDebtEvent(settlement, {DebtEventKind::LoanMade, quote.borrower, quote.lender, Lender::End, id, terms.principal, terms.security});
	if (terms.security.IsValid()) {
		const DebtRef debt{DebtKind::CompanyLoan, quote.borrower, Lender::End, id};
		const uint32_t lien = this->liens.Add(quote.borrower, CompanyCreditor(quote.lender), debt, terms.security, context.today);
		AddDebtEvent(settlement, {DebtEventKind::Pledged, quote.borrower, quote.lender, Lender::End, lien, env.GetAssets().GetValue(terms.security), terms.security});
	}
	AppendBankSettlement(settlement, banks.Rate(quote.borrower, this->GetAccountsAfter(quote.borrower, env, settlement), context, CreditReviewKind::Borrowing));
	return settlement;
}

/**
 * Check declining (by the addressee) or withdrawing (by the proposer) an offer or a request.
 * @param by The acting company.
 * @param offer The offer.
 * @param action CompanyLoanAction::Decline or CompanyLoanAction::Withdraw.
 * @param context The date.
 * @return DebtRefusal::None, or why not.
 */
DebtRefusal DebtMarket::QuoteLoanAnswer(CompanyID by, uint32_t offer, CompanyLoanAction action, const CreditContext &context) const
{
	switch (action) {
		case CompanyLoanAction::Decline: return ToDebtRefusal(this->offers.CheckAnswer(offer, by, context.today));
		case CompanyLoanAction::Withdraw: return ToDebtRefusal(this->offers.CheckWithdraw(offer, by));
		default: return DebtRefusal::InvalidAction;
	}
}

/**
 * Decline or withdraw an offer or a request.
 * @param by The acting company.
 * @param offer The offer.
 * @param action CompanyLoanAction::Decline or CompanyLoanAction::Withdraw.
 * @param context The date.
 * @return The settlement (an event); empty when refused.
 */
DebtSettlement DebtMarket::AnswerLoan(CompanyID by, uint32_t offer, CompanyLoanAction action, const CreditContext &context)
{
	DebtSettlement settlement;
	if (this->QuoteLoanAnswer(by, offer, action, context) != DebtRefusal::None) return settlement;
	const Offer<LoanProposal> proposal = this->offers.Take(offer);
	const CompanyID other = by == proposal.from ? proposal.to : proposal.from;
	AddDebtEvent(settlement, {action == CompanyLoanAction::Decline ? DebtEventKind::OfferDeclined : DebtEventKind::OfferWithdrawn, by, other, Lender::End, offer, proposal.payload.terms.principal, {}});
	return settlement;
}

/**
 * Check a repayment of a loan by its borrower.
 * @param by The borrower.
 * @param loan The loan.
 * @param amount The principal to repay.
 * @param env The game.
 * @param context The date.
 * @return The quote.
 */
CompanyLoanQuote DebtMarket::QuoteLoanRepayment(CompanyID by, uint32_t loan, Money amount, const DebtEnvironment &env, const CreditContext &context) const
{
	if (!env.IsCompany(by)) return CompanyLoanQuote::Refused(DebtRefusal::InvalidCompany);
	if (env.GetCourt(by) == CourtRestriction::Proceedings) return CompanyLoanQuote::Refused(DebtRefusal::CourtOrder);
	return this->loans.QuoteRepay(by, loan, amount, env.GetAvailableCash(by), context);
}

/**
 * Repay a loan as quoted; a loan repaid in full releases its security. The interest paid joins the
 * borrower's interest record, and its arrears are brought up to date.
 * @param by The borrower.
 * @param loan The loan.
 * @param amount The principal to repay.
 * @param banks The credit market.
 * @param env The game.
 * @param context The date.
 * @return The settlement; empty when refused.
 */
DebtSettlement DebtMarket::RepayLoan(CompanyID by, uint32_t loan, Money amount, CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context)
{
	DebtSettlement settlement;
	if (!this->QuoteLoanRepayment(by, loan, amount, env, context).IsAllowed()) return settlement;
	banks.RecordInterestPaid(by, this->loans.ExecuteRepay(by, loan, amount, env.GetAvailableCash(by), context, settlement));
	this->CloseRepaidLoans(settlement);
	banks.ReviewArrears(by, this->GetAccountsAfter(by, env, settlement), context, settlement.bank);
	return settlement;
}

/* Liens. */

/**
 * Check a pledge of shares to a bank: a bank that takes pledges, shares of another company held free
 * of pledges (the same shares cannot be pledged twice), and room in the company's register.
 * @param company The pledging company.
 * @param lender The bank.
 * @param asset The shares.
 * @param banks The credit market.
 * @param env The game.
 * @param context The climate.
 * @return The quote: the shares' value, the lending value, the bank's limit afterwards.
 */
LienQuote DebtMarket::QuotePledge(CompanyID company, Lender lender, const AssetRef &asset, const CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context) const
{
	LienQuote quote;
	quote.asset = asset;
	if (!env.IsCompany(company) || !banks.HasCompany(company)) {
		quote.refusal = DebtRefusal::InvalidCompany;
		return quote;
	}
	if (GetCourt(company, banks) == CourtRestriction::Proceedings) {
		quote.refusal = DebtRefusal::CourtOrder;
		return quote;
	}
	if (!TakesPledges(lender)) {
		quote.refusal = DebtRefusal::NoPledgesTaken;
		return quote;
	}
	const PledgeableAssetClass *asset_class = env.GetAssets().Get(asset.kind);
	if (asset.quantity <= 0) {
		quote.refusal = DebtRefusal::InvalidAmount;
		return quote;
	}
	if (asset_class == nullptr || !asset_class->Exists(asset) || !asset_class->MayHold(company, asset)) {
		quote.refusal = DebtRefusal::InvalidSecurity;
		return quote;
	}
	quote.value = asset_class->GetValue(asset);
	quote.lending_value = GetCollateralLendingValue(GetLenderProfile(lender), quote.value);
	CompanyAccounts accounts = env.GetAccounts(company);
	accounts.collateral[to_underlying(lender)] += quote.lending_value;
	quote.limit_after = banks.GetFacilityTerms(company, lender, accounts, context).limit.limit;

	if (this->liens.CountOf(company) >= DEBT_MAX_LIENS_PER_COMPANY) {
		quote.refusal = DebtRefusal::TooManyLiens;
	} else if (asset.quantity > asset_class->GetHolding(company, asset) - this->liens.GetPledged(company, asset)) {
		quote.refusal = DebtRefusal::NotEnoughFreeAssets;
	}
	return quote;
}

/**
 * Pledge shares to a bank as quoted.
 * @param company The pledging company.
 * @param lender The bank.
 * @param asset The shares.
 * @param banks The credit market.
 * @param env The game.
 * @param context The climate and the date.
 * @return The settlement (an event); empty when refused.
 */
DebtSettlement DebtMarket::Pledge(CompanyID company, Lender lender, const AssetRef &asset, const CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context)
{
	DebtSettlement settlement;
	const LienQuote quote = this->QuotePledge(company, lender, asset, banks, env, context);
	if (!quote.IsAllowed()) return settlement;
	const uint32_t id = this->liens.Add(company, BankCreditor(lender), {DebtKind::BankLoan, company, lender, 0}, asset, context.today);
	AddDebtEvent(settlement, {DebtEventKind::Pledged, company, CompanyID::Invalid(), lender, id, quote.value, asset});
	return settlement;
}

/**
 * Check the release of a pledge to a bank: only a pledge to a bank (a loan from a company releases its
 * security when it is repaid), not seized, and not one the bank's loan relies on: after the release the
 * loan must be within the bank's limit, and nothing may be overdue to the bank.
 * @param company The pledging company.
 * @param lien The lien.
 * @param banks The credit market.
 * @param env The game.
 * @param context The climate.
 * @return The quote: the bank's limit afterwards.
 */
LienQuote DebtMarket::QuoteRelease(CompanyID company, uint32_t lien, const CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context) const
{
	LienQuote quote;
	const Lien *pledge = this->liens.Find(lien);
	if (pledge == nullptr || pledge->owner != company || !env.IsCompany(company) || !banks.HasCompany(company)) {
		quote.refusal = DebtRefusal::UnknownLien;
		return quote;
	}
	quote.asset = pledge->asset;
	if (GetCourt(company, banks) == CourtRestriction::Proceedings) {
		quote.refusal = DebtRefusal::CourtOrder;
		return quote;
	}
	if (pledge->creditor.kind != CreditorKind::Bank || !IsValidLender(pledge->creditor.lender)) {
		quote.refusal = DebtRefusal::NotReleasable;
		return quote;
	}
	if (pledge->state == LienState::Seized) {
		quote.refusal = DebtRefusal::LienSeized;
		return quote;
	}
	const Lender lender = pledge->creditor.lender;
	quote.value = env.GetAssets().GetValue(pledge->asset);
	quote.lending_value = GetCollateralLendingValue(GetLenderProfile(lender), quote.value);
	CompanyAccounts accounts = env.GetAccounts(company);
	accounts.collateral[to_underlying(lender)] = std::max<Money>(accounts.collateral[to_underlying(lender)] - quote.lending_value, 0);
	const BankFacilityTerms terms = banks.GetFacilityTerms(company, lender, accounts, context);
	quote.limit_after = terms.limit.limit;
	if (terms.arrears > 0 || terms.drawn > terms.limit.limit) quote.refusal = DebtRefusal::CollateralNeeded;
	return quote;
}

/**
 * Release a pledge to a bank as quoted.
 * @param company The pledging company.
 * @param lien The lien.
 * @param banks The credit market.
 * @param env The game.
 * @param context The climate.
 * @return The settlement (an event); empty when refused.
 */
DebtSettlement DebtMarket::Release(CompanyID company, uint32_t lien, const CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context)
{
	DebtSettlement settlement;
	if (!this->QuoteRelease(company, lien, banks, env, context).IsAllowed()) return settlement;
	this->RemoveLien(lien, DebtEventKind::Released, settlement);
	return settlement;
}

/**
 * Remove a lien and record why.
 * @param id The lien.
 * @param kind The event: released, lapsed.
 * @param settlement The settlement to add the event to.
 */
void DebtMarket::RemoveLien(uint32_t id, DebtEventKind kind, DebtSettlement &settlement)
{
	const Lien *lien = this->liens.Find(id);
	if (lien == nullptr) return;
	AddDebtEvent(settlement, {kind, lien->owner, GetCreditorCompany(lien->creditor), lien->creditor.lender, id, 0, lien->asset});
	this->liens.Remove(id);
}

/**
 * Cancel the auction of a seized lien, if there is one: its asset is no longer for sale.
 * @param lien The lien.
 * @param settlement The settlement to add the event to.
 */
void DebtMarket::CancelAuctionOf(const Lien &lien, DebtSettlement &settlement)
{
	if (lien.state != LienState::Seized || this->auctions.Find(lien.auction) == nullptr) return;
	const Auction auction = this->auctions.Take(lien.auction);
	AddDebtEvent(settlement, {DebtEventKind::AuctionCancelled, auction.seller, GetCreditorCompany(lien.creditor), lien.creditor.lender, auction.id, 0, auction.asset});
}

/**
 * Release every lien securing a loan between companies that ended (repaid, forgiven, written off),
 * cancelling their auctions.
 * @param loan The loan.
 * @param settlement The settlement to add events to.
 */
void DebtMarket::ReleaseLiensOnLoan(uint32_t loan, DebtSettlement &settlement)
{
	std::vector<uint32_t> ids;
	for (const Lien &lien : this->liens.liens) {
		if (lien.debt.kind == DebtKind::CompanyLoan && lien.debt.id == loan) ids.push_back(lien.id);
	}
	for (uint32_t id : ids) {
		this->CancelAuctionOf(*this->liens.Find(id), settlement);
		this->RemoveLien(id, DebtEventKind::Released, settlement);
	}
}

/**
 * Take the loans repaid in full out of the book and release their security.
 * @param settlement The settlement to add events to.
 */
void DebtMarket::CloseRepaidLoans(DebtSettlement &settlement)
{
	for (uint32_t id : this->loans.TakeRepaid()) this->ReleaseLiensOnLoan(id, settlement);
}

/* Auctions. */

/**
 * Check a bid: the protocol (open, not barred, at least the reserve), a company that may hold the
 * asset, not in arrears (a defaulter pays its creditors before it buys), with the cash.
 * @param company The bidding company.
 * @param auction The auction.
 * @param amount The bid.
 * @param banks The credit market.
 * @param env The game.
 * @param context The date.
 * @return DebtRefusal::None, or why the bid is refused.
 */
DebtRefusal DebtMarket::QuoteBid(CompanyID company, uint32_t auction, Money amount, const CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context) const
{
	if (!env.IsCompany(company)) return DebtRefusal::InvalidCompany;
	if (GetCourt(company, banks) == CourtRestriction::Proceedings) return DebtRefusal::CourtOrder;
	const DebtRefusal protocol = this->auctions.CheckBid(auction, company, amount, context.today);
	if (protocol != DebtRefusal::None) return protocol;
	const Auction &lot = *this->auctions.Find(auction);
	const PledgeableAssetClass *asset_class = env.GetAssets().Get(lot.asset.kind);
	if (asset_class == nullptr || !asset_class->MayHold(company, lot.asset)) return DebtRefusal::ExcludedBidder;
	if (this->IsInArrears(company, banks)) return DebtRefusal::InArrears;
	if (env.GetAvailableCash(company) < amount) return DebtRefusal::NotEnoughCash;
	return DebtRefusal::None;
}

/**
 * Place or change a bid as quoted.
 * @param company The bidding company.
 * @param auction The auction.
 * @param amount The bid.
 * @param banks The credit market.
 * @param env The game.
 * @param context The date.
 * @return The settlement (an event); empty when refused.
 */
DebtSettlement DebtMarket::Bid(CompanyID company, uint32_t auction, Money amount, const CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context)
{
	DebtSettlement settlement;
	if (this->QuoteBid(company, auction, amount, banks, env, context) != DebtRefusal::None) return settlement;
	this->auctions.PlaceBid(auction, company, amount, context.today);
	const Auction &lot = *this->auctions.Find(auction);
	AddDebtEvent(settlement, {DebtEventKind::BidPlaced, lot.seller, company, Lender::End, auction, amount, lot.asset});
	return settlement;
}

/**
 * Check withdrawing a bid.
 * @param company The bidding company.
 * @param auction The auction.
 * @param context The date.
 * @return DebtRefusal::None, or why not.
 */
DebtRefusal DebtMarket::QuoteWithdrawBid(CompanyID company, uint32_t auction, const CreditContext &context) const
{
	return this->auctions.CheckWithdraw(auction, company, context.today);
}

/**
 * Withdraw a bid as quoted.
 * @param company The bidding company.
 * @param auction The auction.
 * @param context The date.
 * @return The settlement (an event); empty when refused.
 */
DebtSettlement DebtMarket::WithdrawBid(CompanyID company, uint32_t auction, const CreditContext &context)
{
	DebtSettlement settlement;
	if (this->QuoteWithdrawBid(company, auction, context) != DebtRefusal::None) return settlement;
	const Auction &lot = *this->auctions.Find(auction);
	AddDebtEvent(settlement, {DebtEventKind::BidWithdrawn, lot.seller, company, Lender::End, auction, 0, lot.asset});
	this->auctions.WithdrawBid(auction, company);
	return settlement;
}

/* Periodic work. */

/** A day passes: loans between companies accrue interest on the day's balance. */
void DebtMarket::AccrueDay(const CreditMarket &banks)
{
	/* The court's stay: a borrower before the court owes what it owed when the proceedings opened. */
	CompanyMask stayed{};
	for (CompanyID company = CompanyID::Begin(); company < MAX_COMPANIES; ++company) {
		if (GetCourt(company, banks) == CourtRestriction::Proceedings) stayed.Set(company);
	}
	this->loans.AccrueDay(stayed);
}

/**
 * The monthly work for one company, on the first day of a month: its debt service in order of
 * seniority (the banks, then the bondholders, then the creditors of a restructured loan, then the
 * lending companies), each paid from what the
 * available cash leaves after the one before; then the one record of arrears is brought up to date
 * with every creditor, rates are set and lines reviewed (CreditMarket::CloseMonth()).
 * @param company The company.
 * @param accounts Its figures at the start of the work (the debt market's part included).
 * @param banks The credit market.
 * @param assets The pledgeable assets.
 * @param context The climate (already the new month's), the date and the calendar.
 * @param days_in_month Days of the month that ended.
 * @param new_quarter Whether a quarter begins.
 * @return The cash flows and the events.
 */
DebtSettlement DebtMarket::RunMonth(CompanyID company, CompanyAccounts accounts, CreditMarket &banks, const PledgeAssets &assets, const CreditContext &context, uint days_in_month, bool new_quarter)
{
	DebtSettlement settlement;
	if (!banks.HasCompany(company)) return settlement;
	/*
	 * The court's stay: while a company is before the court (restructuring proceedings, liquidation) no
	 * creditor collects or charges anything on its own; nothing accrues and nothing falls due. Its claims
	 * stand as they were at the opening, so the settlement the court showed is the settlement it makes.
	 */
	if (GetCourt(company, banks) == CourtRestriction::Proceedings) return settlement;
	banks.ServiceMonth(company, accounts, days_in_month, new_quarter, settlement.bank);
	banks.RecordInterestPaid(company, this->bonds.ServiceMonth(company, accounts, context, settlement));
	banks.RecordInterestPaid(company, this->restructured.ServiceMonth(company, accounts, context, settlement));
	banks.RecordInterestPaid(company, this->loans.ServiceMonth(company, accounts, context, days_in_month, settlement));
	this->CloseRepaidLoans(settlement);
	this->restructured.TakeRepaid();
	this->FillAccounts(company, accounts, banks, assets);
	this->CollectTrivialArrears(company, accounts, banks, assets, context, settlement);
	banks.CloseMonth(company, accounts, context, settlement.bank);
	return settlement;
}

/**
 * Collect a company's trivial overdue amounts in the month its arrears would turn into a default: when
 * everything overdue to banks, bondholders and companies together is at most the materiality threshold
 * (GetMaterialArrearsThreshold()), it is paid in full and the Crown Savings Bank advances what the cash
 * does not cover, as it advances upstream's interest. A few pounds overdue are no default. An overdraft
 * beyond the Crown's headroom stays arrears to the Crown; while trivial it never reaches the default
 * either (CreditMarket::UpdateArrears()). In earlier months arrears are arrears, whatever their size.
 * @param company The company.
 * @param accounts Its figures after the month's service; the payments are taken off them.
 * @param banks The credit market.
 * @param assets The classes of pledgeable assets.
 * @param context The date and the calendar.
 * @param settlement The settlement to add the payments to.
 */
void DebtMarket::CollectTrivialArrears(CompanyID company, CompanyAccounts &accounts, CreditMarket &banks, const PledgeAssets &assets, const CreditContext &context, DebtSettlement &settlement)
{
	const CreditRecord &record = banks.Get(company).record;
	if (!record.in_arrears || record.arrears_months + 1 < CREDIT_DEFAULT_GRACE_MONTHS) return;
	const Money overdue = banks.GetArrears(company) + this->GetArrears(company);
	if (overdue <= 0 || overdue > GetMaterialArrearsThreshold(accounts)) return;
	Money collected = 0;
	for (const DebtClaim &claim : this->GetClaims(company, accounts.crown_loan, banks, assets, context)) {
		if (claim.overdue <= 0) continue;
		if (claim.debt.kind == DebtKind::BankLoan && !IsValidLender(claim.debt.lender)) continue;
		if (claim.debt.kind == DebtKind::BankLoan && GetLenderProfile(claim.debt.lender).charges_into_overdraft) continue;
		const Money paid = this->Recover({claim.debt, claim.creditor}, claim.overdue, banks, settlement);
		ApplyCashToCompanyAccounts(accounts, -paid);
		collected += paid;
	}
	this->CloseRepaidLoans(settlement);
	this->restructured.TakeRepaid();
	this->FillAccounts(company, accounts, banks, assets);
	if (collected > 0) AddDebtEvent(settlement, {DebtEventKind::OverdueCollected, company, CompanyID::Invalid(), Lender::End, 0, collected, {}});
}

/**
 * Seize every pledged asset whose debt is in default beyond its grace (IsDueForSeizure()), in the
 * order of the liens. Runs after every company's month, so the records of arrears are up to date.
 * @param banks The credit market.
 * @param env The game.
 * @param context The date and the calendar.
 * @return The settlement.
 */
DebtSettlement DebtMarket::SeizeDefaulted(CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context)
{
	DebtSettlement settlement;
	std::vector<uint32_t> due;
	for (const Lien &lien : this->liens.liens) {
		if (this->IsDueForSeizure(lien, banks)) due.push_back(lien.id);
	}
	for (uint32_t id : due) this->SeizeLien(id, banks, env, context, settlement);
	return settlement;
}

/**
 * Seize a pledged asset. A lending company that chose to keep collateral takes as much of it as is
 * worth what is owed (at the settled price; rounded up to whole units), the debt falls by that value
 * and the rest is released; otherwise the asset is auctioned, its proceeds to pay the debt.
 * @param id The lien.
 * @param banks The credit market.
 * @param env The game.
 * @param context The date and the calendar.
 * @param settlement The settlement to add to.
 */
void DebtMarket::SeizeLien(uint32_t id, CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context, DebtSettlement &settlement)
{
	const Lien lien = *this->liens.Find(id);
	const PledgeableAssetClass *asset_class = env.GetAssets().Get(lien.asset.kind);
	if (asset_class == nullptr || !asset_class->Exists(lien.asset) || asset_class->GetHolding(lien.owner, lien.asset) < lien.asset.quantity) {
		this->RemoveLien(id, DebtEventKind::LienLapsed, settlement);
		return;
	}
	const Money owed = this->GetOwed(lien.debt, banks);
	const CompanyID lender = GetCreditorCompany(lien.creditor);
	AddDebtEvent(settlement, {DebtEventKind::Seized, lien.owner, lender, lien.creditor.lender, id, owed, lien.asset});

	const CompanyLoan *loan = lien.debt.kind == DebtKind::CompanyLoan ? this->loans.Find(lien.debt.id) : nullptr;
	if (loan != nullptr && loan->keep_collateral && env.IsCompany(loan->lender) && asset_class->MayHold(loan->lender, lien.asset)) {
		AssetRef kept = lien.asset;
		kept.quantity = std::min(lien.asset.quantity, asset_class->GetQuantityWorth(lien.asset, owed));
		this->liens.Remove(id);
		if (kept.quantity > 0) {
			const Money value = asset_class->GetValue(kept);
			settlement.transfers.push_back({kept, lien.owner, loan->lender});
			this->loans.ReduceByCollateral(loan->id, value);
			AddDebtEvent(settlement, {DebtEventKind::CollateralKept, lien.owner, lender, Lender::End, lien.debt.id, value, kept});
		}
		if (kept.quantity < lien.asset.quantity) {
			AssetRef rest = lien.asset;
			rest.quantity -= kept.quantity;
			AddDebtEvent(settlement, {DebtEventKind::Released, lien.owner, lender, Lender::End, id, 0, rest});
		}
		this->CloseRepaidLoans(settlement);
		banks.ReviewArrears(lien.owner, this->GetAccountsAfter(lien.owner, env, settlement), context, settlement.bank);
		return;
	}

	assert(context.month_start != nullptr);
	const Money reserve = GetAuctionReserve(asset_class->GetValue(lien.asset));
	const uint32_t auction = this->auctions.Open(AuctionReason::Seizure, lien.asset, lien.owner, id, {{lien.debt, lien.creditor}}, reserve, context.today, context.month_start(context.today, AUCTION_OPEN_MONTHS));
	Lien &seized = *this->liens.FindMutable(id);
	seized.state = LienState::Seized;
	seized.auction = auction;
	AddDebtEvent(settlement, {DebtEventKind::AuctionOpened, lien.owner, lender, lien.creditor.lender, auction, reserve, lien.asset});
}

/**
 * Pay a claim from the proceeds of a sale: the seller, who received them, pays the creditor.
 * @param claim The claim.
 * @param amount What the proceeds bring for it.
 * @param banks The credit market.
 * @param settlement The settlement to add the payment to.
 * @return What was paid.
 */
Money DebtMarket::Recover(const AuctionClaim &claim, Money amount, CreditMarket &banks, DebtSettlement &settlement)
{
	switch (claim.debt.kind) {
		case DebtKind::BankLoan: {
			if (!banks.HasCompany(claim.debt.debtor) || !IsValidLender(claim.debt.lender)) return 0;
			const BankSettlement recovery = banks.Recover(claim.debt.debtor, claim.debt.lender, amount);
			Money paid = 0;
			for (const BankCashFlow &flow : recovery.flows) paid -= flow.amount;
			AppendBankSettlement(settlement, recovery);
			return paid;
		}
		case DebtKind::Bond: return this->bonds.Recover(claim.debt.id, amount, settlement);
		case DebtKind::CompanyLoan: return this->loans.Recover(claim.debt.id, amount, settlement);
		case DebtKind::Restructured: return this->restructured.Recover(claim.debt.id, claim.creditor, amount, settlement);
		default: return 0;
	}
}

/**
 * End a claim because an insolvency court settled it: what was not paid, converted into shares or
 * termed out is lost to the creditor. A bank's facility ends (the Crown Savings Bank's principal is
 * upstream's loan: the court settles it), a bond is taken off the book, a loan between companies ends
 * and its liens are released, a creditor's share of a restructured loan ends.
 * @param debt The debt.
 * @param creditor The creditor (a restructured loan has several).
 * @param banks The credit market.
 * @param settlement The settlement to add the event to.
 * @return What was owed and is now lost (or replaced by what the court gave instead).
 */
Money DebtMarket::EndClaim(const DebtRef &debt, const Creditor &creditor, CreditMarket &banks, DebtSettlement &settlement)
{
	Money owed = 0;
	switch (debt.kind) {
		case DebtKind::BankLoan: owed = banks.EndFacility(debt.debtor, debt.lender); break;
		case DebtKind::Bond: owed = this->bonds.Remove(debt.id); break;
		case DebtKind::CompanyLoan: {
			const CompanyLoan *loan = this->loans.Find(debt.id);
			if (loan == nullptr) break;
			owed = loan->principal;
			this->loans.ReduceByCollateral(debt.id, owed);
			this->CloseRepaidLoans(settlement);
			break;
		}
		case DebtKind::Restructured: owed = this->restructured.EndShare(debt.id, creditor); break;
		default: break;
	}
	AddDebtEvent(settlement, {DebtEventKind::ClaimSettled, debt.debtor, GetCreditorCompany(creditor), creditor.lender, debt.id, owed, {}});
	return owed;
}

/**
 * Seize every asset a company has pledged at once: its insolvency proceedings opened, so every secured
 * creditor is satisfied from its collateral before the court settles the rest (a lending company that
 * chose to keep collateral takes shares worth what is owed, the rest is auctioned).
 * @param owner The company.
 * @param banks The credit market.
 * @param env The game.
 * @param context The date and the calendar.
 * @param settlement The settlement to add to.
 */
void DebtMarket::SeizeAllLiens(CompanyID owner, CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context, DebtSettlement &settlement)
{
	std::vector<uint32_t> pledged;
	for (const Lien &lien : this->liens.liens) {
		if (lien.owner == owner && lien.state == LienState::Pledged) pledged.push_back(lien.id);
	}
	for (uint32_t id : pledged) {
		if (this->liens.Find(id) != nullptr) this->SeizeLien(id, banks, env, context, settlement);
	}
}

/**
 * A company ceases to exist (liquidation, or removal) while others owe it money: its loans to other
 * companies and its shares in restructured loans pass to the public, which pays the company what they
 * are worth to it (the borrower's grade discounts them, their collateral backs them) and goes on
 * collecting them; their liens pass to the public too (it auctions collateral, it keeps none). The
 * borrowers keep owing: a lender's end forgives nothing.
 * @param lender The company.
 * @param banks The credit market (the borrowers' grades).
 * @param assets The pledgeable assets (the collateral's value).
 * @param settlement The settlement to add the payments and events to.
 */
void DebtMarket::SellReceivables(CompanyID lender, const CreditMarket &banks, const PledgeAssets &assets, DebtSettlement &settlement)
{
	const Creditor public_creditor{CreditorKind::Public, Lender::End, CompanyID::Invalid()};
	std::vector<std::pair<uint32_t, Money>> prices;
	for (const CompanyLoan &loan : this->loans.loans) {
		if (loan.lender == lender) prices.emplace_back(loan.id, this->GetLoanValue(loan, banks, assets));
	}
	for (const auto &[id, principal] : this->loans.SellLender(lender)) {
		Money price = 0;
		for (const auto &[loan, value] : prices) {
			if (loan == id) price = value;
		}
		for (Lien &lien : this->liens.liens) {
			if (lien.debt.kind == DebtKind::CompanyLoan && lien.debt.id == id) lien.creditor = public_creditor;
		}
		for (Auction &auction : this->auctions.auctions) {
			for (AuctionClaim &claim : auction.claims) {
				if (claim.debt.kind == DebtKind::CompanyLoan && claim.debt.id == id) claim.creditor = public_creditor;
			}
		}
		AddDebtFlow(settlement, DebtParty::Public, CompanyID::Invalid(), LedgerCategory::End, -price);
		AddDebtFlow(settlement, DebtParty::Company, lender, LedgerCategory::Liquidation, price);
		AddDebtEvent(settlement, {DebtEventKind::LoanSold, lender, CompanyID::Invalid(), Lender::End, id, price, {}});
	}
	for (const auto &[id, owed] : this->restructured.SellCreditor(lender)) {
		const RestructuredLoan *loan = this->restructured.Find(id);
		const Money price = GetCompanyLoanValue(owed, GetDebtorRecovery(loan != nullptr ? loan->debtor : CompanyID::Invalid(), banks), 0);
		AddDebtFlow(settlement, DebtParty::Public, CompanyID::Invalid(), LedgerCategory::End, -price);
		AddDebtFlow(settlement, DebtParty::Company, lender, LedgerCategory::Liquidation, price);
		AddDebtEvent(settlement, {DebtEventKind::LoanSold, lender, CompanyID::Invalid(), Lender::End, id, price, {}});
	}
}

/**
 * End a lien: its asset is no longer security (a court paid the debt from the sale of the whole
 * company, whose buyer takes the asset). A running auction of it is cancelled.
 * @param id The lien.
 * @param settlement The settlement to add the events to.
 */
void DebtMarket::EndLien(uint32_t id, DebtSettlement &settlement)
{
	const Lien *lien = this->liens.Find(id);
	if (lien == nullptr) return;
	this->CancelAuctionOf(*lien, settlement);
	this->RemoveLien(id, DebtEventKind::Released, settlement);
}

/**
 * Pay the dividend on seized shares to the creditor that seized them: while the auction runs the
 * shares are still the defaulter's, but what they earn belongs to the debt they secure. The holder,
 * who received the dividend with its others, pays it on, up to what is owed.
 * @param issuer The company whose dividend was paid.
 * @param dividend The dividend per share.
 * @param banks The credit market.
 * @return The settlement (the payments and an event per lien).
 */
DebtSettlement DebtMarket::ApplySeizedDividends(CompanyID issuer, SharePrice dividend, CreditMarket &banks)
{
	DebtSettlement settlement;
	if (dividend <= 0) return settlement;
	std::vector<uint32_t> seized;
	for (const Lien &lien : this->liens.liens) {
		if (lien.state == LienState::Seized && lien.asset.kind == AssetKind::Shares && lien.asset.issuer == issuer) seized.push_back(lien.id);
	}
	for (uint32_t id : seized) {
		const Lien lien = *this->liens.Find(id);
		const Money amount = std::min(GetSharesValue(ShareCount{lien.asset.quantity}, dividend, Rounding::Down), this->GetOwed(lien.debt, banks));
		if (amount <= 0) continue;
		const Money paid = this->Recover({lien.debt, lien.creditor}, amount, banks, settlement);
		if (paid > 0) AddDebtEvent(settlement, {DebtEventKind::DividendToCreditor, lien.owner, GetCreditorCompany(lien.creditor), lien.creditor.lender, id, paid, lien.asset});
	}
	this->CloseRepaidLoans(settlement);
	return settlement;
}

/* Restructured loans. */

/**
 * Check an early repayment of a restructured loan by its debtor.
 * @param company The debtor.
 * @param loan The loan.
 * @param amount What it repays.
 * @param banks The credit market (the court order).
 * @param env The game.
 * @return The quote.
 */
RestructuredLoanQuote DebtMarket::QuoteRestructuredRepayment(CompanyID company, uint32_t loan, Money amount, const CreditMarket &banks, const DebtEnvironment &env) const
{
	if (!env.IsCompany(company)) return RestructuredLoanQuote::Refused(DebtRefusal::InvalidCompany);
	if (GetCourt(company, banks) == CourtRestriction::Proceedings) return RestructuredLoanQuote::Refused(DebtRefusal::CourtOrder);
	return this->restructured.QuoteRepay(company, loan, amount, env.GetAvailableCash(company));
}

/**
 * Repay a restructured loan early as quoted; the arrears are brought up to date.
 * @param company The debtor.
 * @param loan The loan.
 * @param amount What it repays.
 * @param banks The credit market.
 * @param env The game.
 * @param context The date.
 * @return The settlement; empty when refused.
 */
DebtSettlement DebtMarket::RepayRestructured(CompanyID company, uint32_t loan, Money amount, CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context)
{
	DebtSettlement settlement;
	if (!this->QuoteRestructuredRepayment(company, loan, amount, banks, env).IsAllowed()) return settlement;
	this->restructured.ExecuteRepay(company, loan, amount, env.GetAvailableCash(company), settlement);
	this->restructured.TakeRepaid();
	banks.ReviewArrears(company, this->GetAccountsAfter(company, env, settlement), context, settlement.bank);
	return settlement;
}

/**
 * Close an auction: the best bid whose bidder may hold the asset, is not in arrears and can pay now
 * wins at its bid; without one the public buys at the reserve. The buyer pays, the auctioneer keeps
 * the fee, the asset passes to the buyer, the seller receives the rest and pays the claims from it in
 * order, each up to what is owed; the seller keeps any surplus. Then the seller's arrears are brought
 * up to date. An auction whose asset no longer exists (its issuer merged or closed) is cancelled.
 * @param id The auction.
 * @param banks The credit market.
 * @param env The game.
 * @param context The date.
 * @param committed When several auctions close in one settlement that is applied only afterwards (the
 *                  court's), what each company has already won in it: its cash counts less that much, so
 *                  nobody wins two lots with the cash for one (M2 engineering review). The winner's price
 *                  is added. Nullptr when every settlement is applied before the next auction closes.
 * @return The settlement.
 */
DebtSettlement DebtMarket::CloseAuction(uint32_t id, CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context, CompanyMoney *committed)
{
	DebtSettlement settlement;
	if (this->auctions.Find(id) == nullptr) return settlement;
	const Auction auction = this->auctions.Take(id);
	const PledgeableAssetClass *asset_class = env.GetAssets().Get(auction.asset.kind);
	const bool available = asset_class != nullptr && asset_class->Exists(auction.asset) && env.IsCompany(auction.seller) && asset_class->GetHolding(auction.seller, auction.asset) >= auction.asset.quantity;
	if (!available) {
		this->auctions.RecordResult(auction, CompanyID::Invalid(), 0, true, context.today);
		AddDebtEvent(settlement, {DebtEventKind::AuctionCancelled, auction.seller, CompanyID::Invalid(), Lender::End, id, 0, auction.asset});
		if (auction.lien != 0) this->RemoveLien(auction.lien, DebtEventKind::LienLapsed, settlement);
		return settlement;
	}

	CompanyID winner = CompanyID::Invalid();
	Money price = auction.reserve;
	for (const AuctionBid &bid : RankAuctionBids(auction.bids)) {
		if (!env.IsCompany(bid.bidder) || AuctionHouse::IsExcluded(auction, bid.bidder) || !asset_class->MayHold(bid.bidder, auction.asset)) continue;
		const Money cash = env.GetAvailableCash(bid.bidder) - (committed != nullptr ? (*committed)[bid.bidder] : Money{0});
		if (bid.amount < auction.reserve || this->IsInArrears(bid.bidder, banks) || cash < bid.amount) continue;
		winner = bid.bidder;
		price = bid.amount;
		break;
	}
	const AuctionOutcome outcome = GetAuctionOutcome(winner, price);
	this->auctions.RecordResult(auction, winner, outcome.price, false, context.today);
	if (winner != CompanyID::Invalid()) {
		AddDebtFlow(settlement, DebtParty::Company, winner, LedgerCategory::Auctions, -outcome.price);
		if (committed != nullptr) (*committed)[winner] += outcome.price;
	} else {
		AddDebtFlow(settlement, DebtParty::Public, CompanyID::Invalid(), LedgerCategory::End, -outcome.price);
	}
	AddDebtFlow(settlement, DebtParty::Fees, CompanyID::Invalid(), LedgerCategory::End, outcome.fee);
	AddDebtFlow(settlement, DebtParty::Company, auction.seller, LedgerCategory::Auctions, outcome.net);
	settlement.transfers.push_back({auction.asset, auction.seller, winner});
	AddDebtEvent(settlement, {winner != CompanyID::Invalid() ? DebtEventKind::AuctionAwarded : DebtEventKind::SoldToPublic, auction.seller, winner, Lender::End, id, outcome.price, auction.asset});

	std::vector<Money> owed;
	for (const AuctionClaim &claim : auction.claims) owed.push_back(this->GetOwed(claim.debt, banks));
	const std::vector<Money> shares = DistributeAuctionProceeds(outcome.net, owed);
	for (size_t i = 0; i < auction.claims.size(); i++) {
		if (shares[i] <= 0) continue;
		const Money paid = this->Recover(auction.claims[i], shares[i], banks, settlement);
		AddDebtEvent(settlement, {DebtEventKind::ProceedsPaid, auction.seller, GetCreditorCompany(auction.claims[i].creditor), auction.claims[i].creditor.lender, id, paid, {}});
	}
	if (auction.lien != 0) this->liens.Remove(auction.lien);
	this->CloseRepaidLoans(settlement);
	banks.ReviewArrears(auction.seller, this->GetAccountsAfter(auction.seller, env, settlement), context, settlement.bank);
	return settlement;
}

/**
 * Let every offer and request that nobody answered in time lapse.
 * @param context The date.
 * @return The settlement (an event per offer).
 */
DebtSettlement DebtMarket::LapseOffers(const CreditContext &context)
{
	DebtSettlement settlement;
	for (const Offer<LoanProposal> &offer : this->offers.TakeLapsed(context.today)) {
		AddDebtEvent(settlement, {DebtEventKind::OfferLapsed, offer.from, offer.to, Lender::End, offer.id, offer.payload.terms.principal, {}});
	}
	return settlement;
}

/* Companies merging and ending. */

/**
 * The shares of a company were bought out in a merger: every holder was paid the merger price for
 * them, pledged shares included. The proceeds of pledged shares pay the debt they secured (up to what
 * is owed; the holder keeps the rest), their liens end and their auctions are cancelled.
 * @param issuer The company merged.
 * @param price What every share was paid.
 * @param banks The credit market.
 * @param env The game (the holders' cash already includes the payout).
 * @param context The date.
 * @return The settlement.
 */
DebtSettlement DebtMarket::SettleBoughtOutShares(CompanyID issuer, SharePrice price, CreditMarket &banks, const DebtEnvironment &env, const CreditContext &context)
{
	DebtSettlement settlement;
	std::vector<CompanyID> holders;
	for (uint32_t id : this->liens.WithAsset(AssetKind::Shares, issuer)) {
		const Lien lien = *this->liens.Find(id);
		this->CancelAuctionOf(lien, settlement);
		const Money proceeds = GetSharesValue(ShareCount{lien.asset.quantity}, price, Rounding::Down);
		const Money due = std::min(proceeds, this->GetOwed(lien.debt, banks));
		if (due > 0) {
			const Money paid = this->Recover({lien.debt, lien.creditor}, due, banks, settlement);
			AddDebtEvent(settlement, {DebtEventKind::ProceedsPaid, lien.owner, GetCreditorCompany(lien.creditor), lien.creditor.lender, id, paid, lien.asset});
		}
		this->RemoveLien(id, DebtEventKind::Released, settlement);
		if (std::ranges::find(holders, lien.owner) == holders.end()) holders.push_back(lien.owner);
	}
	this->CloseRepaidLoans(settlement);
	std::ranges::sort(holders);
	for (CompanyID holder : holders) {
		if (env.IsCompany(holder)) banks.ReviewArrears(holder, this->GetAccountsAfter(holder, env, settlement), context, settlement.bank);
	}
	return settlement;
}

/**
 * Pledge shares a tender offer bought to the bank that financed the offer, at its close: the bank lent
 * against them while the offer was open (CompanyAccounts::committed_collateral), so the pledge is part of
 * the financing and not limited by the number of liens a company may give.
 * @param company The bidder.
 * @param lender The bank that financed the offer.
 * @param asset The shares bought.
 * @param context The date.
 * @param settlement The settlement to add the event to.
 * @return The lien; zero when nothing was pledged.
 */
uint32_t DebtMarket::PledgeAcquired(CompanyID company, Lender lender, const AssetRef &asset, const CreditContext &context, DebtSettlement &settlement)
{
	if (!TakesPledges(lender) || asset.quantity <= 0) return 0;
	const uint32_t id = this->liens.Add(company, {CreditorKind::Bank, lender, CompanyID::Invalid()}, {DebtKind::BankLoan, company, lender, 0}, asset, context.today);
	AddDebtEvent(settlement, {DebtEventKind::Pledged, company, CompanyID::Invalid(), lender, id, 0, asset});
	return id;
}

/**
 * Get what a merger does with the target's shares the acquirer pledged: they cease to exist, so their
 * liens end. A bank's lien ends against a repayment of whatever its loan exceeds the bank's limit for the
 * merged company (its own and the target's assets, earnings and debts together, without the cancelled
 * shares): the target's assets now stand behind the loan, and the bank is never left unsecured beyond
 * what it would lend the merged company anyway. A lending company agreed to those shares as security, and
 * a seized pledge is being sold: the merger then waits until the loan is repaid or the auction is over.
 * @param acquirer The acquirer.
 * @param target The target.
 * @param merged The merged company's figures without the debt market's part (CombineMergerAccounts()).
 * @param banks The credit market.
 * @param assets The classes of pledgeable assets.
 * @param context The climate and the date.
 * @return The terms; no liens and no repayments when the acquirer pledged none of the target's shares.
 */
MergerPledgeTerms DebtMarket::GetMergerPledgeTerms(CompanyID acquirer, CompanyID target, const CompanyAccounts &merged, const CreditMarket &banks, const PledgeAssets &assets, const CreditContext &context) const
{
	MergerPledgeTerms terms;
	std::array<bool, LENDER_COUNT> secured{};
	for (const Lien &lien : this->liens.liens) {
		if (lien.owner != acquirer || lien.asset.kind != AssetKind::Shares || lien.asset.issuer != target) continue;
		if (lien.state != LienState::Pledged) {
			terms.refusal = DebtRefusal::LienSeized;
		} else if (lien.creditor.kind != CreditorKind::Bank || !IsValidLender(lien.creditor.lender)) {
			terms.refusal = DebtRefusal::NotReleasable;
		} else {
			secured[to_underlying(lien.creditor.lender)] = true;
		}
		terms.liens.push_back(lien.id);
		terms.shares += ShareCount{lien.asset.quantity};
	}
	if (terms.liens.empty() || terms.refusal != DebtRefusal::None) return terms;

	/* The merged company: both companies' debts and liens with the acquirer, without the cancelled shares. */
	CreditMarket banks_after = banks;
	DebtMarket after = *this;
	if (banks_after.HasCompany(target)) banks_after.TransferDebts(target, acquirer);
	after.TransferCompany(target, acquirer);
	for (uint32_t id : terms.liens) after.liens.Remove(id);
	CompanyAccounts accounts = merged;
	after.FillAccounts(acquirer, accounts, banks_after, assets);
	for (Lender lender = Lender::CrownSavings; lender != Lender::End; lender = static_cast<Lender>(to_underlying(lender) + 1)) {
		if (!secured[to_underlying(lender)]) continue;
		const BankFacilityTerms facility = banks_after.GetFacilityTerms(acquirer, lender, accounts, context);
		const Money excess = std::clamp<Money>(facility.drawn - facility.limit.limit, 0, facility.drawn);
		terms.repayments[to_underlying(lender)] = excess;
		terms.total += excess;
	}
	return terms;
}

/**
 * End the liens on a merged target's shares, before the merger cancels the shares, and repay each bank
 * what the terms say (GetMergerPledgeTerms()) out of the acquirer's cash.
 * @param acquirer The acquirer.
 * @param target The target.
 * @param terms The terms, which the merger's quote checked.
 * @param banks The credit market.
 * @return The settlement: the repayments and the liens' ends.
 */
DebtSettlement DebtMarket::ReleaseMergerPledges(CompanyID acquirer, CompanyID target, const MergerPledgeTerms &terms, CreditMarket &banks)
{
	DebtSettlement settlement;
	if (terms.refusal != DebtRefusal::None) return settlement;
	for (Lender lender = Lender::CrownSavings; lender != Lender::End; lender = static_cast<Lender>(to_underlying(lender) + 1)) {
		const Money amount = terms.repayments[to_underlying(lender)];
		if (amount <= 0 || !TakesPledges(lender)) continue;
		this->Recover({{DebtKind::BankLoan, acquirer, lender, 0}, {CreditorKind::Bank, lender, CompanyID::Invalid()}}, amount, banks, settlement);
	}
	for (uint32_t id : terms.liens) {
		const Lien *lien = this->liens.Find(id);
		if (lien == nullptr || lien->owner != acquirer || lien->asset.issuer != target) continue;
		this->RemoveLien(id, DebtEventKind::LienLapsed, settlement);
	}
	return settlement;
}

/**
 * A company merges into another through the stock exchange: the acquirer takes over every bond, every
 * loan (made and taken), every lien (given and held) and its place in every auction. A loan between
 * the two ends; a lien on the acquirer's own shares lapses (the merger cancelled them); offers made or
 * received by the absorbed company are void. The banks' facilities move separately (CreditMarket::TransferDebts()).
 * @param from The absorbed company.
 * @param to The acquirer.
 * @return The settlement (events).
 */
DebtSettlement DebtMarket::TransferCompany(CompanyID from, CompanyID to)
{
	DebtSettlement settlement;
	if (from == to) return settlement;
	this->bonds.TransferIssuer(from, to);
	this->restructured.ReplaceDebtor(from, to);
	this->restructured.ReplaceCreditor(from, to, settlement);
	for (Lien &lien : this->liens.liens) {
		if (lien.owner == from) lien.owner = to;
		if (lien.debt.debtor == from) lien.debt.debtor = to;
		if (lien.creditor.kind == CreditorKind::Company && lien.creditor.company == from) lien.creditor.company = to;
	}
	for (uint32_t id : this->loans.ReplaceCompany(from, to, false, settlement)) this->ReleaseLiensOnLoan(id, settlement);
	std::vector<uint32_t> lapsed;
	for (const Lien &lien : this->liens.liens) {
		if (lien.asset.issuer == lien.owner || (lien.creditor.kind == CreditorKind::Company && lien.creditor.company == lien.owner)) lapsed.push_back(lien.id);
	}
	for (uint32_t id : lapsed) {
		this->CancelAuctionOf(*this->liens.Find(id), settlement);
		this->RemoveLien(id, DebtEventKind::LienLapsed, settlement);
	}
	this->auctions.ReplaceCompany(from, to);
	for (const Offer<LoanProposal> &offer : this->offers.TakeInvolving(from)) {
		AddDebtEvent(settlement, {DebtEventKind::OfferVoid, offer.from, offer.to, Lender::End, offer.id, offer.payload.terms.principal, {}});
	}
	return settlement;
}

/**
 * A company ceases to exist: deleted (no successor), or sold in a bankruptcy sale (the buyer is its
 * successor, which took over its shareholdings and takes over the loans it made). While banking is on
 * the insolvency court has settled its claims and sold its assets before (a dissolution or a sale pays
 * the creditors in order of seniority), so this is the safety net for what is left. Its debts to
 * bondholders and companies (and its restructured loans) are written off; first every company that lent
 * to it against collateral takes shares worth what is owed (they are still held by the company, or by
 * the buyer). Pledges to banks lapse with the banks' written-off debts. Liens on its own shares lapse
 * (they are written off), and their auctions are cancelled; offers made or received are void; its bids
 * end. Without a successor the loans it made, and its shares in restructured loans, pass to the public:
 * the borrowers keep owing.
 * @param company The company.
 * @param successor The buyer of a bankruptcy sale, or CompanyID::Invalid() for a deletion.
 * @param banks The credit market.
 * @param assets The pledgeable assets.
 * @return The settlement (events and the collateral's transfers).
 */
DebtSettlement DebtMarket::RemoveCompany(CompanyID company, CompanyID successor, const CreditMarket &banks, const PledgeAssets &assets)
{
	DebtSettlement settlement;
	const CompanyID holder = successor != CompanyID::Invalid() ? successor : company;
	for (const Offer<LoanProposal> &offer : this->offers.TakeInvolving(company)) {
		AddDebtEvent(settlement, {DebtEventKind::OfferVoid, offer.from, offer.to, Lender::End, offer.id, offer.payload.terms.principal, {}});
	}
	this->auctions.DropBidder(company);

	for (uint32_t id : this->liens.WithAsset(AssetKind::Shares, company)) {
		this->CancelAuctionOf(*this->liens.Find(id), settlement);
		this->RemoveLien(id, DebtEventKind::LienLapsed, settlement);
	}

	std::vector<uint32_t> owned;
	for (const Lien &lien : this->liens.liens) {
		if (lien.owner == company) owned.push_back(lien.id);
	}
	for (uint32_t id : owned) {
		const Lien lien = *this->liens.Find(id);
		this->CancelAuctionOf(lien, settlement);
		const PledgeableAssetClass *asset_class = assets.Get(lien.asset.kind);
		const CompanyID lender = GetCreditorCompany(lien.creditor);
		if (lender != CompanyID::Invalid() && lender != holder && asset_class != nullptr && asset_class->Exists(lien.asset) && asset_class->MayHold(lender, lien.asset)) {
			AssetRef kept = lien.asset;
			kept.quantity = std::min({lien.asset.quantity, asset_class->GetQuantityWorth(lien.asset, this->GetOwed(lien.debt, banks)), asset_class->GetHolding(holder, lien.asset)});
			if (kept.quantity > 0) {
				const Money value = asset_class->GetValue(kept);
				settlement.transfers.push_back({kept, holder, lender});
				this->loans.ReduceByCollateral(lien.debt.id, value);
				AddDebtEvent(settlement, {DebtEventKind::CollateralKept, company, lender, Lender::End, lien.debt.id, value, kept});
			}
		}
		this->RemoveLien(id, DebtEventKind::LienLapsed, settlement);
	}

	this->bonds.WriteOff(company, settlement);
	this->loans.WriteOffBorrower(company, settlement);
	this->restructured.WriteOffDebtor(company, settlement);
	if (successor != CompanyID::Invalid()) {
		for (Lien &lien : this->liens.liens) {
			if (lien.creditor.kind == CreditorKind::Company && lien.creditor.company == company) lien.creditor.company = successor;
		}
		for (uint32_t id : this->loans.ReplaceCompany(company, successor, true, settlement)) this->ReleaseLiensOnLoan(id, settlement);
		this->restructured.ReplaceCreditor(company, successor, settlement);
		this->auctions.ReplaceCompany(company, successor);
	} else {
		/* Nobody takes over what it lent: the public does, and the borrowers keep owing. The insolvency
		 * court's dissolution sold them for its estate before (CorporateOnCompanyDissolving()); a company
		 * removed without one (banking off at the time, a damaged savegame) gets nothing for them. */
		DebtSettlement sale;
		this->SellReceivables(company, banks, assets, sale);
		for (const DebtEvent &event : sale.events) AddDebtEvent(settlement, event);
	}
	/* Auctions of liens that ended above. */
	std::vector<uint32_t> orphaned;
	for (const Auction &auction : this->auctions.auctions) {
		if (auction.lien != 0 && this->liens.Find(auction.lien) == nullptr) orphaned.push_back(auction.id);
	}
	for (uint32_t id : orphaned) {
		const Auction auction = this->auctions.Take(id);
		AddDebtEvent(settlement, {DebtEventKind::AuctionCancelled, auction.seller, CompanyID::Invalid(), Lender::End, id, 0, auction.asset});
	}
	return settlement;
}

/**
 * Check every invariant of the debt market: each model's own, every lien securing a debt that exists
 * and held by its creditor, every seized lien with its auction and every auction with its lien.
 * @return A description of the first broken invariant, or std::nullopt.
 */
std::optional<std::string> DebtMarket::FindInconsistency() const
{
	if (auto problem = this->bonds.FindInconsistency(); problem.has_value()) return problem;
	if (auto problem = this->loans.FindInconsistency(); problem.has_value()) return problem;
	if (auto problem = this->offers.FindInconsistency(); problem.has_value()) return problem;
	if (auto problem = this->liens.FindInconsistency(); problem.has_value()) return problem;
	if (auto problem = this->auctions.FindInconsistency(); problem.has_value()) return problem;
	if (auto problem = this->restructured.FindInconsistency(); problem.has_value()) return problem;
	for (const Lien &lien : this->liens.liens) {
		if (lien.debt.kind == DebtKind::CompanyLoan) {
			const CompanyLoan *loan = this->loans.Find(lien.debt.id);
			if (loan == nullptr) return fmt::format("lien {}: secures loan {}, which does not exist", lien.id, lien.debt.id);
			const bool creditor_matches = loan->IsHeldByPublic() ? lien.creditor.kind == CreditorKind::Public : (lien.creditor.kind == CreditorKind::Company && lien.creditor.company == loan->lender);
			if (loan->borrower != lien.owner || !creditor_matches) return fmt::format("lien {}: parties differ from loan {}", lien.id, loan->id);
		} else if (lien.debt.kind == DebtKind::BankLoan) {
			if (lien.creditor.kind != CreditorKind::Bank || lien.creditor.lender != lien.debt.lender || !IsValidLender(lien.debt.lender)) return fmt::format("lien {}: bank differs", lien.id);
		} else {
			return fmt::format("lien {}: secures a debt that cannot be secured", lien.id);
		}
		if (lien.state == LienState::Seized) {
			const Auction *auction = this->auctions.Find(lien.auction);
			if (auction == nullptr || auction->lien != lien.id) return fmt::format("lien {}: seized without its auction", lien.id);
		}
	}
	for (const Auction &auction : this->auctions.auctions) {
		if (auction.lien == 0) continue;
		const Lien *lien = this->liens.Find(auction.lien);
		if (lien == nullptr || lien->state != LienState::Seized || lien->auction != auction.id) return fmt::format("auction {}: its lien is not seized for it", auction.id);
	}
	return std::nullopt;
}
