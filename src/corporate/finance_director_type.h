/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file finance_director_type.h Types of the finance director: personalities, the snapshot a
 * director decides on, and the actions it decides to take.
 *
 * Script AIs know nothing of the corporate layer, so every AI company gets a built-in finance
 * director. Once a month a pure decision function (finance_director_calc.h) looks at a
 * #DirectorSnapshot of the company and the markets, asks the #DirectorMarkets for every price and
 * every preview, and returns #DirectorAction%s; the shell (finance_director.cpp) executes them
 * through the same commands a player uses.
 */

#ifndef FINANCE_DIRECTOR_TYPE_H
#define FINANCE_DIRECTOR_TYPE_H

#include "bond_balance.h"
#include "climate_type.h"
#include "debt_func.h"
#include "insolvency_type.h"
#include "stock_type.h"
#include "tender_func.h"

/** The character of a finance director. Saved: append only. */
enum class DirectorPersonality : uint8_t {
	Conservative, ///< Lists late and small, never gives up control, pays high and steady dividends, carries little debt, lends its cash to sound rivals, never raids, defends early.
	Opportunist, ///< Times the market and the cycle: lists, issues and borrows while money and shares are cheap to raise, pays down late in a boom, raids bargains only when directors are aggressive.
	Raider, ///< Lists at once and big, runs on debt, builds stakes and launches tender offers for companies whose founders gave up control, lends to weak rivals to win them.

	End, ///< End marker; number of personalities.
};

/** Number of personalities. */
static constexpr size_t DIRECTOR_PERSONALITY_COUNT = to_underlying(DirectorPersonality::End);

/** How readily finance directors raid: the values of the setting corporate.ai_finance_aggression. Append only. */
enum class DirectorAggression : uint8_t {
	Passive, ///< Never prey on anyone (no raids, tender offers, purchases of companies or loans to win a rival); directors still list, borrow, lend, invest and defend.
	Normal, ///< Raiders take over companies, AI or human, whose founders hold less than half of the shares.
	Aggressive, ///< Raids start on dearer targets and commit more of the cash; opportunists raid bargains too.

	End, ///< End marker; number of levels.
};

/** Number of aggression levels. */
static constexpr size_t DIRECTOR_AGGRESSION_COUNT = to_underlying(DirectorAggression::End);

/** How a director goes about listing its company. */
enum class DirectorListingStyle : uint8_t {
	WhenCalm, ///< Lists when it needs capital, or once it has waited a while and the economy is not in a slump.
	WhenSharesAreDear, ///< Lists when it needs capital or when the market pays a high multiple.
	AtOnce, ///< Lists as soon as the exchange allows it.
};

/** Whether and what a director raids. */
enum class DirectorRaidStyle : uint8_t {
	Never, ///< Never builds a stake towards control.
	Bargains, ///< Raids only targets trading well below fair value, and only when directors are aggressive.
	Vulnerable, ///< Raids any affordable company whose founder holds less than half.
};

/** How dangerous the largest holding of another company in a director's company is. Ordered: a larger value is a larger threat. */
enum class DirectorThreat : uint8_t {
	None, ///< No other company holds a disclosed stake (5 %).
	Watch, ///< A disclosed stake, but either below 10 % or unable to win control: the founder and the other holders keep half.
	Contested, ///< A stake of at least 10 % whose holder could buy control from the public float.
	Serious, ///< A stake of at least 25 % whose holder could buy control from the public float.
	Critical, ///< The holder could complete control within a few months (a tender offer that may succeed), or holds it already.

	End, ///< End marker; in a profile: never.
};

/** What a director does: one command. The numeric values are not saved. */
enum class DirectorActionKind : uint8_t {
	Ipo, ///< List the company (#StockCapitalAction::Ipo).
	Issue, ///< Follow-on issue (#StockCapitalAction::Issue).
	Buyback, ///< Buy back own shares (#StockCapitalAction::Buyback).
	InjectFortune, ///< Founder capital injection (#StockCapitalAction::InjectFortune).
	SetDividend, ///< Set the quarterly dividend (#StockCapitalAction::SetDividend).
	Buy, ///< Buy shares of another company (#StockTradeAction::Buy).
	Sell, ///< Sell shares of another company (#StockTradeAction::Sell).
	Merge, ///< Merge a controlled company (#StockControlAction::Merge).
	Draw, ///< Borrow from a bank (#BankAction::Draw): DirectorAction::lender, DirectorAction::amount.
	Repay, ///< Repay a bank (#BankAction::Repay): DirectorAction::lender, DirectorAction::amount.
	IssueBond, ///< Sell a bond (#BondAction::Issue): DirectorAction::subject = the term in years, DirectorAction::amount = the face value.
	RedeemBond, ///< Redeem a bond early (#BondAction::Redeem): DirectorAction::subject = the bond.
	OfferLoan, ///< Offer a company a loan (#CompanyLoanAction::Offer): DirectorAction::other = the borrower, DirectorAction::terms.
	RequestLoan, ///< Ask a company for a loan (#CompanyLoanAction::Request): DirectorAction::other = the lender, DirectorAction::terms.
	AcceptLoan, ///< Accept an offer or a request (#CompanyLoanAction::Accept): DirectorAction::subject = the offer, DirectorAction::terms as seen.
	DeclineLoan, ///< Decline an offer or a request (#CompanyLoanAction::Decline): DirectorAction::subject = the offer.
	RepayLoan, ///< Repay a loan from a company (#CompanyLoanAction::Repay): DirectorAction::subject = the loan, DirectorAction::amount.
	Pledge, ///< Pledge shares to a bank (#CollateralAction::Pledge): DirectorAction::lender, DirectorAction::other = the issuer, DirectorAction::amount = shares.
	Release, ///< End a pledge to a bank (#CollateralAction::Release): DirectorAction::subject = the lien.
	Bid, ///< Bid in an auction (#CollateralAction::Bid): DirectorAction::subject = the auction, DirectorAction::amount = the bid.
	LaunchTender, ///< Launch a tender offer (#TenderAction::Launch): DirectorAction::other = the target, price, amount = shares sought, condition, lender and borrow.
	RaiseTender, ///< Raise an offer (#TenderAction::Raise): DirectorAction::subject = the offer, price, amount = shares sought, condition, lender and borrow.
	WithdrawTender, ///< Withdraw an outbid offer (#TenderAction::Withdraw): DirectorAction::subject = the offer.
	TenderShares, ///< Tender shares to an offer (#TenderAction::Tender): DirectorAction::subject = the offer, DirectorAction::amount = shares in all.
	File, ///< File for restructuring (#InsolvencyAction::File).
	RepayRestructured, ///< Repay a restructured loan early (#InsolvencyAction::RepayRestructured): DirectorAction::subject = the loan, DirectorAction::amount.
	BuyCompany, ///< Buy a company in liquidation as a whole (upstream's #CMD_BUY_COMPANY): DirectorAction::other = the company.

	End, ///< End marker.
};

/** Why a director takes an action. Each reason names one rule of a module of the director (finance_director_*.cpp). */
enum class DirectorReason : uint8_t {
	ListForCapital, ///< Listing: the company has borrowed most of what it can and has no spare cash.
	ListWhileSharesAreDear, ///< Listing: the market pays a high multiple.
	ListAtOnce, ///< Listing: a raider lists as soon as it may.
	ListWhenCalm, ///< Listing: eligible for a while, and the economy is not in a slump.
	ListAfterWaiting, ///< Listing: eligible so long that the director stops waiting for better conditions.
	IssueForCapital, ///< Issue: short of cash, and the shares trade at a fair price.
	IssueWhileSharesAreDear, ///< Issue: an opportunist sells equity while the market pays a high multiple.
	DividendStart, ///< Dividend: the first dividend, or one resumed after a pause.
	DividendRaise, ///< Dividend: earnings and cash allow a higher dividend.
	DividendTrim, ///< Dividend: earnings no longer cover the dividend.
	DividendCutCashTight, ///< Dividend: the payout would eat into the cash the business needs.
	DividendCutProfits, ///< Dividend: the retained earnings no longer cover a quarter of it, or the company is in arrears with a bank; cut before it is missed.
	DividendDefence, ///< Dividend: raised to make a threatening stake dearer to complete.
	BuybackDefence, ///< Buyback: lifts the founder's stake against a threatening holder.
	InjectDefence, ///< Injection: the founder's fortune buys back control against a threatening holder.
	BuyOutlook, ///< Buy: an investment in a rival whose dividend and fading news promise clearly more than the fees.
	BuyTowardsControl, ///< Buy: a raid; the stake grows towards control of the target.
	BuyToehold, ///< Buy: a raid's first stage; a stake from which a tender offer may be launched, or that waits for the founder to dilute.
	SellOvervalued, ///< Sell: the holding trades well above fair value.
	SellOutlook, ///< Sell: the holding's outlook turned negative, after the minimum holding period.
	SellForCash, ///< Sell: the company is short of cash.
	SellWeakIssuer, ///< Sell: a conservative leaves an issuer that stopped paying or makes losses.
	MergeControlled, ///< Merge: the director controls the target and can pay the buy-out and carry its debts.

	/* Capital structure (finance_director_capital.cpp). */
	BorrowForBusiness, ///< Draw: the transport business has spent its cash and its Crown loan, earns more than the debt costs, and the debt stays within the director's view of what is healthy.
	BorrowForDeal, ///< Draw: pays for a deal (a merger, a company for sale) that the cash alone does not cover.
	BorrowToMeetDue, ///< Draw: a cheaper bank pays a debt that falls due (a called loan, a cut line, a maturity).
	RepayIdleCash, ///< Repay: cash piled up beyond what the business uses; the dearest debt goes first.
	RepayDeleverage, ///< Repay: the debt is above the director's view of what is healthy at this point of the cycle (late in a boom, before the squeeze).
	RepayCovenant, ///< Repay: Meridian Capital's covenants are close to breaking; the loan is cut before it is called.
	RepayDue, ///< Repay: a debt falls due soon (a called loan, the excess over a cut line).
	RepayRefinanced, ///< Repay: a cheaper loan from a company refinances the bank debt.
	IssueBondForBusiness, ///< Bond: long fixed-rate money for the business, cheaper than the banks while rates are low.
	IssueBondToTermOut, ///< Bond: bank debt is replaced by a long fixed-rate bond while rates are low.
	IssueBondToRefinance, ///< Bond: a bond nearing maturity is refinanced in good time, or a dear one while rates are lower.
	RedeemRefinanced, ///< Redeem: the bond is repaid early with the proceeds of a new one.
	RedeemIdleCash, ///< Redeem: cash piled up and the bond is the dearest debt left.
	PledgeForLimit, ///< Pledge: free shareholdings raise a bank's limit that a borrowing need exceeds.
	ReleaseUnneeded, ///< Release: the bank's loan no longer needs the pledge.

	/* Lending (finance_director_lending.cpp). */
	OfferToRival, ///< Offer: idle cash lent to a sound rival that has used its own credit, cheaper than its bank.
	OfferToWeakRival, ///< Offer: a raider lends to a weak rival; a default would turn the claim into its shares.
	OfferSecured, ///< Offer: idle cash lent to a rival rated below the lender's grade against shares it holds, auctioned on a default.
	AskForLoan, ///< Request: the banks lend no more or only dearly; a cash-rich rival is asked.
	AskForDealLoan, ///< Request: a raid's toehold costs more than the raid's own money; a cash-rich rival is asked for the rest.
	AcceptRequest, ///< Accept a request as the lender: a sound borrower, a rate that pays, within the lending budget.
	AcceptOffer, ///< Accept an offer as the borrower: needed money, cheaper than the banks, no risk to control.
	DeclineUnneeded, ///< Decline an offer: the company does not need the money.
	DeclineTooDear, ///< Decline an offer: the banks lend for less.
	DeclineControlRisk, ///< Decline an offer: the lender holds a stake, and a default would hand it control.
	DeclineUnsound, ///< Decline a request: the borrower is not creditworthy enough for the rate, or the security is too thin.
	DeclineNoBudget, ///< Decline a request: the cash is not spare, or the director does not lend.
	DeclineRefused, ///< Decline: the system would refuse the acceptance (lapsed terms, the borrower downgraded, the base rate above the rate).
	RepayCompanyLoan, ///< Repay a loan from a company early: cash piled up and it is the dearest debt left.

	/* Takeovers (finance_director_takeover.cpp). */
	TenderForControl, ///< Launch: control is in reach through an offer the bankers expect to succeed, at a price below what the target is worth to the bidder.
	TenderContest, ///< Launch a rival offer: a company in play is worth more to the director than the best offer.
	TenderRaise, ///< Raise: outbid, or the chance of success too low, and the target still worth more than the step.
	TenderWithdraw, ///< Withdraw: outbid, and the target is not worth the step.
	TenderSharesToOffer, ///< Tender: the offer pays well over what the shares are worth, and the company does not contend.
	BidForStake, ///< Bid: an auction lot adds to a raid's stake.
	BidAsInvestment, ///< Bid: an auction lot of a sound issuer, below its market value.
	BuyCompanyForSale, ///< Buy a company in liquidation: its business earns money and the price is affordable.

	/* Distress (finance_director_distress.cpp). */
	CureArrears, ///< Draw the Crown loan or repay overdue amounts: the arrears are cured before anything else.
	SellToCureArrears, ///< Sell: shareholdings pay the arrears.
	InjectToCureArrears, ///< Injection: the founder's fortune pays the arrears.
	FileForRestructuring, ///< File: the arrears are out of reach (the default is near), or the restructuring preview is better than the default.
	RepayRestructuredEarly, ///< Repay a restructured loan early: cash piled up on probation.

	End, ///< End marker.
};

/** One action a director decided to take. Which fields an action uses is documented with its #DirectorActionKind. */
struct DirectorAction {
	DirectorActionKind kind = DirectorActionKind::End; ///< The command.
	DirectorReason reason = DirectorReason::End; ///< The rule that chose it.
	CompanyID other = CompanyID::Invalid(); ///< The issuer of a trade, the target of a merger or an offer, the holder a defence answers, the counterparty of a loan, the issuer of pledged shares; otherwise invalid.
	int64_t amount = 0; ///< The command's amount: shares (IPO, issue, buyback, trades, pledges, offers), money (injection, draw, repay, bond, bid) or #SharePrice units per share (dividend); unused for a merger.
	SharePrice price{0}; ///< Expected price per share; for a dividend the dividend per share it replaces; for a tender offer its price.
	Money cash = 0; ///< Expected change of the company's cash: negative when it spends. For a dividend: minus one quarter's payout.
	BasisPoints detail{0}; ///< The figure behind the reason, for the log: a gap to fair value, a stake, a payout ratio, a rate, a debt ratio, a chance.
	Lender lender = Lender::End; ///< The bank of a draw, a repayment, a pledge or a tender offer's financing.
	uint32_t subject = 0; ///< The bond's term in years (issue) or the bond, the offer, the loan, the lien, the auction, the tender offer or the restructured loan.
	CompanyLoanTerms terms{}; ///< A loan's terms (offer, request, acceptance as seen).
	BasisPoints condition{0}; ///< A tender offer's condition.
	Money borrow = 0; ///< A tender offer's financing drawn from #lender; for a raid's purchase, the cash at hand it uses beyond the raid's own money (debt kept for the deal instead of repaid).
	bool funded_by_previous = false; ///< It spends what the action before it raises (a redemption paid by a new bond, a repayment by a new draw or loan): skipped when that one was not executed.
};

/** A number of months per company, indexed by the company. */
using CompanyMonths = TypedIndexContainer<std::array<uint8_t, MAX_COMPANIES>, CompanyID>;

/** What a director remembers from month to month. Saved with the director's state. */
struct DirectorMemory {
	CompanyID raid_target = CompanyID::Invalid(); ///< The company whose control the director is buying towards; invalid when it is not raiding.
	uint8_t months_eligible = 0; ///< Months the company could have listed but has not (saturating).
	uint8_t months_since_dividend_cut = UINT8_MAX; ///< Months since the director last cut the dividend (saturating).
	uint8_t months_since_defence = UINT8_MAX; ///< Months since the director last answered a threat with a dividend rise (saturating).
	CompanyMonths months_held{}; ///< Per other company: months since the director last bought its shares while it holds them (saturating); 0 when it holds none.
	uint8_t months_since_borrowing = UINT8_MAX; ///< Months since the director last borrowed for the business (saturating): the business gets time to use a tranche before the next.
	uint8_t months_since_bond = UINT8_MAX; ///< Months since the director last sold a bond (saturating).
	uint8_t months_since_deal = UINT8_MAX; ///< Months since the director last launched a tender offer or bought a company (saturating): a deal is digested before the next.
	uint8_t months_since_loan_offer = UINT8_MAX; ///< Months since the director last offered or asked for a loan (saturating).
	CompanyID loan_offer_to = CompanyID::Invalid(); ///< The company the director last offered a loan to or asked for one; it has answered and is not asked again for a while.

	/**
	 * Compare two memories field by field.
	 * @param other The memory to compare with.
	 * @return True when both are identical.
	 */
	constexpr bool operator==(const DirectorMemory &other) const = default;
};

/** The finance director of one company: its personality and what it remembers. */
struct DirectorState {
	DirectorPersonality personality = DirectorPersonality::Conservative; ///< Drawn when the company is founded.
	DirectorMemory memory{}; ///< Memory between monthly reviews.
};

/** The director's own company, as the director sees it in a monthly review. */
struct DirectorOwnCompany {
	CompanyID id = CompanyID::Invalid(); ///< The company.
	Money cash = 0; ///< Cash at hand (not counting infinite money), escrow included.
	Money escrow = 0; ///< Cash held in escrow for the company's open tender offers: nothing may spend it.
	Money loan = 0; ///< Total debt: every bank's loan (GetCompanyTotalDebt()), upstream's included, bonds and loans from companies.
	Money max_loan = 0; ///< Upstream's maximum loan (the Crown Savings Bank's limit), which sizes the reserve.
	Money arrears = 0; ///< What is overdue to any creditor; the creditors collect it from the cash as it comes in.
	Money quarterly_costs = 0; ///< Operating costs (running costs, property maintenance, interest) per quarter, averaged over the last year; positive.
	uint8_t quarters = 0; ///< Complete quarters of accounts.
	Money annual_earnings = 0; ///< Trailing earnings as the exchange values them; may be negative.
	Money retained_earnings = 0; ///< Profits since founding less dividends paid: dividends are paid out of them only.
	bool listed = false; ///< Whether the company is listed.
	SharePrice price{0}; ///< Settled price (the private value per share while unlisted).
	SharePrice fair_value{0}; ///< The exchange's fair value per share.
	BasisPoints sentiment{0}; ///< The market's sentiment on the company: the settled price is the fair value times (1 + sentiment).
	ShareCount total_shares{0}; ///< Shares outstanding.
	ShareCount founder_shares{0}; ///< Shares of the founder.
	ShareCount public_float{0}; ///< Shares held by the public.
	std::array<ShareCount, MAX_COMPANIES> held_by{}; ///< Shares of this company held by each other company, by CompanyID::base().
	SharePrice dividend_per_share{0}; ///< Declared quarterly dividend per share.
	Money fortune = 0; ///< The founder's banked fortune.
	StockRange ipo_range{}; ///< Share counts an IPO accepts now; empty when the company may not list.
	StockRange issue_range{}; ///< Share counts a follow-on issue accepts now.
	StockRange buyback_range{}; ///< Share counts a buyback accepts now (float, monthly volume, cash).
	StockRange injection_range{}; ///< Amounts of money a founder injection accepts now.
	StockRange dividend_range{}; ///< Dividends per share the exchange accepts now: up to what the retained earnings pay for one quarter.
};

/** Another company, as a director sees it in a monthly review. */
struct DirectorRival {
	CompanyID id = CompanyID::Invalid(); ///< The company.
	bool human = false; ///< Whether a human plays it (it has no finance director).
	bool listed = false; ///< Whether it is listed.
	SharePrice price{0}; ///< Settled price.
	SharePrice fair_value{0}; ///< Fair value per share.
	BasisPoints sentiment{0}; ///< The market's sentiment on it.
	BasisPoints sentiment_change{0}; ///< Change of the sentiment over the last month; a director does not buy into a falling market.
	BasisPoints outlook{0}; ///< Where the exchange expects the settled price in a year if nothing changes (the fading of the sentiment).
	ShareCount total_shares{0}; ///< Shares outstanding.
	ShareCount founder_shares{0}; ///< Shares of its founder.
	ShareCount public_float{0}; ///< Shares held by the public.
	ShareCount held{0}; ///< Shares the director's company holds.
	ShareCount pledged{0}; ///< The part of #held pledged as security (or seized): it can be neither sold, tendered nor pledged again.
	Money annual_earnings = 0; ///< Trailing earnings as the exchange values them.
	BasisPoints dividend_yield{0}; ///< Annual dividend yield.
	Money cash = 0; ///< Its cash, which a merger hands to the acquirer (even when negative).
	Money loan = 0; ///< Its total debt, which a merger hands to the acquirer.
	Money max_loan = 0; ///< Its maximum Crown loan.
	Money crown_loan = 0; ///< Its Crown loan.
	Money bank_debt = 0; ///< What it owes Union Commercial and Meridian Capital: debt a cheaper loan could refinance.
	Money toehold_cost = 0; ///< What the shares missing to a toehold (#DIRECTOR_TOEHOLD_STAKE) cost, one monthly volume at a time, as the exchange estimates it; zero when held already.
	int64_t buy_max = 0; ///< Most shares the director's company may buy now (float, monthly volume, cash); 0 when none.
	int64_t sell_max = 0; ///< Most shares it may sell now (holding, monthly volume); 0 when none.
	bool merger_allowed = false; ///< Whether a merger is allowed now (control, cash, vehicle limits); only asked when the director holds more than half.
	StockRefusal merger_refusal = StockRefusal::None; ///< Why a merger is refused now, when the director holds more than half.
	Money merger_cost = 0; ///< What the merger pays the other shareholders; only asked when the director holds more than half.
	Money merger_repayment = 0; ///< What the merger repays the banks holding its shares the director pledged, on top of #merger_cost.
	Money merger_target_cash = 0; ///< The part of #merger_cost and #merger_repayment its own cash pays (the merger is one transaction, StockOrderPreview::target_cash_used); negative by its overdraft, which the acquirer's cash must cover.
	CreditGrade grade = CreditGrade::End; ///< Its credit grade.
	int64_t debt_ratio = 0; ///< Its total debt against its asset value, basis points.
	Money asset_value = 0; ///< Its asset value as the banks count it.
	BasisPoints bank_rate{0}; ///< The cheapest rate a bank other than the Crown would lend to it at now; zero when none would.
	BasisPoints debt_rate{0}; ///< The lowest rate now of the banks other than the Crown that it owes (#bank_debt); zero when it owes none.
	bool in_arrears = false; ///< Whether it is in arrears with any creditor.
	InsolvencyRung rung = InsolvencyRung::Solvent; ///< Where it stands with the insolvency court.
	bool in_play = false; ///< Whether a tender offer for it is open.
	bool cooling_off = false; ///< Whether the director's company must wait before bidding for it again (a failed offer).
	Money lent = 0; ///< What it owes the director's company on loans.
	CompanyID security_issuer = CompanyID::Invalid(); ///< Its largest holding free of pledges that is no stake to contend with (below #DIRECTOR_SECURITY_MAX_STAKE): what it could pledge for a loan; invalid for none.
	ShareCount security_free{0}; ///< The free shares of that holding.
	SharePrice security_price{0}; ///< Their settled price.
};

/** A bank as a director sees its company's facility there (GetBankFacilityTerms()). */
struct DirectorBank {
	BankRefusal draw_refusal = BankRefusal::BankingDisabled; ///< Why the company may not draw now; BankRefusal::None when it may.
	Money drawn = 0; ///< Principal owed (the Crown: upstream's loan).
	Money available = 0; ///< What may be drawn now.
	Money arrears = 0; ///< The overdue part.
	BasisPoints rate{0}; ///< The rate the bank prices the company at now (it applies from the next month).
	Money due = 0; ///< Principal that must be repaid within #due_months.
	uint8_t due_months = 0; ///< Months left to repay #due.
	bool called = false; ///< The bank has called its loan.
	bool covenants = false; ///< Whether the bank has covenants.
	int covenant_grade_headroom = 0; ///< Grades the company may still lose before the grade covenant breaks.
	Money covenant_debt_headroom = 0; ///< More net debt the leverage covenant still allows.
};

/** One bond of the company. */
struct DirectorBond {
	uint32_t id = 0; ///< The bond.
	Money face = 0; ///< Its principal.
	BasisPoints coupon{0}; ///< Its fixed coupon.
	uint16_t months_to_maturity = 0; ///< Months until its principal falls due.
	bool redeemable = false; ///< Whether it may be redeemed now (the cash covers the price).
	Money redemption_cost = 0; ///< What redeeming it now costs (face, premium, accrued and overdue coupons).
};

/** What a bond of one term would cost the company today (GetBondTermsOnOffer()). */
struct DirectorBondTerm {
	uint8_t years = 0; ///< The term.
	DebtRefusal refusal = DebtRefusal::BankingDisabled; ///< Why the company may not issue it now.
	BasisPoints coupon{0}; ///< The coupon it would carry.
	Money min_face = 0; ///< The smallest issue.
	Money max_face = 0; ///< The largest issue the leverage cap allows now.
};

/** A loan between the director's company and another. */
struct DirectorCompanyLoan {
	uint32_t id = 0; ///< The loan.
	bool as_lender = false; ///< Whether the director's company lent it (otherwise it owes it).
	CompanyID counterparty = CompanyID::Invalid(); ///< The other company; invalid when the public holds the loan.
	Money principal = 0; ///< What is owed.
	Money arrears = 0; ///< The overdue part.
	BasisPoints rate{0}; ///< Its fixed rate.
	uint16_t months_to_maturity = 0; ///< Months until its principal falls due.
};

/** An open offer or request of a loan between companies the director's company made or received. */
struct DirectorLoanOffer {
	uint32_t id = 0; ///< The offer.
	CompanyID from = CompanyID::Invalid(); ///< The proposer.
	CompanyID to = CompanyID::Invalid(); ///< The addressee.
	bool by_lender = true; ///< An offer of the lender; otherwise a request of the borrower.
	CompanyLoanTerms terms{}; ///< The terms.
	DebtRefusal accept_refusal = DebtRefusal::None; ///< Why the director's company could not accept it now (when addressed to it).
};

/** A pledge of the company's shareholdings to a bank. */
struct DirectorLien {
	uint32_t id = 0; ///< The lien.
	Lender lender = Lender::End; ///< The bank.
	CompanyID issuer = CompanyID::Invalid(); ///< Whose shares are pledged.
	ShareCount shares{0}; ///< How many.
	DebtRefusal release_refusal = DebtRefusal::None; ///< Why it could not be released now.
};

/** An open auction of shares, as the director's company sees it (GetAuctions()). */
struct DirectorAuction {
	uint32_t id = 0; ///< The auction.
	CompanyID issuer = CompanyID::Invalid(); ///< Whose shares are sold.
	ShareCount shares{0}; ///< How many.
	BasisPoints stake{0}; ///< Their share of the issuer.
	Money reserve = 0; ///< The lowest valid bid.
	Money value = 0; ///< What they are worth at the settled price.
	Money own_bid = 0; ///< The company's bid; zero for none.
	DebtRefusal bid_refusal = DebtRefusal::None; ///< Why the company could not bid the reserve now.
};

/** An open tender offer, as the director's company sees it (GetTenderOffers()). */
struct DirectorTenderOffer {
	uint32_t id = 0; ///< The offer.
	CompanyID bidder = CompanyID::Invalid(); ///< The bidder.
	CompanyID target = CompanyID::Invalid(); ///< The target.
	SharePrice price{0}; ///< The price per share.
	ShareCount sought{0}; ///< Shares sought.
	BasisPoints condition{0}; ///< The condition.
	bool best = false; ///< Whether it is the best offer for its target.
	uint8_t raises_left = 0; ///< How often it may still be raised.
	BasisPoints success_chance{0}; ///< Its chance of success as things stand.
	uint8_t months_left = 0; ///< Months to the close.
	SharePrice market_price{0}; ///< The target's price without any offer.
	SharePrice fair_value{0}; ///< The target's fair value per share.
	BasisPoints bidder_stake{0}; ///< The bidder's stake now.
	BasisPoints stake_if_filled{0}; ///< The bidder's stake if every share sought is bought.
	ShareCount viewer_free{0}; ///< The director's company's shares of the target it may tender.
	ShareCount viewer_tendered{0}; ///< What it tendered so far.
	Lender lender = Lender::End; ///< The bank that finances it.
};

/** A company in liquidation for sale as a whole (GetCompaniesForSale()). */
struct DirectorCompanyForSale {
	CompanyID company = CompanyID::Invalid(); ///< The company.
	Money price = 0; ///< What a buyer pays.
	bool may_buy = false; ///< Whether the director's company may buy it now (it has been asked, nothing refuses it).
};

/** The company's standing with the insolvency court (GetInsolvencyStatus(), PreviewRestructuring()). */
struct DirectorDistress {
	InsolvencyRung rung = InsolvencyRung::Solvent; ///< Where the company stands.
	uint8_t months_to_deadline = 0; ///< Months to the deadline of the current step (the default, for a company in arrears).
	bool may_file = false; ///< Whether the company may file for restructuring now.
	Money arrears = 0; ///< What is overdue to any creditor.
	Money due_soon = 0; ///< What falls due within the court's distress horizon.
	Money sellable = 0; ///< What its free shareholdings would fetch at the market.
	uint32_t restructured_loan = 0; ///< Its restructured loan, if any.
	Money restructured_debt = 0; ///< What it owes on restructured loans.
	bool previewed = false; ///< Whether a restructuring was previewed (only for a company that may file).
	BasisPoints founder_stake_after{0}; ///< The founder's share after a restructuring now.
	CompanyID controller_after = CompanyID::Invalid(); ///< A company that would control it after a restructuring now.
	Money written_off = 0; ///< What a restructuring now would write off.
};

/** The company's own credit position: banks, bonds, loans, pledges, and the market for credit and control. */
struct DirectorCredit {
	bool banking = false; ///< Whether banking is on: without it there are no banks, bonds, loans, auctions or court.
	bool company_loans = false; ///< Whether loans between companies may be made.
	bool tenders = false; ///< Whether tender offers may be made.
	BasisPoints base_rate{0}; ///< The central bank's base rate.
	CreditGrade grade = CreditGrade::End; ///< The company's grade.
	Money asset_value = 0; ///< Its asset value as the banks count it (vehicles, shareholdings, four years of earnings before interest).
	Money ebit = 0; ///< Earnings before interest of the trailing year.
	Money vehicles = 0; ///< Its vehicles at what they would fetch.
	Money annual_interest = 0; ///< What its debt costs a year at this month's rates.
	std::array<DirectorBank, LENDER_COUNT> banks{}; ///< Its facility at each bank, in #Lender order.
	std::vector<DirectorBond> bonds{}; ///< Its bonds.
	std::array<DirectorBondTerm, BOND_TERM_COUNT> bond_terms{}; ///< The bonds it could sell today, by term.
	std::vector<DirectorCompanyLoan> loans{}; ///< Loans it made and took.
	std::vector<DirectorLoanOffer> offers{}; ///< Offers and requests it made and received.
	std::vector<DirectorLien> liens{}; ///< Its pledges to banks.
	std::vector<DirectorAuction> auctions{}; ///< Open auctions of shares.
	std::vector<DirectorTenderOffer> tenders_open{}; ///< Open tender offers.
	std::vector<DirectorCompanyForSale> for_sale{}; ///< Companies in liquidation for sale.
	DirectorDistress distress{}; ///< Its standing with the court.
};

/** Everything a director decides on in one monthly review. Plain data: the decision is a pure function of it and of the markets' answers. */
struct DirectorSnapshot {
	DirectorPersonality personality = DirectorPersonality::Conservative; ///< The director's personality.
	DirectorAggression aggression = DirectorAggression::Normal; ///< The aggression setting.
	bool board_meeting = false; ///< Whether the board meets this month (listing, issues, dividends, buybacks for cash); quarterly, staggered by company.
	ClimatePhase phase = ClimatePhase::Expansion; ///< Phase of the business cycle.
	BasisPoints market_multiple{0}; ///< The market's price/earnings multiple.
	DirectorOwnCompany own{}; ///< The director's company.
	DirectorCredit credit{}; ///< Its credit position.
	std::vector<DirectorRival> rivals{}; ///< Every other company, in company order.
	DirectorMemory memory{}; ///< What the director remembers.
	uint32_t random = 0; ///< A full-range random number of the game, drawn for this review.
};

/**
 * The markets as a director asks them. Every price, cost, proceeds and consequence a decision rule
 * uses comes from here, so a director never re-derives a system's rules: the shell answers with the
 * systems' own quotes and previews (stock_func.h, bank_func.h, debt_func.h, tender_func.h), the tests
 * with fakes built on the same formulas. The answers are for the director's company as things stand
 * at the start of the review.
 */
class DirectorMarkets {
public:
	virtual ~DirectorMarkets() = default;

	/**
	 * Quote a trade of the director's company in another company's shares.
	 * @param action Buy or sell.
	 * @param issuer The company whose shares are traded.
	 * @param shares The shares.
	 * @return The exchange's quote.
	 */
	virtual StockQuote QuoteTrade(StockTradeAction action, CompanyID issuer, ShareCount shares) const = 0;

	/**
	 * Preview a capital action of the director's company.
	 * @param action The action.
	 * @param amount Its amount.
	 * @return The exchange's preview: its quote and what the action leaves behind.
	 */
	virtual StockOrderPreview PreviewCapital(StockCapitalAction action, int64_t amount) const = 0;

	/**
	 * Preview a draw or a repayment at a bank.
	 * @param lender The bank.
	 * @param action Draw or repay.
	 * @param amount The principal.
	 * @return The bank's preview: the quote, the grade afterwards, a call it would provoke.
	 */
	virtual BankPreview PreviewBank(Lender lender, BankAction action, Money amount) const = 0;

	/**
	 * Preview the issue of a bond.
	 * @param years The term.
	 * @param face The face value.
	 * @return The preview: the quote (coupon, proceeds), the grade afterwards, a call it would provoke.
	 */
	virtual BondPreview PreviewBondIssue(uint8_t years, Money face) const = 0;

	/**
	 * Quote an action on a loan between companies.
	 * @param action The action.
	 * @param counterparty The other company (offer, request).
	 * @param subject The offer (accept) or the loan (repay).
	 * @param terms The terms; the amount of a repayment in CompanyLoanTerms::principal.
	 * @return The quote.
	 */
	virtual CompanyLoanQuote QuoteLoan(CompanyLoanAction action, CompanyID counterparty, uint32_t subject, const CompanyLoanTerms &terms) const = 0;

	/**
	 * Preview a pledge of shares to a bank.
	 * @param lender The bank.
	 * @param issuer Whose shares.
	 * @param shares How many.
	 * @return The preview: the refusal and what the bank would lend afterwards.
	 */
	virtual CollateralPreview PreviewPledge(Lender lender, CompanyID issuer, ShareCount shares) const = 0;

	/**
	 * Preview a tender action of the director's company.
	 * @param request The action.
	 * @return The preview: the quote (consideration, financing, cash needed), the chance of success.
	 */
	virtual TenderPreview PreviewTender(const TenderRequest &request) const = 0;
};

/** What a review decided: the actions, in the order they are executed, and the memory for the next review. */
struct DirectorDecision {
	std::vector<DirectorAction> actions{}; ///< The actions, in execution order.
	DirectorMemory memory{}; ///< The director's memory after the review.
};

/** What a director sees of its company's standing with the insolvency court (insolvency_func.h). */
struct DirectorInsolvencyView {
	InsolvencyRung rung = InsolvencyRung::Solvent; ///< Where the company stands.
	uint8_t months_to_deadline = 0; ///< Months to the deadline of the current step (the default, for a company in arrears).
	bool may_file = false; ///< Whether the company may file for restructuring now.
	Money arrears = 0; ///< What is overdue.
	Money cash = 0; ///< Cash at hand (negative: an overdraft).
	Money sellable = 0; ///< What its shareholdings would fetch, which it sells first when it needs cash.
};

/** What a director sees of a tender offer for shares its company holds. */
struct DirectorTenderView {
	SharePrice offer_price{0}; ///< The offer's price.
	SharePrice market_price{0}; ///< The target's market price without any offer.
	SharePrice fair_value{0}; ///< The target's fair value per share.
	BasisPoints stake{0}; ///< The company's stake in the target.
	bool raid_target = false; ///< Whether the director raids the target itself.
	ShareCount free{0}; ///< The company's shares of the target free of pledges.
	ShareCount tendered{0}; ///< What it tendered to the offer so far.
};

/** What a director does before the court. */
enum class DirectorCourtDecision : uint8_t {
	CarryOn, ///< Nothing before the court: review the company as usual.
	StandAside, ///< The company is in proceedings: the court decides, the director does nothing.
	File, ///< File for restructuring now.
};

#endif /* FINANCE_DIRECTOR_TYPE_H */
