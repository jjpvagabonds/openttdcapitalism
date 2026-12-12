/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file bond_book.cpp Every bond outstanding, as a self-contained model. */

#include "../stdafx.h"
#include "bond_book.h"

#include "../safeguards.h"

/**
 * Get the days between two dates.
 * @param from The earlier date.
 * @param to The later date.
 * @return The days; negative when \a to is earlier.
 */
static int64_t DaysBetween(TimerGameEconomy::Date from, TimerGameEconomy::Date to)
{
	return static_cast<int64_t>(to.base()) - static_cast<int64_t>(from.base());
}

/**
 * Pay a bond payment from the issuer's available cash, as far as it covers it.
 * @param issuer The issuer.
 * @param due What is due.
 * @param category The ledger category of the payment.
 * @param accounts The issuer's figures; the payment is taken off them.
 * @param settlement The settlement to add the flows to.
 * @return What was paid.
 */
static Money PayBondholders(CompanyID issuer, Money due, LedgerCategory category, CompanyAccounts &accounts, DebtSettlement &settlement)
{
	const Money paid = std::min(std::max<Money>(due, 0), std::max<Money>(accounts.available_cash, 0));
	if (paid <= 0) return 0;
	AddDebtFlow(settlement, DebtParty::Company, issuer, category, -paid);
	AddDebtFlow(settlement, DebtParty::Public, CompanyID::Invalid(), LedgerCategory::End, paid);
	ApplyCashToCompanyAccounts(accounts, -paid);
	return paid;
}

/** Drop every bond. */
void BondBook::Clear()
{
	this->bonds.clear();
	this->next_id = DEBT_FIRST_ID;
}

/**
 * Find a bond.
 * @param id The bond.
 * @return The bond, or nullptr when it is not outstanding.
 */
const Bond *BondBook::Find(uint32_t id) const
{
	for (const Bond &bond : this->bonds) {
		if (bond.id == id) return &bond;
	}
	return nullptr;
}

/**
 * Find a bond for changing it.
 * @param id The bond.
 * @return The bond, or nullptr when it is not outstanding.
 */
Bond *BondBook::FindMutable(uint32_t id)
{
	for (Bond &bond : this->bonds) {
		if (bond.id == id) return &bond;
	}
	return nullptr;
}

/**
 * Count a company's bonds.
 * @param issuer The company.
 * @return The number of its bonds outstanding.
 */
size_t BondBook::CountOf(CompanyID issuer) const
{
	return static_cast<size_t>(std::ranges::count_if(this->bonds, [issuer](const Bond &bond) { return bond.issuer == issuer; }));
}

/**
 * Get what a company owes its bondholders.
 * @param issuer The company.
 * @return The face values and the overdue coupons of its bonds.
 */
Money BondBook::GetDebt(CompanyID issuer) const
{
	Money debt = 0;
	for (const Bond &bond : this->bonds) {
		if (bond.issuer == issuer) debt += bond.face + bond.coupons_overdue;
	}
	return debt;
}

/**
 * Get what a company owes its bondholders that is overdue.
 * @param issuer The company.
 * @return Overdue coupons and principal.
 */
Money BondBook::GetArrears(CompanyID issuer) const
{
	Money arrears = 0;
	for (const Bond &bond : this->bonds) {
		if (bond.issuer == issuer) arrears += bond.coupons_overdue + bond.principal_overdue;
	}
	return arrears;
}

/**
 * Add a company's bonds to its list of debts, for its balance sheet.
 * @param issuer The company.
 * @param positions The list to append to, one position per bond.
 */
void BondBook::AddPositions(CompanyID issuer, std::vector<DebtPosition> &positions) const
{
	for (const Bond &bond : this->bonds) {
		if (bond.issuer != issuer) continue;
		DebtPosition position;
		position.kind = DebtKind::Bond;
		position.id = bond.id;
		position.principal = bond.face + bond.coupons_overdue;
		position.arrears = bond.coupons_overdue + bond.principal_overdue;
		position.rate = bond.coupon;
		positions.push_back(position);
	}
}

/**
 * Check and price an issue: a listed company rated #BOND_MIN_GRADE or better, not in arrears, sells a
 * bond of a term on offer, of at least #BOND_MIN_FACE, and no larger than the leverage cap allows.
 * The coupon is fixed now; the first coupon is due on the first of the month six months on, for the
 * days since the issue.
 * @param request The issue.
 * @return The quote.
 */
BondQuote BondBook::QuoteIssue(const BondIssueRequest &request) const
{
	if (!request.listed) return BondQuote::Refused(DebtRefusal::NotListed);
	if (request.in_arrears) return BondQuote::Refused(DebtRefusal::InArrears);
	if (!IsValidCreditGrade(request.grade) || !IsCreditGradeAtLeast(request.grade, BOND_MIN_GRADE)) return BondQuote::Refused(DebtRefusal::GradeTooLow);
	if (!GetBondTermIndex(request.term_years).has_value()) return BondQuote::Refused(DebtRefusal::InvalidTerm);
	if (this->CountOf(request.company) >= BOND_MAX_OUTSTANDING) return BondQuote::Refused(DebtRefusal::TooManyBonds);
	assert(request.context.month_start != nullptr);

	const TimerGameEconomy::Date today = request.context.today;
	BondQuote quote;
	quote.face = request.face;
	quote.coupon = GetBondCoupon(request.context.base_rate, request.grade, request.term_years);
	quote.max_face = GetBondMaxFace(request.total_debt, request.asset_value);
	quote.fee = GetBondUnderwritingFee(request.face);
	quote.cash = request.face - quote.fee;
	quote.first_coupon = request.context.month_start(today, BOND_COUPON_MONTHS);
	quote.maturity = request.context.month_start(today, request.term_years * BOND_MONTHS_PER_YEAR);
	const TimerGameEconomy::Date period_start = request.context.month_start(today, 0);
	quote.first_coupon_amount = GetBondAccruedCoupon(request.face, quote.coupon.total, DaysBetween(today, quote.first_coupon), DaysBetween(period_start, quote.first_coupon));

	if (request.face <= 0) {
		quote.refusal = DebtRefusal::InvalidAmount;
	} else if (request.face < Money{BOND_MIN_FACE}) {
		quote.refusal = DebtRefusal::BelowMinimum;
	} else if (request.face > quote.max_face) {
		quote.refusal = DebtRefusal::AboveLeverageCap;
	} else if (request.cash > Money::max() - request.face) {
		quote.refusal = DebtRefusal::TooMuchCash;
	}
	return quote;
}

/**
 * Sell a bond exactly as quoted: the public pays the face value, the underwriters keep their fee.
 * @param request The issue; it must be allowed.
 * @param settlement The settlement to add the flows and the event to.
 * @return The new bond's number; zero when the issue was refused (never in a correct caller).
 */
uint32_t BondBook::ExecuteIssue(const BondIssueRequest &request, DebtSettlement &settlement)
{
	const BondQuote quote = this->QuoteIssue(request);
	assert(quote.IsAllowed());
	if (!quote.IsAllowed()) return 0; // Asserts are off in release builds; never execute a refused issue.

	Bond bond;
	bond.id = this->next_id++;
	bond.issuer = request.company;
	bond.face = request.face;
	bond.coupon = quote.coupon.total;
	bond.term_years = request.term_years;
	bond.issued = request.context.today;
	bond.accrual_start = request.context.today;
	bond.period_start = request.context.month_start(request.context.today, 0);
	bond.next_coupon = quote.first_coupon;
	bond.maturity = quote.maturity;
	this->bonds.push_back(bond);

	AddDebtFlow(settlement, DebtParty::Company, request.company, LedgerCategory::BondPrincipal, request.face);
	AddDebtFlow(settlement, DebtParty::Company, request.company, LedgerCategory::BondFees, -quote.fee);
	AddDebtFlow(settlement, DebtParty::Public, CompanyID::Invalid(), LedgerCategory::End, -request.face);
	AddDebtFlow(settlement, DebtParty::Fees, CompanyID::Invalid(), LedgerCategory::End, quote.fee);
	AddDebtEvent(settlement, {DebtEventKind::BondIssued, request.company, CompanyID::Invalid(), Lender::End, bond.id, request.face, {}});
	return bond.id;
}

/**
 * Check and price an early redemption of a whole bond: the face value, the premium for the years
 * left, the coupon accrued since the last coupon date, and whatever is overdue.
 * @param request The redemption.
 * @return The quote.
 */
BondQuote BondBook::QuoteRedemption(const BondRedeemRequest &request) const
{
	const Bond *bond = this->Find(request.bond);
	if (bond == nullptr || bond->issuer != request.company) return BondQuote::Refused(DebtRefusal::UnknownBond);

	const TimerGameEconomy::Date today = request.context.today;
	BondQuote quote;
	quote.face = bond->face;
	quote.coupon.total = bond->coupon;
	quote.maturity = bond->maturity;
	if (!bond->HasMatured()) {
		quote.accrued = GetBondAccruedCoupon(bond->face, bond->coupon, DaysBetween(bond->accrual_start, today), DaysBetween(bond->period_start, bond->next_coupon));
		quote.premium = GetBondRedemptionPremium(bond->face, GetBondMonthsToMaturity(today, bond->maturity));
	}
	quote.overdue = bond->coupons_overdue;
	const Money price = bond->face + quote.premium + quote.accrued + quote.overdue;
	quote.cash = -price;
	if (request.available_cash < price) quote.refusal = DebtRefusal::NotEnoughCash;
	return quote;
}

/**
 * Redeem a bond exactly as quoted: the bondholders receive the price, the bond is gone.
 * @param request The redemption; it must be allowed.
 * @param settlement The settlement to add the flows and the event to.
 * @return The interest in the price (accrued and overdue coupons), for the issuer's interest record.
 */
Money BondBook::ExecuteRedemption(const BondRedeemRequest &request, DebtSettlement &settlement)
{
	const BondQuote quote = this->QuoteRedemption(request);
	assert(quote.IsAllowed());
	if (!quote.IsAllowed()) return 0;

	const Money interest = quote.accrued + quote.overdue;
	AddDebtFlow(settlement, DebtParty::Company, request.company, LedgerCategory::BondPrincipal, -quote.face);
	AddDebtFlow(settlement, DebtParty::Company, request.company, LedgerCategory::BondFees, -quote.premium);
	AddDebtFlow(settlement, DebtParty::Company, request.company, LedgerCategory::BondCoupons, -interest);
	AddDebtFlow(settlement, DebtParty::Public, CompanyID::Invalid(), LedgerCategory::End, -quote.cash);
	AddDebtEvent(settlement, {DebtEventKind::BondRedeemed, request.company, CompanyID::Invalid(), Lender::End, request.bond, -quote.cash, {}});
	std::erase_if(this->bonds, [&](const Bond &bond) { return bond.id == request.bond; });
	return interest;
}

/**
 * Serve one bond for the month that ended: interest on what was overdue during it, the coupon (and at
 * maturity the principal) due today, then whatever is overdue, from the issuer's available cash.
 * What the cash does not cover is overdue.
 * @param bond The bond.
 * @param accounts The issuer's figures; the payments are taken off them.
 * @param context The date and the calendar.
 * @param settlement The settlement to add to.
 * @return The interest paid (coupons and interest on overdue amounts), for the interest record.
 */
Money BondBook::ServeBond(Bond &bond, CompanyAccounts &accounts, const CreditContext &context, DebtSettlement &settlement)
{
	const CompanyID issuer = bond.issuer;
	Money interest = 0;

	/* Overdue payments cost interest: a default is not a free loan. */
	bond.coupons_overdue += GetBondOverdueInterest(bond.coupons_overdue + bond.principal_overdue, bond.coupon);

	if (!bond.HasMatured() && context.today >= bond.next_coupon) {
		const Money coupon = GetBondAccruedCoupon(bond.face, bond.coupon, DaysBetween(bond.accrual_start, bond.next_coupon), DaysBetween(bond.period_start, bond.next_coupon));
		const Money paid = PayBondholders(issuer, coupon, LedgerCategory::BondCoupons, accounts, settlement);
		interest += paid;
		if (paid > 0) AddDebtEvent(settlement, {DebtEventKind::CouponPaid, issuer, CompanyID::Invalid(), Lender::End, bond.id, paid, {}});
		if (paid < coupon) {
			bond.coupons_overdue += coupon - paid;
			AddDebtEvent(settlement, {DebtEventKind::PaymentMissed, issuer, CompanyID::Invalid(), Lender::End, bond.id, coupon - paid, {}});
		}

		const bool maturity = bond.next_coupon >= bond.maturity;
		bond.accrual_start = bond.next_coupon;
		bond.period_start = bond.next_coupon;
		bond.next_coupon = context.month_start(bond.next_coupon, BOND_COUPON_MONTHS);
		if (maturity) {
			const Money principal = bond.face - bond.principal_overdue;
			const Money repaid = PayBondholders(issuer, principal, LedgerCategory::BondPrincipal, accounts, settlement);
			bond.face -= repaid;
			if (repaid < principal) {
				bond.principal_overdue += principal - repaid;
				AddDebtEvent(settlement, {DebtEventKind::PaymentMissed, issuer, CompanyID::Invalid(), Lender::End, bond.id, principal - repaid, {}});
			}
		}
	}

	/* Collect what is overdue: coupons first, then principal. */
	const Money coupons_paid = PayBondholders(issuer, bond.coupons_overdue, LedgerCategory::BondCoupons, accounts, settlement);
	bond.coupons_overdue -= coupons_paid;
	interest += coupons_paid;
	const Money principal_paid = PayBondholders(issuer, bond.principal_overdue, LedgerCategory::BondPrincipal, accounts, settlement);
	bond.principal_overdue -= principal_paid;
	bond.face -= principal_paid;
	if (coupons_paid + principal_paid > 0) AddDebtEvent(settlement, {DebtEventKind::OverdueCollected, issuer, CompanyID::Invalid(), Lender::End, bond.id, coupons_paid + principal_paid, {}});

	if (bond.HasMatured() && bond.face <= 0 && bond.coupons_overdue <= 0) AddDebtEvent(settlement, {DebtEventKind::BondRepaid, issuer, CompanyID::Invalid(), Lender::End, bond.id, 0, {}});
	return interest;
}

/**
 * Serve a company's bonds for the month that ended, in the order of their numbers, after the banks:
 * the bondholders rank after the banks for the cash. Bonds repaid in full are removed.
 * @param issuer The company.
 * @param accounts Its figures; the payments are taken off them, so later creditors see what is left.
 * @param context The date (the first of the new month) and the calendar.
 * @param settlement The settlement to add to.
 * @return The interest paid, for the issuer's interest record.
 */
Money BondBook::ServiceMonth(CompanyID issuer, CompanyAccounts &accounts, const CreditContext &context, DebtSettlement &settlement)
{
	Money interest = 0;
	for (Bond &bond : this->bonds) {
		if (bond.issuer == issuer) interest += this->ServeBond(bond, accounts, context, settlement);
	}
	std::erase_if(this->bonds, [issuer](const Bond &bond) { return bond.issuer == issuer && bond.HasMatured() && bond.face <= 0 && bond.coupons_overdue <= 0; });
	return interest;
}

/**
 * Move a company's bonds to the company that absorbs it in a merger: the acquirer owes them now.
 * @param from The absorbed company.
 * @param to The acquirer.
 */
void BondBook::TransferIssuer(CompanyID from, CompanyID to)
{
	for (Bond &bond : this->bonds) {
		if (bond.issuer == from) bond.issuer = to;
	}
}

/**
 * Write off a company's bonds (it was sold in a bankruptcy sale or closed): the bondholders lose them.
 * @param issuer The company.
 * @param settlement The settlement to add an event per bond to.
 */
void BondBook::WriteOff(CompanyID issuer, DebtSettlement &settlement)
{
	for (const Bond &bond : this->bonds) {
		if (bond.issuer == issuer) AddDebtEvent(settlement, {DebtEventKind::DebtWrittenOff, issuer, CompanyID::Invalid(), Lender::End, bond.id, bond.face + bond.coupons_overdue, {}});
	}
	std::erase_if(this->bonds, [issuer](const Bond &bond) { return bond.issuer == issuer; });
}

/**
 * Pay the bondholders of a bond from proceeds the issuer received (a court's cash sweep, a
 * liquidation's waterfall, a sale's price): overdue coupons first, then the face value, without the
 * checks of a redemption. The bond stays until the court ends it (Remove()).
 * @param id The bond.
 * @param amount What is to be paid; at most what is owed is taken.
 * @param settlement The settlement to add the payment to.
 * @return What was paid.
 */
Money BondBook::Recover(uint32_t id, Money amount, DebtSettlement &settlement)
{
	Bond *bond = this->FindMutable(id);
	if (bond == nullptr || amount <= 0) return 0;
	const Money to_coupons = std::min(amount, bond->coupons_overdue);
	const Money to_face = std::min(amount - to_coupons, bond->face);
	bond->coupons_overdue -= to_coupons;
	bond->face -= to_face;
	bond->principal_overdue = std::min(std::max<Money>(bond->principal_overdue - to_face, 0), bond->face);
	AddDebtFlow(settlement, DebtParty::Company, bond->issuer, LedgerCategory::BondCoupons, -to_coupons);
	AddDebtFlow(settlement, DebtParty::Company, bond->issuer, LedgerCategory::BondPrincipal, -to_face);
	AddDebtFlow(settlement, DebtParty::Public, CompanyID::Invalid(), LedgerCategory::End, to_coupons + to_face);
	return to_coupons + to_face;
}

/**
 * End a bond because a court settled the bondholders' claim (paid, converted or wrote it off).
 * @param id The bond.
 * @return What was owed on it.
 */
Money BondBook::Remove(uint32_t id)
{
	const Bond *bond = this->Find(id);
	if (bond == nullptr) return 0;
	const Money owed = bond->face + bond->coupons_overdue;
	std::erase_if(this->bonds, [id](const Bond &b) { return b.id == id; });
	return owed;
}

/**
 * Check every invariant of the book: numbers ascending and below the next number, amounts not
 * negative, the overdue principal within the face value, a term on offer, a schedule in order.
 * @return A description of the first broken invariant, or std::nullopt.
 */
std::optional<std::string> BondBook::FindInconsistency() const
{
	uint32_t previous = 0;
	for (const Bond &bond : this->bonds) {
		if (bond.id <= previous || bond.id >= this->next_id) return fmt::format("bond {}: number out of order", bond.id);
		previous = bond.id;
		if (bond.issuer >= MAX_COMPANIES) return fmt::format("bond {}: invalid issuer", bond.id);
		if (bond.face < 0 || bond.coupons_overdue < 0 || bond.principal_overdue < 0 || bond.principal_overdue > bond.face) {
			return fmt::format("bond {}: face {}, overdue coupons {}, overdue principal {}", bond.id, bond.face, bond.coupons_overdue, bond.principal_overdue);
		}
		if (!GetBondTermIndex(bond.term_years).has_value() || bond.coupon <= 0) return fmt::format("bond {}: term {} or coupon {}", bond.id, bond.term_years, bond.coupon.base());
		if (bond.period_start > bond.accrual_start || bond.accrual_start > bond.next_coupon || bond.issued > bond.maturity) return fmt::format("bond {}: schedule out of order", bond.id);
		if (!bond.HasMatured() && bond.principal_overdue != 0) return fmt::format("bond {}: principal overdue before maturity", bond.id);
	}
	return std::nullopt;
}
