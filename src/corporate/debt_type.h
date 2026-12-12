/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file debt_type.h The vocabulary every debt instrument shares: creditors, references to debts and
 * to assets, refusals, cash flows, events and the claims on a company.
 *
 * The instruments besides the banks' facilities (bonds, loans between companies), the security
 * interests that back them (liens) and the sale of seized assets (auctions) each have their own
 * types and model; the debt market (debt_market.h) ties them to the banks' credit market, which
 * keeps the one balance sheet, the one rating and the one record of arrears of every company.
 */

#ifndef DEBT_TYPE_H
#define DEBT_TYPE_H

#include "bank_type.h"

/** Number of the first bond, loan, offer, lien or auction; zero means none. Numbers are never reused. */
static constexpr uint32_t DEBT_FIRST_ID = 1;

/** Who a debt is owed to, or who receives the proceeds of a sale. */
enum class CreditorKind : uint8_t {
	Bank, ///< One of the banks (#Lender).
	Company, ///< Another company.
	Public, ///< The investing public (bondholders), outside the game economy.

	End, ///< End marker.
};

/** A creditor. */
struct Creditor {
	CreditorKind kind = CreditorKind::End; ///< What kind of creditor.
	Lender lender = Lender::End; ///< The bank, for CreditorKind::Bank.
	CompanyID company = CompanyID::Invalid(); ///< The company, for CreditorKind::Company.

	/**
	 * Compare two creditors field by field.
	 * @param other The creditor to compare with.
	 * @return True when both are the same creditor.
	 */
	bool operator==(const Creditor &other) const = default;
};

/** A debt of a company: a bank facility, a bond or a loan from a company. */
struct DebtRef {
	DebtKind kind = DebtKind::End; ///< What kind of debt.
	CompanyID debtor = CompanyID::Invalid(); ///< Who owes it.
	Lender lender = Lender::End; ///< The bank, for DebtKind::BankLoan.
	uint32_t id = 0; ///< The bond or the loan, for DebtKind::Bond and DebtKind::CompanyLoan.

	/**
	 * Compare two references field by field.
	 * @param other The reference to compare with.
	 * @return True when both name the same debt.
	 */
	bool operator==(const DebtRef &other) const = default;
};

/**
 * Classes of assets that can be pledged and auctioned. The numeric values are saved: append only.
 * A new class (industries, in M3) implements #PledgeableAssetClass (pledge_asset.h).
 */
enum class AssetKind : uint8_t {
	Shares, ///< Shares of a company held by another company.

	End, ///< End marker.
};

/** An amount of an asset: so many shares of an issuer (M3: an industry). */
struct AssetRef {
	AssetKind kind = AssetKind::End; ///< The class; AssetKind::End for none (an unsecured loan).
	CompanyID issuer = CompanyID::Invalid(); ///< AssetKind::Shares: the company whose shares they are.
	int64_t quantity = 0; ///< AssetKind::Shares: the number of shares.

	/**
	 * Check whether this names an asset at all.
	 * @return False for "no asset" (an unsecured loan).
	 */
	constexpr bool IsValid() const { return this->kind != AssetKind::End; }

	/**
	 * Compare two references field by field.
	 * @param other The reference to compare with.
	 * @return True when both name the same amount of the same asset.
	 */
	bool operator==(const AssetRef &other) const = default;
};

/**
 * Why an action on a bond, a loan between companies, an offer, a lien or an auction is refused.
 * Every query that checks such an action returns one; the commands turn it into an error.
 */
enum class DebtRefusal : uint8_t {
	None, ///< The action is allowed.
	BankingDisabled, ///< Banking (or the corporate layer) is switched off: none of these instruments exist.
	CompanyLoansDisabled, ///< Loans between companies are switched off in this game.
	InvalidCompany, ///< A company involved does not exist.
	InvalidAction, ///< Unknown action.
	InvalidAmount, ///< The amount is zero, negative or otherwise impossible.
	InvalidTerm, ///< The term is not one on offer.
	InvalidRate, ///< The rate is outside what a loan between companies may carry.
	OwnCompany, ///< A company cannot lend to or bid against itself.
	NotListed, ///< Only listed companies issue bonds.
	GradeTooLow, ///< The credit rating is below what the instrument needs.
	InArrears, ///< The company is in arrears with a creditor.
	AboveLeverageCap, ///< The total debt would exceed what the instrument allows.
	BelowMinimum, ///< The amount is below the smallest the instrument accepts.
	TooManyBonds, ///< The company has as many bonds outstanding as allowed.
	UnknownBond, ///< No such bond of the company.
	NotEnoughCash, ///< The company does not have the cash.
	TooMuchCash, ///< The company's cash would overflow.
	TooManyOffers, ///< The company has as many open offers as allowed.
	UnknownOffer, ///< No such open offer.
	NotAddressee, ///< Only the company an offer is addressed to may answer it.
	NotProposer, ///< Only the company that made an offer may withdraw it.
	OfferExpired, ///< The offer has lapsed.
	TermsChanged, ///< The terms given do not match the offer: what was seen is not what is on offer.
	BorrowerDowngraded, ///< The borrower's rating fell since the offer was made; the lender's terms no longer stand.
	RateBelowBase, ///< The base rate rose above the offered rate since the offer was made.
	UnknownLoan, ///< No such loan.
	NotBorrower, ///< Only the borrower may repay a loan.
	NothingToRepay, ///< Nothing is owed.
	RepayTooMuch, ///< Less is owed than that.
	InvalidSecurity, ///< The asset offered as security cannot be pledged (or kept) here.
	NotEnoughFreeAssets, ///< The company does not hold that much of the asset free of pledges.
	NoPledgesTaken, ///< The bank does not lend against pledged assets.
	TooManyLiens, ///< The company has pledged as many assets as allowed.
	UnknownLien, ///< No such lien of the company.
	NotReleasable, ///< The lien secures a loan from a company: it ends only when the loan is repaid.
	LienSeized, ///< The asset has been seized and is being sold.
	CollateralNeeded, ///< The bank's loan relies on the collateral: releasing it would leave the loan above the bank's limit.
	UnknownAuction, ///< No such auction is open.
	AuctionClosed, ///< The auction has closed.
	BelowReserve, ///< The bid is below the auction's reserve.
	ExcludedBidder, ///< The company may not bid in this auction (the seller, a creditor, or the issuer of the shares).
	NoBid, ///< The company has no bid in this auction.
	CourtOrder, ///< An insolvency court order forbids it (proceedings: nothing; probation: no new unsecured borrowing).
	UnknownRestructuredLoan, ///< No such term loan of a restructuring owed by the company.

	End, ///< End marker.
};

/** Who takes part in a cash flow of the debt instruments. */
enum class DebtParty : uint8_t {
	Company, ///< A company's cash, booked through the corporate ledger.
	Bank, ///< A bank, outside the game economy.
	Public, ///< The investing public (bondholders, buyers of seized assets), outside the game economy.
	Fees, ///< Underwriters and auctioneers: fees leave the game economy.
};

/** One movement of money caused by a debt instrument. The amounts of one settlement sum to zero (with the banks' own flows). */
struct DebtCashFlow {
	DebtParty party = DebtParty::Company; ///< Who receives (positive amount) or pays (negative amount).
	CompanyID company = CompanyID::Invalid(); ///< The company, for DebtParty::Company.
	LedgerCategory category = LedgerCategory::End; ///< Ledger category, for DebtParty::Company.
	Money amount = 0; ///< Positive when the party receives money.
};

/** An asset changing hands: from one company to another, or to the public. */
struct AssetTransfer {
	AssetRef asset{}; ///< What moves.
	CompanyID from = CompanyID::Invalid(); ///< Who gives it up.
	CompanyID to = CompanyID::Invalid(); ///< Who receives it; invalid for the public.
};

/** What happened to a debt instrument. */
enum class DebtEventKind : uint8_t {
	BondIssued, ///< A bond was sold to the public.
	CouponPaid, ///< A bond's coupon was paid.
	BondRepaid, ///< A bond was repaid at maturity.
	BondRedeemed, ///< A bond was redeemed early.
	PaymentMissed, ///< A coupon, a bond's principal, a loan's interest or principal was not paid when due.
	OverdueCollected, ///< Overdue amounts were paid.
	LoanOffered, ///< A company offered another a loan.
	LoanRequested, ///< A company asked another for a loan.
	OfferAccepted, ///< An offer was accepted.
	LoanMade, ///< A loan between companies was made.
	OfferDeclined, ///< An offer was declined.
	OfferWithdrawn, ///< An offer was withdrawn by its proposer.
	OfferLapsed, ///< An offer was not answered in time.
	OfferVoid, ///< An offer ended because a party ceased to exist or merged.
	LoanInterestPaid, ///< A month's interest on a loan between companies was paid.
	LoanRepaid, ///< A loan between companies was (partly) repaid.
	LoanMatured, ///< A loan between companies was repaid in full at maturity.
	DebtWrittenOff, ///< A debt was lost because its debtor ceased to exist.
	LoanForgiven, ///< A loan was lost because its lender ceased to exist, or merged with the borrower.
	Pledged, ///< An asset was pledged.
	Released, ///< A pledge ended.
	Seized, ///< A creditor seized a pledged asset.
	CollateralKept, ///< A lending company kept seized shares instead of selling them.
	AuctionOpened, ///< An auction opened.
	BidPlaced, ///< A company bid (or raised its bid).
	BidWithdrawn, ///< A company withdrew its bid.
	AuctionAwarded, ///< An auction was won.
	SoldToPublic, ///< An auction without a valid bid sold the asset to the public.
	AuctionCancelled, ///< An auction ended without a sale: the asset ceased to exist.
	LienLapsed, ///< A pledge ended because its asset ceased to exist.
	ProceedsPaid, ///< A sale's proceeds paid a creditor.
	RestructuredLoanMade, ///< A restructuring turned claims into a term loan.
	RestructuredLoanPaid, ///< An installment (or part of one) of a restructured loan was paid.
	RestructuredLoanRepaid, ///< A restructured loan was repaid early (in part or in full).
	ClaimSettled, ///< An insolvency court ended a claim: what was not paid, converted or termed out is lost.
	LoanSold, ///< A loan (or a share in a restructured loan) passed to the public because its lender ceased to exist; the lender's estate received its value.
	DividendToCreditor, ///< The dividend on seized shares went to the creditor that seized them.

	End, ///< End marker.
};

/** One event of the debt instruments, for the log and the newspaper. */
struct DebtEvent {
	DebtEventKind kind = DebtEventKind::End; ///< What happened.
	CompanyID company = CompanyID::Invalid(); ///< The company concerned: the debtor, the proposer, the pledgor, the seller.
	CompanyID other = CompanyID::Invalid(); ///< The other company: the lender, the addressee, the bidder, the winner; invalid if none.
	Lender lender = Lender::End; ///< The bank concerned, if any.
	uint32_t id = 0; ///< The bond, offer, loan, lien or auction.
	Money amount = 0; ///< The money concerned.
	AssetRef asset{}; ///< The asset concerned, if any.
};

/** Everything an operation of the debt market changed outside its own state. */
struct DebtSettlement {
	BankSettlement bank{}; ///< Cash flows and events of the banks (their monthly work, recoveries for them, rating reviews).
	std::vector<DebtCashFlow> flows{}; ///< Cash flows of the other instruments, in order.
	std::vector<AssetTransfer> transfers{}; ///< Assets that change hands; the caller moves them (pledge_asset.h).
	std::vector<DebtEvent> events{}; ///< Events to log and announce, in order.
};

/**
 * Add a cash flow to a settlement; nothing is added for zero.
 * @param settlement The settlement.
 * @param party Who receives or pays.
 * @param company The company, for DebtParty::Company.
 * @param category The ledger category, for DebtParty::Company.
 * @param amount Positive when the party receives money.
 */
inline void AddDebtFlow(DebtSettlement &settlement, DebtParty party, CompanyID company, LedgerCategory category, Money amount)
{
	if (amount == 0) return;
	settlement.flows.push_back({party, company, category, amount});
}

/**
 * Add an event to a settlement.
 * @param settlement The settlement.
 * @param event The event.
 */
inline void AddDebtEvent(DebtSettlement &settlement, const DebtEvent &event)
{
	settlement.events.push_back(event);
}

/**
 * Change a company's figures by a payment, so the next step of the same operation sees it.
 * @param accounts The figures.
 * @param amount Positive when the company receives money.
 */
inline void ApplyCashToCompanyAccounts(CompanyAccounts &accounts, Money amount)
{
	accounts.cash += amount;
	accounts.available_cash += amount;
}

/**
 * Seniority of a claim on a company: the order its creditors are paid in when the cash does not
 * cover every creditor (monthly collection, and later the insolvency ladder).
 */
enum class DebtSeniority : uint8_t {
	Secured, ///< Backed by a pledged asset: paid from the asset's sale first, up to its value.
	Senior, ///< Unsecured, paid first: the banks, then the bondholders.
	Junior, ///< Unsecured loans from companies: paid after the banks and the bondholders.

	End, ///< End marker.
};

/** One claim on a company, with everything an insolvency procedure needs to rank and settle it. */
struct DebtClaim {
	DebtRef debt{}; ///< The debt.
	Creditor creditor{}; ///< Who is owed.
	DebtSeniority seniority = DebtSeniority::Senior; ///< Rank of the unsecured part (the secured part is ranked by its liens).
	Money principal = 0; ///< What is owed, unpaid interest added.
	Money overdue = 0; ///< The part that is overdue.
	BasisPoints rate{0}; ///< Interest per year.
	TimerGameEconomy::Date next_payment{}; ///< When the next payment falls due (the first of a month); meaningful while #next_payment_amount is not zero.
	Money next_payment_amount = 0; ///< What falls due then (interest, coupon, principal).
	TimerGameEconomy::Date maturity{}; ///< When the principal falls due; zero for a revolving bank facility without a deadline.
	std::vector<uint32_t> liens{}; ///< The liens securing it.
	Money collateral_value = 0; ///< What the pledged assets are worth now.
	bool in_default = false; ///< Whether it is overdue beyond the grace period.
};

/**
 * What a merger does with the target's shares the acquirer pledged (DebtMarket::GetMergerPledgeTerms()):
 * the shares cease to exist, so the liens end, and each bank that held them is repaid whatever its loan
 * exceeds the bank's limit for the merged company, whose assets and earnings now stand behind the loan.
 */
struct MergerPledgeTerms {
	DebtRefusal refusal = DebtRefusal::None; ///< Why the merger cannot settle the pledges: a lending company holds them (DebtRefusal::NotReleasable: it is repaid first) or a bank seized them (DebtRefusal::LienSeized).
	std::vector<uint32_t> liens{}; ///< The liens that end with the merger.
	std::array<Money, LENDER_COUNT> repayments{}; ///< What each bank is repaid with the merger.
	Money total = 0; ///< The sum of the repayments.
	ShareCount shares{0}; ///< The pledged shares that cease to exist.
};

#endif /* DEBT_TYPE_H */
