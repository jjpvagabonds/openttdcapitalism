/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_finance_director_credit.cpp Tests of the finance director's credit rules, module by module
 * and personality by personality (given this snapshot, these actions, in this priority, within this budget):
 * capital structure, obligations and bonds; lending and the answers to offers; tender offers, auctions and
 * companies for sale; distress. And the invariants over random snapshots with banking on: never the reserve
 * or the escrow, never above the personality's debt ceiling, arrears cured before anything discretionary,
 * passive directors never prey, the same snapshot always gives the same decision.
 */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "corporate_finance_director_fixture.h"

#include "../safeguards.h"

/**
 * A company whose script AI has spent its cash and its Crown loan: £100k cash against a £400k reserve, the
 * Crown loan at its £300k maximum, earning 40 % a year on its vehicles.
 * @param personality The director's personality.
 * @param listed Whether the company is listed (and so may sell bonds).
 * @return The snapshot.
 */
static DirectorSnapshot MakeCashStrapped(DirectorPersonality personality, bool listed)
{
	DirectorSnapshot snapshot = MakeSnapshot(personality);
	if (!listed) MakeUnlisted(snapshot.own);
	EnableBanking(snapshot);
	SetDebt(snapshot, 0, 0);
	snapshot.own.cash = 100'000;
	return snapshot;
}

TEST_CASE("Finance director credit - capital for the business when the script AI is short of it and the business pays for it", "[corporate]")
{
	/* Short of cash, the Crown loan used, 40 % on the vehicles against the Union's 6 % and the hurdle: a tranche of two reserves from the Union. */
	DirectorSnapshot snapshot = MakeCashStrapped(DirectorPersonality::Opportunist, false);
	DirectorDecision decision = Decide(snapshot);
	REQUIRE(decision.actions.size() == 1);
	CHECK(decision.actions[0].kind == DirectorActionKind::Draw);
	CHECK(decision.actions[0].reason == DirectorReason::BorrowForBusiness);
	CHECK(decision.actions[0].lender == Lender::UnionCommercial);
	CHECK(decision.actions[0].amount == 800'000);
	CHECK(decision.memory.months_since_borrowing == 0);

	/* A listed company sells a long bond instead while money is cheap: twenty years at a 4 % base rate. */
	snapshot = MakeCashStrapped(DirectorPersonality::Opportunist, true);
	decision = Decide(snapshot);
	std::vector<DirectorAction> bonds = Find(decision, DirectorActionKind::IssueBond);
	REQUIRE(bonds.size() == 1);
	CHECK(bonds[0].reason == DirectorReason::IssueBondForBusiness);
	CHECK(bonds[0].subject == 20);
	CHECK(bonds[0].amount == 800'000);
	CHECK(Find(decision, DirectorActionKind::Draw).empty());
	/* Dear money is not locked in: at a 6 % base rate the opportunist goes to the Union. */
	snapshot.credit.base_rate = BasisPoints{600};
	CHECK(Find(Decide(snapshot), DirectorActionKind::IssueBond).empty());
	CHECK(Find(Decide(snapshot), DirectorActionKind::Draw).size() == 1);

	/* Not before the last tranche had time to work, not while the Crown still lends, not when the business earns too little. */
	snapshot = MakeCashStrapped(DirectorPersonality::Opportunist, false);
	snapshot.memory.months_since_borrowing = 1;
	CHECK(Decide(snapshot).actions.empty());
	snapshot.memory.months_since_borrowing = UINT8_MAX;
	snapshot.credit.banks[to_underlying(Lender::CrownSavings)].available = 100'000;
	CHECK(Decide(snapshot).actions.empty());
	snapshot.credit.banks[to_underlying(Lender::CrownSavings)].available = 0;
	snapshot.credit.ebit = 200'000;
	CHECK(Decide(snapshot).actions.empty());

	/* A conservative's healthy debt is small: 15 % of the asset value in an expansion, so a smaller tranche. */
	snapshot = MakeCashStrapped(DirectorPersonality::Conservative, false);
	snapshot.credit.asset_value = 4'000'000;
	decision = Decide(snapshot);
	REQUIRE(Find(decision, DirectorActionKind::Draw).size() == 1);
	CHECK(Find(decision, DirectorActionKind::Draw)[0].amount == 300'000);
	/* It takes no dear money: without the Union it asks the richest rival for a loan instead of going to Meridian. */
	snapshot.credit.banks[to_underlying(Lender::UnionCommercial)].draw_refusal = BankRefusal::GradeTooLow;
	snapshot.rivals = {MakeRival(RIVAL)};
	snapshot.rivals[0].cash = 5'000'000;
	decision = Decide(snapshot);
	CHECK(Find(decision, DirectorActionKind::Draw).empty());
	std::vector<DirectorAction> requests = Find(decision, DirectorActionKind::RequestLoan);
	REQUIRE(requests.size() == 1);
	CHECK(requests[0].other == RIVAL);
	CHECK(requests[0].terms.principal == 300'000);
	CHECK(requests[0].terms.rate == BasisPoints{850});
	CHECK(requests[0].terms.term_months == DIRECTOR_LOAN_TERM_MONTHS);
	/* A raider takes Meridian's money when the Union does not lend. */
	snapshot.personality = DirectorPersonality::Raider;
	snapshot.rivals.clear();
	decision = Decide(snapshot);
	REQUIRE(Find(decision, DirectorActionKind::Draw).size() == 1);
	CHECK(Find(decision, DirectorActionKind::Draw)[0].lender == Lender::MeridianCapital);
}

TEST_CASE("Finance director credit - cash that piles up repays the dearest debt; late in a boom the debt comes down", "[corporate]")
{
	/* £5M of cash, £500k each at Meridian (9 %) and the Union (6 %): Meridian first, both repaid. */
	DirectorSnapshot snapshot = MakeSnapshot(DirectorPersonality::Opportunist);
	EnableBanking(snapshot);
	SetDebt(snapshot, 500'000, 500'000);
	DirectorDecision decision = Decide(snapshot);
	std::vector<DirectorAction> repayments = Find(decision, DirectorActionKind::Repay);
	REQUIRE(repayments.size() == 2);
	CHECK(repayments[0].lender == Lender::MeridianCapital);
	CHECK(repayments[0].amount == 500'000);
	CHECK(repayments[0].reason == DirectorReason::RepayIdleCash);
	CHECK(repayments[1].lender == Lender::UnionCommercial);
	CHECK(repayments[1].amount == 500'000);
	/* Nothing left to term out: no bond. */
	CHECK(Find(decision, DirectorActionKind::IssueBond).empty());
	/* A bond is redeemed with what is still idle (after the banks: its premium makes it the last); one maturing soon is left to mature. */
	snapshot.credit.bonds = {{9, 1'000'000, BasisPoints{700}, 120, true, 1'050'000}};
	snapshot.own.loan += 1'000'000;
	std::vector<DirectorAction> redemptions = Find(Decide(snapshot), DirectorActionKind::RedeemBond);
	REQUIRE(redemptions.size() == 1);
	CHECK(redemptions[0].subject == 9);
	CHECK(redemptions[0].reason == DirectorReason::RedeemIdleCash);
	snapshot.credit.bonds[0].months_to_maturity = 4;
	CHECK(Find(Decide(snapshot), DirectorActionKind::RedeemBond).empty());

	/* £2M at the Union and £1.4M of cash: £600k beyond two reserves is idle and repaid in an expansion; in a boom the
	 * opportunist also pays down to its 10 % target with the rest of the cash beyond the reserve. */
	snapshot = MakeSnapshot(DirectorPersonality::Opportunist);
	MakeUnlisted(snapshot.own);
	EnableBanking(snapshot);
	SetDebt(snapshot, 2'000'000, 0);
	snapshot.own.cash = 1'400'000;
	repayments = Find(Decide(snapshot), DirectorActionKind::Repay);
	REQUIRE(repayments.size() == 1);
	CHECK(repayments[0].amount == 600'000);
	snapshot.phase = ClimatePhase::Boom;
	decision = Decide(snapshot);
	repayments = Find(decision, DirectorActionKind::Repay);
	REQUIRE(repayments.size() == 2);
	CHECK(repayments[1].reason == DirectorReason::RepayDeleverage);
	CHECK(repayments[0].amount + repayments[1].amount == 1'000'000);
	/* A raider runs hot: its target in a boom is still 25 % of the asset value, so it keeps the debt. */
	snapshot.personality = DirectorPersonality::Raider;
	CHECK(FindReason(Decide(snapshot), DirectorReason::RepayDeleverage).empty());

	/* A raid on borrowed money pays with the cash at hand: the cash its month of purchases needs is not repaid to
	 * the Union, so the raid draws nothing (no repayment one month, the same draw the next). */
	snapshot = MakeSnapshot(DirectorPersonality::Raider);
	EnableBanking(snapshot);
	SetDebt(snapshot, 1'000'000, 0);
	snapshot.own.cash = 1'400'000;
	snapshot.rivals = {MakeRival(RIVAL)};
	snapshot.memory.raid_target = RIVAL;
	decision = Decide(snapshot);
	REQUIRE(FindReason(decision, DirectorReason::BuyTowardsControl).size() == 1);
	CHECK(FindReason(decision, DirectorReason::BorrowForDeal).empty());
	Money repaid = 0;
	for (const DirectorAction &action : FindReason(decision, DirectorReason::RepayIdleCash)) repaid += action.amount;
	const Money bought = -FindReason(decision, DirectorReason::BuyTowardsControl)[0].cash;
	CHECK(bought > 0);
	snapshot.memory.raid_target = CompanyID::Invalid();
	snapshot.rivals.clear();
	Money repaid_without_raid = 0;
	for (const DirectorAction &action : FindReason(Decide(snapshot), DirectorReason::RepayIdleCash)) repaid_without_raid += action.amount;
	CHECK(repaid + bought == repaid_without_raid);
}

TEST_CASE("Finance director credit - obligations are met in good time and covenants kept clear", "[corporate]")
{
	/* Meridian called its £1M loan; £200k of cash beyond the reserve: the Union pays the rest, Meridian is repaid at once. */
	DirectorSnapshot snapshot = MakeSnapshot(DirectorPersonality::Opportunist);
	MakeUnlisted(snapshot.own);
	EnableBanking(snapshot);
	SetDebt(snapshot, 0, 1'000'000);
	snapshot.own.cash = 600'000;
	snapshot.credit.banks[to_underlying(Lender::MeridianCapital)].called = true;
	DirectorDecision decision = Decide(snapshot);
	REQUIRE(decision.actions.size() >= 2);
	CHECK(decision.actions[0].kind == DirectorActionKind::Draw);
	CHECK(decision.actions[0].lender == Lender::UnionCommercial);
	CHECK(decision.actions[0].reason == DirectorReason::BorrowToMeetDue);
	CHECK(decision.actions[0].amount == 800'000);
	CHECK(decision.actions[1].kind == DirectorActionKind::Repay);
	CHECK(decision.actions[1].lender == Lender::MeridianCapital);
	CHECK(decision.actions[1].reason == DirectorReason::RepayDue);
	CHECK(decision.actions[1].amount == 1'000'000);

	/* The excess over the Union's cut line falls due in two months: repaid now from the cash at hand, and not counted twice as a due. */
	snapshot = MakeSnapshot(DirectorPersonality::Opportunist);
	MakeUnlisted(snapshot.own);
	EnableBanking(snapshot);
	SetDebt(snapshot, 1'000'000, 0);
	snapshot.own.cash = 1'500'000;
	snapshot.credit.banks[to_underlying(Lender::UnionCommercial)].due = 500'000;
	snapshot.credit.banks[to_underlying(Lender::UnionCommercial)].due_months = 2;
	decision = Decide(snapshot);
	std::vector<DirectorAction> due = FindReason(decision, DirectorReason::RepayDue);
	REQUIRE(due.size() == 1);
	CHECK(due[0].amount == 500'000);
	std::vector<DirectorAction> idle = FindReason(decision, DirectorReason::RepayIdleCash);
	REQUIRE(idle.size() == 1);
	CHECK(idle[0].amount == 1'500'000 - 400'000 - 500'000 - 400'000);
	/* A tranche borrowed for the business last month is not idle yet: it gets its months to go to work (M2 review: it was repaid at once and drawn again). */
	/* (The memory says 0 the month after a draw: a review first ages it by a month.) */
	for (uint8_t months = 0; months + 1 < DIRECTOR_BORROW_PACING_MONTHS; months++) {
		snapshot.memory.months_since_borrowing = months;
		CHECK(FindReason(Decide(snapshot), DirectorReason::RepayIdleCash).empty());
		CHECK(FindReason(Decide(snapshot), DirectorReason::RepayDue).size() == 1); // what falls due is still paid
	}
	snapshot.memory.months_since_borrowing = DIRECTOR_BORROW_PACING_MONTHS - 1;
	CHECK(FindReason(Decide(snapshot), DirectorReason::RepayIdleCash).size() == 1);

	/* A grade from Meridian's covenant: the loan is paid down before Meridian calls it, refinanced at the Union. */
	snapshot = MakeSnapshot(DirectorPersonality::Raider);
	MakeUnlisted(snapshot.own);
	EnableBanking(snapshot);
	SetDebt(snapshot, 0, 1'000'000);
	snapshot.own.cash = 600'000;
	snapshot.credit.banks[to_underlying(Lender::MeridianCapital)].covenant_grade_headroom = 1;
	decision = Decide(snapshot);
	REQUIRE(decision.actions.size() >= 2);
	CHECK(decision.actions[0].reason == DirectorReason::BorrowToMeetDue);
	CHECK(decision.actions[0].lender == Lender::UnionCommercial);
	CHECK(decision.actions[0].amount == 800'000);
	CHECK(decision.actions[1].reason == DirectorReason::RepayCovenant);
	CHECK(decision.actions[1].amount == 1'000'000);
	/* The repayment spends the Union's draw: it is skipped if the draw is refused (M2 review). */
	CHECK_FALSE(decision.actions[0].funded_by_previous);
	CHECK(decision.actions[1].funded_by_previous);
	/* With room to spare nothing happens. */
	snapshot.credit.banks[to_underlying(Lender::MeridianCapital)].covenant_grade_headroom = 4;
	CHECK(FindReason(Decide(snapshot), DirectorReason::RepayCovenant).empty());
}

TEST_CASE("Finance director credit - bonds term out bank debt and refinance a maturity in good time", "[corporate]")
{
	/* £600k at the Union, little idle cash, rates low: a twenty-year bond replaces it. */
	DirectorSnapshot snapshot = MakeSnapshot(DirectorPersonality::Opportunist);
	EnableBanking(snapshot);
	SetDebt(snapshot, 600'000, 0);
	snapshot.own.cash = 700'000;
	DirectorDecision decision = Decide(snapshot);
	std::vector<DirectorAction> bonds = Find(decision, DirectorActionKind::IssueBond);
	REQUIRE(bonds.size() == 1);
	CHECK(bonds[0].reason == DirectorReason::IssueBondToTermOut);
	CHECK(bonds[0].amount == 600'000);
	CHECK(bonds[0].subject == 20);
	/* The bond's proceeds, the face less the underwriting fee, repay the Union. */
	std::vector<DirectorAction> repayments = Find(decision, DirectorActionKind::Repay);
	REQUIRE(repayments.size() == 1);
	CHECK(repayments[0].lender == Lender::UnionCommercial);
	CHECK(Money{repayments[0].amount} == Money{600'000} - ApplyBasisPoints(Money{600'000}, BOND_UNDERWRITING_FEE, Rounding::Up));
	CHECK(decision.memory.months_since_bond == 0);
	/* Not while rates are above the personality's, not within a year of the last bond. */
	snapshot.credit.base_rate = BasisPoints{550};
	CHECK(Find(Decide(snapshot), DirectorActionKind::IssueBond).empty());
	snapshot.credit.base_rate = BasisPoints{400};
	snapshot.memory.months_since_bond = 3;
	CHECK(Find(Decide(snapshot), DirectorActionKind::IssueBond).empty());

	/* A £1M bond maturing in a year that the cash could not pay is refinanced now with a new bond, and redeemed from its proceeds. */
	snapshot = MakeSnapshot(DirectorPersonality::Conservative);
	EnableBanking(snapshot);
	snapshot.own.loan = 1'000'000;
	snapshot.own.cash = 1'200'000;
	snapshot.credit.bonds = {{3, 1'000'000, BasisPoints{700}, 12, true, 1'010'000}};
	decision = Decide(snapshot);
	bonds = Find(decision, DirectorActionKind::IssueBond);
	REQUIRE(bonds.size() == 1);
	CHECK(bonds[0].reason == DirectorReason::IssueBondToRefinance);
	CHECK(bonds[0].amount == 1'000'000);
	std::vector<DirectorAction> redemptions = Find(decision, DirectorActionKind::RedeemBond);
	REQUIRE(redemptions.size() == 1);
	CHECK(redemptions[0].subject == 3);
	CHECK(redemptions[0].funded_by_previous); // paid by the new bond: never without it
	/* With the idle cash to pay it, no new bond: the cash redeems it. */
	snapshot.own.cash = 2'500'000;
	decision = Decide(snapshot);
	CHECK(Find(decision, DirectorActionKind::IssueBond).empty());
	REQUIRE(Find(decision, DirectorActionKind::RedeemBond).size() == 1);
	CHECK(Find(decision, DirectorActionKind::RedeemBond)[0].reason == DirectorReason::RedeemIdleCash);
	CHECK_FALSE(Find(decision, DirectorActionKind::RedeemBond)[0].funded_by_previous);
	/* Five years out, nothing needs doing. */
	snapshot.own.cash = 1'200'000;
	snapshot.credit.bonds[0].months_to_maturity = 60;
	snapshot.credit.bonds[0].coupon = BasisPoints{500};
	CHECK(Find(Decide(snapshot), DirectorActionKind::IssueBond).empty());
}

TEST_CASE("Finance director credit - collateral: free investments are pledged for a limit the business needs, pledges nothing needs are released", "[corporate]")
{
	/* The business needs capital, but every bank is at its limit: the opportunist pledges its investment in a rival to the Union. */
	DirectorSnapshot snapshot = MakeCashStrapped(DirectorPersonality::Opportunist, false);
	for (const Lender lender : {Lender::UnionCommercial, Lender::MeridianCapital}) {
		snapshot.credit.banks[to_underlying(lender)].draw_refusal = BankRefusal::AboveLimit;
		snapshot.credit.banks[to_underlying(lender)].available = 0;
	}
	snapshot.rivals = {MakeRival(RIVAL)};
	snapshot.rivals[0].held = ShareCount{3'000};
	snapshot.rivals[0].public_float = ShareCount{9'000};
	DirectorDecision decision = Decide(snapshot);
	std::vector<DirectorAction> pledges = Find(decision, DirectorActionKind::Pledge);
	REQUIRE(pledges.size() == 1);
	CHECK(pledges[0].reason == DirectorReason::PledgeForLimit);
	CHECK(pledges[0].lender == Lender::UnionCommercial);
	CHECK(pledges[0].other == RIVAL);
	CHECK(pledges[0].amount == 3'000);
	/* Never a raid's stake, never for a personality that does not pledge. */
	snapshot.memory.raid_target = RIVAL;
	snapshot.personality = DirectorPersonality::Raider;
	CHECK(Find(Decide(snapshot), DirectorActionKind::Pledge).empty());
	snapshot.memory.raid_target = CompanyID::Invalid();
	snapshot.personality = DirectorPersonality::Conservative;
	CHECK(Find(Decide(snapshot), DirectorActionKind::Pledge).empty());

	/* A pledge to a bank that lends nothing is released. */
	snapshot = MakeSnapshot(DirectorPersonality::Opportunist);
	EnableBanking(snapshot);
	snapshot.rivals = {MakeRival(RIVAL)};
	snapshot.rivals[0].held = ShareCount{3'000};
	snapshot.rivals[0].pledged = ShareCount{3'000};
	snapshot.credit.liens = {{5, Lender::MeridianCapital, RIVAL, ShareCount{3'000}, DebtRefusal::None}};
	std::vector<DirectorAction> releases = Find(Decide(snapshot), DirectorActionKind::Release);
	REQUIRE(releases.size() == 1);
	CHECK(releases[0].subject == 5);
	/* Not while the bank lends against it. */
	SetDebt(snapshot, 0, 400'000);
	CHECK(Find(Decide(snapshot), DirectorActionKind::Release).empty());
}

TEST_CASE("Finance director credit - cash-rich directors lend to sound rivals; raiders lend to weak ones", "[corporate]")
{
	/* A conservative with £4.6M spare and a rival rated A that has used its Crown loan: a Crown-sized loan, cheaper than the rival's bank. */
	DirectorSnapshot snapshot = MakeSnapshot(DirectorPersonality::Conservative);
	EnableBanking(snapshot);
	snapshot.rivals = {MakeRival(RIVAL)};
	DirectorRival &rival = snapshot.rivals[0];
	rival.crown_loan = 300'000;
	rival.cash = 100'000;
	rival.bank_rate = BasisPoints{650};
	DirectorDecision decision = Decide(snapshot);
	std::vector<DirectorAction> offers = Find(decision, DirectorActionKind::OfferLoan);
	REQUIRE(offers.size() == 1);
	CHECK(offers[0].reason == DirectorReason::OfferToRival);
	CHECK(offers[0].other == RIVAL);
	CHECK(offers[0].terms.principal == 300'000);
	CHECK(offers[0].terms.rate == BasisPoints{600});
	CHECK(offers[0].terms.term_months == DIRECTOR_LOAN_TERM_MONTHS);
	CHECK(decision.memory.months_since_loan_offer == 0);

	/* A rival's dear bank debt is worth refinancing too, up to a tenth of the lender's asset value. */
	rival.cash = 1'000'000;
	rival.bank_debt = 2'000'000;
	rival.debt_rate = BasisPoints{650};
	offers = Find(Decide(snapshot), DirectorActionKind::OfferLoan);
	REQUIRE(offers.size() == 1);
	CHECK(offers[0].terms.principal == 1'000'000);
	/* Not when the bank the rival owes is cheaper than the one that would lend to it now: the loan would not refinance that debt. */
	rival.debt_rate = BasisPoints{600};
	CHECK(Find(Decide(snapshot), DirectorActionKind::OfferLoan).empty());
	rival.debt_rate = BasisPoints{650};

	/* Not unsecured to a rival rated below the conservative's BBB; against its free shares of a third company, worth half as much again, it does. */
	rival.grade = CreditGrade::BB;
	CHECK(Find(Decide(snapshot), DirectorActionKind::OfferLoan).empty());
	rival.bank_debt = 0;
	rival.cash = 100'000;
	rival.security_issuer = OTHER;
	rival.security_free = ShareCount{5'000};
	rival.security_price = SharePrice{100 * POUND};
	offers = Find(Decide(snapshot), DirectorActionKind::OfferLoan);
	REQUIRE(offers.size() == 1);
	CHECK(offers[0].reason == DirectorReason::OfferSecured);
	CHECK(offers[0].terms.principal == 300'000);
	CHECK(offers[0].terms.security.issuer == OTHER);
	CHECK(offers[0].terms.security.quantity == 4'500);
	CHECK_FALSE(offers[0].terms.keep_collateral);
	rival.security_issuer = CompanyID::Invalid();
	rival.cash = 1'000'000;
	rival.bank_debt = 2'000'000;
	/* Not twice in a quarter. */
	snapshot.personality = DirectorPersonality::Opportunist;
	rival.bank_rate = BasisPoints{750};
	rival.debt_rate = BasisPoints{750};
	decision = Decide(snapshot);
	CHECK(Find(decision, DirectorActionKind::OfferLoan).size() == 1);
	CHECK(decision.memory.loan_offer_to == RIVAL);
	snapshot.memory.months_since_loan_offer = 1;
	CHECK(Find(Decide(snapshot), DirectorActionKind::OfferLoan).empty());
	/* Nor again to the company that answered its last proposal, for a year. */
	snapshot.memory.months_since_loan_offer = DIRECTOR_LOAN_OFFER_INTERVAL_MONTHS;
	snapshot.memory.loan_offer_to = RIVAL;
	CHECK(Find(Decide(snapshot), DirectorActionKind::OfferLoan).empty());
	snapshot.memory.months_since_loan_offer = DIRECTOR_LOAN_REPEAT_MONTHS;
	CHECK(Find(Decide(snapshot), DirectorActionKind::OfferLoan).size() == 1);
	snapshot.memory = {};
	/* Nothing a rival would decline: the opportunist's rate (the base rate plus its 2.5 % margin, 6.5 %) does not
	 * undercut a bank at 6.5 % by enough to refinance, and cash above a director's reserve needs no loan. */
	rival.bank_rate = BasisPoints{650};
	rival.debt_rate = BasisPoints{650};
	CHECK(Find(Decide(snapshot), DirectorActionKind::OfferLoan).empty());
	rival.cash = 200'000;
	CHECK(Find(Decide(snapshot), DirectorActionKind::OfferLoan).empty());
	rival.cash = 100'000;
	offers = Find(Decide(snapshot), DirectorActionKind::OfferLoan);
	REQUIRE(offers.size() == 1);
	CHECK(offers[0].terms.principal == 300'000);

	/* A raider lends to a weak rival (B) with dear bank debt: a large unsecured loan, three tenths of its market
	 * value, a little below its bank. Without bank debt to refinance, the rival would decline: no offer. */
	snapshot = MakeSnapshot(DirectorPersonality::Raider);
	EnableBanking(snapshot);
	snapshot.rivals = {MakeRival(RIVAL)};
	snapshot.rivals[0].grade = CreditGrade::B;
	snapshot.rivals[0].bank_rate = BasisPoints{1'300};
	CHECK(Find(Decide(snapshot), DirectorActionKind::OfferLoan).empty());
	snapshot.rivals[0].bank_debt = 1'000'000;
	snapshot.rivals[0].debt_rate = BasisPoints{1'300};
	decision = Decide(snapshot);
	offers = Find(decision, DirectorActionKind::OfferLoan);
	REQUIRE(offers.size() == 1);
	CHECK(offers[0].reason == DirectorReason::OfferToWeakRival);
	CHECK(offers[0].terms.principal == 600'000);
	CHECK(offers[0].terms.rate == BasisPoints{1'250});
	CHECK(IsDirectorActionPredatory(offers[0]));
	/* Passive directors never lend to win a rival; a sound rival is no prey either. */
	snapshot.aggression = DirectorAggression::Passive;
	CHECK(Find(Decide(snapshot), DirectorActionKind::OfferLoan).empty());
	snapshot.aggression = DirectorAggression::Normal;
	snapshot.rivals[0].grade = CreditGrade::BBB;
	CHECK(Find(Decide(snapshot), DirectorActionKind::OfferLoan).empty());
}

TEST_CASE("Finance director credit - offers and requests are answered on their merits", "[corporate]")
{
	/* Short of capital: a loan cheaper than the Union is taken, and the director borrows nothing else this month. */
	DirectorSnapshot snapshot = MakeCashStrapped(DirectorPersonality::Opportunist, false);
	DirectorLoanOffer offer{9, OTHER, SELF, true, {500'000, BasisPoints{550}, 36, {}, false}, DebtRefusal::None};
	snapshot.credit.offers = {offer};
	DirectorDecision decision = Decide(snapshot);
	REQUIRE(Find(decision, DirectorActionKind::AcceptLoan).size() == 1);
	CHECK(Find(decision, DirectorActionKind::AcceptLoan)[0].reason == DirectorReason::AcceptOffer);
	CHECK(Find(decision, DirectorActionKind::AcceptLoan)[0].subject == 9);
	CHECK(Find(decision, DirectorActionKind::Draw).empty());
	CHECK(IsDirectorActionBorrowing(Find(decision, DirectorActionKind::AcceptLoan)[0]));

	/* Dearer than the Union: declined, and the Union lends. */
	snapshot.credit.offers[0].terms.rate = BasisPoints{650};
	decision = Decide(snapshot);
	REQUIRE(Find(decision, DirectorActionKind::DeclineLoan).size() == 1);
	CHECK(Find(decision, DirectorActionKind::DeclineLoan)[0].reason == DirectorReason::DeclineTooDear);
	CHECK(Find(decision, DirectorActionKind::Draw).size() == 1);

	/* From a lender that holds 12 % of the company, a loan the size of a tenth of its value is a risk to control. */
	snapshot = MakeCashStrapped(DirectorPersonality::Opportunist, true);
	snapshot.own.held_by[OTHER.base()] = ShareCount{2'000};
	snapshot.own.public_float = ShareCount{4'666};
	snapshot.credit.offers = {{9, OTHER, SELF, true, {1'000'000, BasisPoints{550}, 36, {}, false}, DebtRefusal::None}};
	decision = Decide(snapshot);
	REQUIRE(Find(decision, DirectorActionKind::DeclineLoan).size() == 1);
	CHECK(Find(decision, DirectorActionKind::DeclineLoan)[0].reason == DirectorReason::DeclineControlRisk);

	/* A cash-rich company needs nothing. */
	snapshot = MakeSnapshot(DirectorPersonality::Opportunist);
	EnableBanking(snapshot);
	snapshot.credit.offers = {offer};
	decision = Decide(snapshot);
	REQUIRE(Find(decision, DirectorActionKind::DeclineLoan).size() == 1);
	CHECK(Find(decision, DirectorActionKind::DeclineLoan)[0].reason == DirectorReason::DeclineUnneeded);

	/* Cheaper money refinances Meridian's dear loan: accepted, and Meridian repaid at once. */
	snapshot = MakeSnapshot(DirectorPersonality::Opportunist);
	MakeUnlisted(snapshot.own);
	EnableBanking(snapshot);
	SetDebt(snapshot, 0, 1'000'000);
	snapshot.own.cash = 1'750'000;
	snapshot.credit.offers = {{9, OTHER, SELF, true, {800'000, BasisPoints{600}, 36, {}, false}, DebtRefusal::None}};
	decision = Decide(snapshot);
	REQUIRE(decision.actions.size() >= 2);
	CHECK(decision.actions[0].kind == DirectorActionKind::AcceptLoan);
	CHECK(decision.actions[1].kind == DirectorActionKind::Repay);
	CHECK(decision.actions[1].lender == Lender::MeridianCapital);
	CHECK(decision.actions[1].reason == DirectorReason::RepayRefinanced);
	CHECK(decision.actions[1].amount == 800'000);
	CHECK(decision.actions[1].funded_by_previous);

	/* As a lender: a request of a sound rival at a rate that pays is accepted within the lending budget. */
	snapshot = MakeSnapshot(DirectorPersonality::Conservative);
	EnableBanking(snapshot);
	snapshot.rivals = {MakeRival(RIVAL)};
	snapshot.credit.offers = {{4, RIVAL, SELF, false, {500'000, BasisPoints{650}, 36, {}, false}, DebtRefusal::None}};
	decision = Decide(snapshot);
	REQUIRE(Find(decision, DirectorActionKind::AcceptLoan).size() == 1);
	CHECK(Find(decision, DirectorActionKind::AcceptLoan)[0].reason == DirectorReason::AcceptRequest);
	CHECK(Find(decision, DirectorActionKind::AcceptLoan)[0].cash == -500'000);
	snapshot.rivals[0].grade = CreditGrade::BB;
	CHECK(Find(Decide(snapshot), DirectorActionKind::DeclineLoan)[0].reason == DirectorReason::DeclineUnsound);
	snapshot.rivals[0].grade = CreditGrade::A;
	snapshot.credit.offers[0].terms.principal = 3'000'000;
	CHECK(Find(Decide(snapshot), DirectorActionKind::DeclineLoan)[0].reason == DirectorReason::DeclineNoBudget);
	/* What the system would refuse is declined as such. */
	snapshot.credit.offers[0].accept_refusal = DebtRefusal::OfferExpired;
	CHECK(Find(Decide(snapshot), DirectorActionKind::DeclineLoan)[0].reason == DirectorReason::DeclineRefused);
}

/**
 * A raider holding 30 % of a rival whose founder holds 40 %: control is in reach through a tender offer.
 * @param personality The director's personality.
 * @return The snapshot.
 */
static DirectorSnapshot MakeRaid(DirectorPersonality personality)
{
	DirectorSnapshot snapshot = MakeSnapshot(personality);
	EnableBanking(snapshot);
	snapshot.rivals = {MakeRival(RIVAL)};
	DirectorRival &rival = snapshot.rivals[0];
	rival.held = ShareCount{6'000};
	rival.public_float = ShareCount{6'000};
	rival.toehold_cost = 0;
	return snapshot;
}

TEST_CASE("Finance director credit - a raider launches a tender offer priced from the bankers' estimate", "[corporate]")
{
	DirectorSnapshot snapshot = MakeRaid(DirectorPersonality::Raider);
	DirectorDecision decision = Decide(snapshot);
	std::vector<DirectorAction> launches = Find(decision, DirectorActionKind::LaunchTender);
	REQUIRE(launches.size() == 1);
	const DirectorAction &launch = launches[0];
	CHECK(launch.reason == DirectorReason::TenderForControl);
	CHECK(launch.other == RIVAL);
	CHECK(launch.condition == DIRECTOR_TENDER_CONDITION);
	/* The shares that lift the raider to 55 %, at the lowest price the bankers give 65 %: about 20 % over the market, below the 30 % control is worth. */
	CHECK(launch.amount == 5'000);
	CHECK(launch.price > SharePrice{115 * POUND});
	CHECK(launch.price <= SharePrice{121 * POUND});
	CHECK(launch.detail >= GetDirectorCreditProfile(DirectorPersonality::Raider).tender_min_chance);
	CHECK(launch.lender == Lender::End);
	CHECK(launch.borrow == 0);
	CHECK(decision.memory.raid_target == RIVAL);
	CHECK(decision.memory.months_since_deal == 0);
	CHECK(IsDirectorActionPredatory(launch));

	/* With little cash of its own the offer is financed against the shares it buys, at the cheaper bank. */
	snapshot.own.cash = 500'000;
	launches = Find(Decide(snapshot), DirectorActionKind::LaunchTender);
	REQUIRE(launches.size() == 1);
	CHECK(launches[0].lender == Lender::UnionCommercial);
	CHECK(launches[0].borrow > 0);
	CHECK(IsDirectorActionBorrowing(launches[0]));

	/* Not when passive, not while digesting a deal, not while waiting after a failed offer, not without a quarter of the shares. */
	snapshot = MakeRaid(DirectorPersonality::Raider);
	snapshot.aggression = DirectorAggression::Passive;
	CHECK(Find(Decide(snapshot), DirectorActionKind::LaunchTender).empty());
	snapshot.aggression = DirectorAggression::Normal;
	snapshot.memory.months_since_deal = 5;
	CHECK(Find(Decide(snapshot), DirectorActionKind::LaunchTender).empty());
	snapshot.memory.months_since_deal = UINT8_MAX;
	snapshot.rivals[0].cooling_off = true;
	CHECK(Find(Decide(snapshot), DirectorActionKind::LaunchTender).empty());
	snapshot.rivals[0].cooling_off = false;
	snapshot.rivals[0].held = ShareCount{4'000};
	snapshot.rivals[0].public_float = ShareCount{8'000};
	CHECK(Find(Decide(snapshot), DirectorActionKind::LaunchTender).empty());
	/* A conservative never; an opportunist only for a bargain when directors are aggressive. */
	snapshot = MakeRaid(DirectorPersonality::Conservative);
	CHECK(Find(Decide(snapshot), DirectorActionKind::LaunchTender).empty());
	snapshot.personality = DirectorPersonality::Opportunist;
	snapshot.aggression = DirectorAggression::Aggressive;
	CHECK(Find(Decide(snapshot), DirectorActionKind::LaunchTender).empty());
}

TEST_CASE("Finance director credit - contests: a rival offer, a raise while worth it, a withdrawal when not", "[corporate]")
{
	/* Another company bid £112 for a company in play: the raider needs no stake to compete and bids what its bankers need, below its worth. */
	DirectorSnapshot snapshot = MakeSnapshot(DirectorPersonality::Raider);
	EnableBanking(snapshot);
	snapshot.rivals = {MakeRival(RIVAL)};
	snapshot.rivals[0].in_play = true;
	DirectorTenderOffer other_offer;
	other_offer.id = 7;
	other_offer.bidder = OTHER;
	other_offer.target = RIVAL;
	other_offer.price = SharePrice{112 * POUND};
	other_offer.sought = ShareCount{11'000};
	other_offer.condition = DIRECTOR_TENDER_CONDITION;
	other_offer.best = true;
	other_offer.market_price = SharePrice{100 * POUND};
	other_offer.fair_value = SharePrice{100 * POUND};
	snapshot.credit.tenders_open = {other_offer};
	std::vector<DirectorAction> launches = Find(Decide(snapshot), DirectorActionKind::LaunchTender);
	REQUIRE(launches.size() == 1);
	CHECK(launches[0].reason == DirectorReason::TenderContest);
	CHECK(launches[0].price >= SharePrice{115 * POUND});
	CHECK(launches[0].price <= SharePrice{130 * POUND});

	/* Outbid at £118 with raises left: raised past the rival by the step, still below its worth. */
	snapshot = MakeRaid(DirectorPersonality::Raider);
	snapshot.rivals[0].in_play = true;
	DirectorTenderOffer own_offer = other_offer;
	own_offer.id = 5;
	own_offer.bidder = SELF;
	own_offer.price = SharePrice{115 * POUND};
	own_offer.sought = ShareCount{5'000};
	own_offer.best = false;
	own_offer.raises_left = 3;
	other_offer.price = SharePrice{118 * POUND};
	snapshot.credit.tenders_open = {own_offer, other_offer};
	DirectorDecision decision = Decide(snapshot);
	std::vector<DirectorAction> raises = Find(decision, DirectorActionKind::RaiseTender);
	REQUIRE(raises.size() == 1);
	CHECK(raises[0].subject == 5);
	CHECK(raises[0].reason == DirectorReason::TenderRaise);
	CHECK(raises[0].price >= GetTenderMinimumPrice(SharePrice{100 * POUND}, SharePrice{118 * POUND}));
	CHECK(raises[0].price <= SharePrice{130 * POUND});

	/* Outbid at £135, beyond what the target is worth to it: it withdraws, and does not tender its own shares to the rival. */
	snapshot.credit.tenders_open[1].price = SharePrice{135 * POUND};
	decision = Decide(snapshot);
	CHECK(Find(decision, DirectorActionKind::RaiseTender).empty());
	REQUIRE(Find(decision, DirectorActionKind::WithdrawTender).size() == 1);
	CHECK(Find(decision, DirectorActionKind::WithdrawTender)[0].subject == 5);
	CHECK(Find(decision, DirectorActionKind::TenderShares).empty());
}

TEST_CASE("Finance director credit - shareholders tender on the merits; boards fight cheap bids, not generous ones", "[corporate]")
{
	/* An opportunist with 5 % of a company in play: £120 is 20 % over what the shares are worth, so it tenders them. */
	DirectorSnapshot snapshot = MakeSnapshot(DirectorPersonality::Opportunist);
	EnableBanking(snapshot);
	snapshot.rivals = {MakeRival(RIVAL)};
	snapshot.rivals[0].held = ShareCount{1'000};
	snapshot.rivals[0].public_float = ShareCount{11'000};
	DirectorTenderOffer offer;
	offer.id = 6;
	offer.bidder = OTHER;
	offer.target = RIVAL;
	offer.price = SharePrice{120 * POUND};
	offer.market_price = SharePrice{100 * POUND};
	offer.fair_value = SharePrice{100 * POUND};
	offer.viewer_free = ShareCount{1'000};
	snapshot.credit.tenders_open = {offer};
	std::vector<DirectorAction> tenders = Find(Decide(snapshot), DirectorActionKind::TenderShares);
	REQUIRE(tenders.size() == 1);
	CHECK(tenders[0].amount == 1'000);
	CHECK(tenders[0].subject == 6);
	/* At 3 % over it keeps them. */
	snapshot.credit.tenders_open[0].price = SharePrice{103 * POUND};
	CHECK(Find(Decide(snapshot), DirectorActionKind::TenderShares).empty());

	/* An offer for the director's own company at 4 % over its fair value that may give the bidder control: the board fights it. */
	snapshot = MakeSnapshot(DirectorPersonality::Opportunist);
	EnableBanking(snapshot);
	snapshot.own.total_shares = ShareCount{22'222};
	snapshot.own.public_float = ShareCount{6'222};
	snapshot.own.held_by[RIVAL.base()] = ShareCount{6'000};
	snapshot.own.fortune = 1'000'000;
	snapshot.own.injection_range = {500, 1'000'000};
	snapshot.own.buyback_range = {1, 1'111};
	DirectorTenderOffer bid;
	bid.id = 8;
	bid.bidder = RIVAL;
	bid.target = SELF;
	bid.price = SharePrice{520 * POUND};
	bid.fair_value = SharePrice{500 * POUND};
	bid.market_price = SharePrice{500 * POUND};
	bid.stake_if_filled = BasisPoints{6'000};
	bid.success_chance = BasisPoints{5'000};
	snapshot.credit.tenders_open = {bid};
	DirectorDecision decision = Decide(snapshot);
	CHECK(Find(decision, DirectorActionKind::InjectFortune).size() == 1);
	CHECK(Find(decision, DirectorActionKind::Buyback).size() == 1);
	/* At 30 % over, more than an opportunist's board asks, the shareholders decide. */
	snapshot.credit.tenders_open[0].price = SharePrice{650 * POUND};
	decision = Decide(snapshot);
	CHECK(Find(decision, DirectorActionKind::InjectFortune).empty());
	CHECK(Find(decision, DirectorActionKind::Buyback).empty());
	/* A conservative's board holds out for 40 %. */
	snapshot.personality = DirectorPersonality::Conservative;
	CHECK(Find(Decide(snapshot), DirectorActionKind::InjectFortune).size() == 1);
}

TEST_CASE("Finance director credit - auction lots: below value for an investor, a premium for a raider's stake", "[corporate]")
{
	DirectorSnapshot snapshot = MakeSnapshot(DirectorPersonality::Opportunist);
	EnableBanking(snapshot);
	snapshot.rivals = {MakeRival(RIVAL)};
	snapshot.rivals[0].buy_max = 0;
	snapshot.credit.auctions = {{3, RIVAL, ShareCount{1'000}, BasisPoints{500}, 80'000, 100'000, 0, DebtRefusal::None}};
	std::vector<DirectorAction> bids = Find(Decide(snapshot), DirectorActionKind::Bid);
	REQUIRE(bids.size() == 1);
	CHECK(bids[0].reason == DirectorReason::BidAsInvestment);
	CHECK(bids[0].subject == 3);
	CHECK(bids[0].amount == 90'000);
	/* A conservative stays below disclosure: a 5 % lot is too much for it. */
	snapshot.personality = DirectorPersonality::Conservative;
	CHECK(Find(Decide(snapshot), DirectorActionKind::Bid).empty());
	/* A lot it may not bid for is left alone; a standing bid stands. */
	snapshot.personality = DirectorPersonality::Opportunist;
	snapshot.credit.auctions[0].bid_refusal = DebtRefusal::ExcludedBidder;
	CHECK(Find(Decide(snapshot), DirectorActionKind::Bid).empty());
	snapshot.credit.auctions[0].bid_refusal = DebtRefusal::None;
	snapshot.credit.auctions[0].own_bid = 85'000;
	CHECK(Find(Decide(snapshot), DirectorActionKind::Bid).empty());

	/* A raider pays more for a lot of its raid's target: the value plus half its control premium. */
	snapshot = MakeSnapshot(DirectorPersonality::Raider);
	EnableBanking(snapshot);
	snapshot.rivals = {MakeRival(RIVAL)};
	snapshot.rivals[0].buy_max = 0;
	snapshot.memory.raid_target = RIVAL;
	snapshot.credit.auctions = {{3, RIVAL, ShareCount{1'000}, BasisPoints{500}, 80'000, 100'000, 0, DebtRefusal::None}};
	bids = Find(Decide(snapshot), DirectorActionKind::Bid);
	REQUIRE(bids.size() == 1);
	CHECK(bids[0].reason == DirectorReason::BidForStake);
	CHECK(bids[0].amount == 115'000);
	snapshot.aggression = DirectorAggression::Passive;
	for (const DirectorAction &action : Decide(snapshot).actions) CHECK(action.reason != DirectorReason::BidForStake);
}

TEST_CASE("Finance director credit - a company in liquidation is bought when its business pays for it", "[corporate]")
{
	DirectorSnapshot snapshot = MakeSnapshot(DirectorPersonality::Raider);
	EnableBanking(snapshot);
	snapshot.rivals = {MakeRival(RIVAL)};
	snapshot.rivals[0].rung = InsolvencyRung::Liquidation;
	snapshot.credit.for_sale = {{RIVAL, 2'000'000, true}};
	DirectorDecision decision = Decide(snapshot);
	REQUIRE(!decision.actions.empty());
	CHECK(decision.actions.back().kind == DirectorActionKind::BuyCompany);
	CHECK(decision.actions.back().other == RIVAL);
	CHECK(decision.memory.months_since_deal == 0);
	/* Not at more than six years of its earnings, not without being asked, not when passive. */
	snapshot.credit.for_sale[0].price = 3'100'000;
	CHECK(Find(Decide(snapshot), DirectorActionKind::BuyCompany).empty());
	snapshot.credit.for_sale[0].price = 2'000'000;
	snapshot.credit.for_sale[0].may_buy = false;
	CHECK(Find(Decide(snapshot), DirectorActionKind::BuyCompany).empty());
	snapshot.credit.for_sale[0].may_buy = true;
	snapshot.aggression = DirectorAggression::Passive;
	CHECK(Find(Decide(snapshot), DirectorActionKind::BuyCompany).empty());
}

TEST_CASE("Finance director credit - a controlled company is merged with its own cash paying for the buy-out", "[corporate]")
{
	/* £600k of cash (£200k spare) and no bank: the buy-out of £1.2M is more than the director's cash, but the target's £3M pays it. */
	DirectorSnapshot snapshot = MakeSnapshot(DirectorPersonality::Raider);
	snapshot.own.cash = 600'000;
	snapshot.rivals = {MakeRival(RIVAL)};
	DirectorRival &target = snapshot.rivals[0];
	target.held = ShareCount{10'200};
	target.public_float = ShareCount{1'800};
	target.cash = 3'000'000;
	target.merger_allowed = true;
	target.merger_cost = 1'200'000;
	target.merger_target_cash = 1'200'000;
	DirectorDecision decision = Decide(snapshot);
	REQUIRE_FALSE(decision.actions.empty());
	CHECK(decision.actions.back().kind == DirectorActionKind::Merge);
	CHECK(Find(decision, DirectorActionKind::Draw).empty());

	/* When the target's cash pays only a quarter, the rest is more than the director's cash, and without a bank it waits. */
	target.cash = 300'000;
	target.merger_target_cash = 300'000;
	target.merger_allowed = false;
	target.merger_refusal = StockRefusal::NotEnoughCash;
	CHECK(Find(Decide(snapshot), DirectorActionKind::Merge).empty());
	/* An overdrawn target's overdraft is the director's to cover too. */
	target.cash = -100'000;
	target.merger_target_cash = -100'000;
	target.merger_cost = 400'000;
	CHECK(Find(Decide(snapshot), DirectorActionKind::Merge).empty());
}

TEST_CASE("Finance director credit - distress: arrears are cured before anything else, the company files when nothing can pay", "[corporate]")
{
	/* £200k overdue to the Union, £50k of cash, the Crown's £300k untouched: the Crown pays, the Union is repaid at once, the dividend goes. */
	DirectorSnapshot snapshot = MakeSnapshot(DirectorPersonality::Opportunist);
	EnableBanking(snapshot);
	snapshot.rivals = {MakeRival(RIVAL)};
	snapshot.own.cash = 50'000;
	snapshot.own.loan = 200'000;
	snapshot.own.arrears = 200'000;
	snapshot.own.dividend_per_share = SharePrice{2 * POUND};
	snapshot.own.dividend_range = {0, 0};
	snapshot.credit.banks[to_underlying(Lender::UnionCommercial)].drawn = 200'000;
	snapshot.credit.banks[to_underlying(Lender::UnionCommercial)].arrears = 200'000;
	snapshot.credit.distress = {InsolvencyRung::Arrears, 2, true, 200'000, 0, 0, 0, 0, false, BasisPoints{0}, CompanyID::Invalid(), 0};
	DirectorDecision decision = Decide(snapshot);
	REQUIRE(decision.actions.size() >= 3);
	CHECK(decision.actions[0].kind == DirectorActionKind::Draw);
	CHECK(decision.actions[0].lender == Lender::CrownSavings);
	CHECK(decision.actions[0].reason == DirectorReason::CureArrears);
	CHECK(decision.actions[0].amount == 150'000);
	CHECK(decision.actions[1].kind == DirectorActionKind::Repay);
	CHECK(decision.actions[1].lender == Lender::UnionCommercial);
	CHECK(decision.actions[1].amount == 200'000);
	CHECK(Find(decision, DirectorActionKind::SetDividend).size() == 1);
	for (const DirectorAction &action : decision.actions) CHECK_FALSE(IsDirectorActionDiscretionary(action));

	/* Holdings pay what the Crown cannot; a raid's stake only once the default is a month away. */
	snapshot.credit.banks[to_underlying(Lender::CrownSavings)].available = 0;
	snapshot.rivals[0].held = ShareCount{3'000};
	snapshot.rivals[0].sell_max = 1'000;
	snapshot.memory.raid_target = RIVAL;
	decision = Decide(snapshot);
	CHECK(FindReason(decision, DirectorReason::SellToCureArrears).empty());
	snapshot.credit.distress.months_to_deadline = 1;
	snapshot.credit.distress.sellable = 300'000;
	decision = Decide(snapshot);
	REQUIRE(FindReason(decision, DirectorReason::SellToCureArrears).size() == 1);
	CHECK(FindReason(decision, DirectorReason::SellToCureArrears)[0].other == RIVAL);

	/* £1M overdue a month before the default, and nothing that could pay it: the company files, and does nothing else. */
	snapshot = MakeSnapshot(DirectorPersonality::Raider);
	EnableBanking(snapshot);
	snapshot.own.cash = 0;
	snapshot.own.loan = 1'300'000;
	snapshot.own.arrears = 1'000'000;
	snapshot.credit.banks[to_underlying(Lender::CrownSavings)].available = 0;
	snapshot.credit.distress = {InsolvencyRung::Arrears, 1, true, 1'000'000, 0, 0, 0, 0, true, BasisPoints{6'000}, CompanyID::Invalid(), 0};
	decision = Decide(snapshot);
	REQUIRE(decision.actions.size() == 1);
	CHECK(decision.actions[0].kind == DirectorActionKind::File);
	/* Two months before it it files only when the preview leaves the founder in control (here 60 %), and never with the means to pay. */
	snapshot.credit.distress.months_to_deadline = 2;
	CHECK(Find(Decide(snapshot), DirectorActionKind::File).size() == 1);
	snapshot.credit.distress.founder_stake_after = BasisPoints{3'000};
	CHECK(Find(Decide(snapshot), DirectorActionKind::File).empty());
	snapshot.credit.distress.months_to_deadline = 1;
	snapshot.credit.distress.sellable = 1'000'000;
	CHECK(Find(Decide(snapshot), DirectorActionKind::File).empty());

	/* On probation, cash beyond two reserves repays the restructured loan early, and nothing discretionary happens. */
	snapshot = MakeSnapshot(DirectorPersonality::Raider);
	EnableBanking(snapshot);
	snapshot.rivals = {MakeRival(RIVAL)};
	snapshot.own.cash = 2'000'000;
	snapshot.own.loan = 500'000;
	snapshot.credit.distress.rung = InsolvencyRung::Probation;
	snapshot.credit.distress.restructured_loan = 7;
	snapshot.credit.distress.restructured_debt = 500'000;
	decision = Decide(snapshot);
	REQUIRE(Find(decision, DirectorActionKind::RepayRestructured).size() == 1);
	CHECK(Find(decision, DirectorActionKind::RepayRestructured)[0].subject == 7);
	CHECK(Find(decision, DirectorActionKind::RepayRestructured)[0].amount == 500'000);
	CHECK(Find(decision, DirectorActionKind::Buy).empty());
}

TEST_CASE("Finance director credit - every decision keeps the director's promises, over random snapshots with banking on", "[corporate]")
{
	/* A deterministic generator: a 64 bit LCG returning its upper half. */
	uint64_t state = 20261202;
	auto next = [&state]() {
		state = state * 6364136223846793005ULL + 1442695040888963407ULL;
		return static_cast<uint32_t>(state >> 32);
	};
	auto pick = [&next](int64_t lo, int64_t hi) { return lo + static_cast<int64_t>(ScaleRandomNumber(next(), static_cast<uint32_t>(hi - lo + 1))); };
	auto chance = [&next](int percent) { return next() % 100 < static_cast<uint32_t>(percent); };

	for (int round = 0; round < 2'000; round++) {
		DirectorSnapshot snapshot = MakeSnapshot(static_cast<DirectorPersonality>(round % DIRECTOR_PERSONALITY_COUNT));
		snapshot.aggression = static_cast<DirectorAggression>((round / DIRECTOR_PERSONALITY_COUNT) % DIRECTOR_AGGRESSION_COUNT);
		snapshot.board_meeting = chance(30);
		snapshot.phase = static_cast<ClimatePhase>(pick(0, CLIMATE_PHASE_COUNT - 1));
		snapshot.random = next();
		snapshot.memory.months_since_borrowing = static_cast<uint8_t>(pick(0, 12));
		snapshot.memory.months_since_bond = static_cast<uint8_t>(pick(0, 30));
		snapshot.memory.months_since_deal = static_cast<uint8_t>(pick(0, 30));
		snapshot.memory.months_since_loan_offer = static_cast<uint8_t>(pick(0, 6));
		if (chance(50)) MakeUnlisted(snapshot.own);
		EnableBanking(snapshot);
		DirectorOwnCompany &own = snapshot.own;
		DirectorCredit &credit = snapshot.credit;
		own.cash = pick(-200'000, 8'000'000);
		own.escrow = chance(20) ? Money{pick(0, std::max<int64_t>(static_cast<int64_t>(own.cash), 0))} : Money{0};
		own.annual_earnings = pick(-500'000, 3'000'000);
		credit.asset_value = pick(0, 20'000'000);
		credit.ebit = pick(-500'000, 3'000'000);
		credit.vehicles = pick(0, 6'000'000);
		credit.base_rate = BasisPoints{static_cast<int32_t>(pick(200, 1'000))};
		credit.grade = static_cast<CreditGrade>(pick(0, CREDIT_GRADE_COUNT - 2));
		const Money crown = pick(0, 300'000);
		const Money union_debt = chance(50) ? Money{pick(0, 3'000'000)} : Money{0};
		const Money meridian_debt = chance(40) ? Money{pick(0, 3'000'000)} : Money{0};
		credit.banks[to_underlying(Lender::CrownSavings)].drawn = crown;
		credit.banks[to_underlying(Lender::CrownSavings)].available = own.max_loan - crown;
		credit.banks[to_underlying(Lender::UnionCommercial)].drawn = union_debt;
		credit.banks[to_underlying(Lender::UnionCommercial)].available = pick(0, 3'000'000);
		credit.banks[to_underlying(Lender::UnionCommercial)].rate = BasisPoints{static_cast<int32_t>(credit.base_rate.base() + pick(200, 600))};
		if (chance(30)) credit.banks[to_underlying(Lender::UnionCommercial)].draw_refusal = BankRefusal::GradeTooLow;
		if (chance(10) && union_debt > 0) {
			credit.banks[to_underlying(Lender::UnionCommercial)].due = pick(1, static_cast<int64_t>(union_debt));
			credit.banks[to_underlying(Lender::UnionCommercial)].due_months = static_cast<uint8_t>(pick(0, 8));
		}
		credit.banks[to_underlying(Lender::MeridianCapital)].drawn = meridian_debt;
		credit.banks[to_underlying(Lender::MeridianCapital)].available = pick(0, 5'000'000);
		credit.banks[to_underlying(Lender::MeridianCapital)].rate = BasisPoints{static_cast<int32_t>(credit.base_rate.base() + pick(500, 1'500))};
		credit.banks[to_underlying(Lender::MeridianCapital)].covenant_grade_headroom = static_cast<int>(pick(0, 5));
		credit.banks[to_underlying(Lender::MeridianCapital)].covenant_debt_headroom = pick(0, 5'000'000);
		if (chance(5) && meridian_debt > 0) credit.banks[to_underlying(Lender::MeridianCapital)].called = true;
		Money bonds = 0;
		if (own.listed && chance(30)) {
			const Money face = pick(50'000, 2'000'000);
			credit.bonds.push_back({11, face, BasisPoints{static_cast<int32_t>(pick(300, 1'200))}, static_cast<uint16_t>(pick(1, 240)), chance(80), face + face / 50});
			bonds = face;
		}
		for (DirectorBondTerm &term : credit.bond_terms) {
			if (chance(20)) term.refusal = DebtRefusal::GradeTooLow;
			term.max_face = pick(0, 4'000'000);
		}
		own.loan = crown + union_debt + meridian_debt + bonds;
		if (chance(15)) {
			own.arrears = pick(1, 1'000'000);
			credit.banks[to_underlying(Lender::UnionCommercial)].arrears = std::min(own.arrears, union_debt);
			credit.distress = {InsolvencyRung::Arrears, static_cast<uint8_t>(pick(0, 3)), chance(70), own.arrears, 0, pick(0, 1'000'000), 0, 0, false, BasisPoints{0}, CompanyID::Invalid(), 0};
		} else if (chance(5)) {
			credit.distress.rung = InsolvencyRung::Probation;
			credit.distress.restructured_loan = 5;
			credit.distress.restructured_debt = pick(0, 1'000'000);
		}

		for (const CompanyID id : {RIVAL, OTHER}) {
			DirectorRival rival = MakeRival(id);
			rival.human = chance(20);
			rival.listed = chance(85);
			rival.fair_value = SharePrice{pick(10, 500) * POUND};
			rival.price = SharePrice{rival.fair_value.base() / 100 * pick(70, 130)};
			rival.founder_shares = ShareCount{pick(3'000, 12'000)};
			rival.held = ShareCount{pick(0, (rival.total_shares - rival.founder_shares).base())};
			rival.public_float = rival.total_shares - rival.founder_shares - rival.held;
			rival.pledged = ShareCount{pick(0, rival.held.base())};
			rival.annual_earnings = pick(-300'000, 2'000'000);
			rival.grade = static_cast<CreditGrade>(pick(0, CREDIT_GRADE_COUNT - 1));
			rival.bank_rate = chance(70) ? BasisPoints{static_cast<int32_t>(credit.base_rate.base() + pick(200, 1'500))} : BasisPoints{0};
			rival.bank_debt = chance(40) ? Money{pick(0, 3'000'000)} : Money{0};
			rival.debt_rate = rival.bank_debt > 0 ? BasisPoints{static_cast<int32_t>(credit.base_rate.base() + pick(200, 1'500))} : BasisPoints{0};
			rival.cash = pick(-100'000, 10'000'000);
			rival.crown_loan = pick(0, 300'000);
			rival.in_arrears = chance(10);
			rival.in_play = chance(15);
			rival.cooling_off = chance(10);
			rival.buy_max = rival.listed ? pick(0, rival.public_float.base()) : 0;
			rival.sell_max = rival.listed ? pick(0, (rival.held - rival.pledged).base()) : 0;
			rival.toehold_cost = rival.listed ? EstimateToeholdCost(rival) : Money{0};
			rival.asset_value = pick(0, 10'000'000);
			if (HasMergerControl(rival.held, rival.total_shares)) {
				rival.merger_allowed = chance(50);
				rival.merger_refusal = rival.merger_allowed ? StockRefusal::None : StockRefusal::NotEnoughCash;
				rival.merger_cost = pick(0, 10'000'000);
			}
			snapshot.memory.months_held[id] = static_cast<uint8_t>(pick(0, 30));
			snapshot.rivals.push_back(rival);
			if (chance(20)) credit.auctions.push_back({static_cast<uint32_t>(20 + id.base()), id, ShareCount{1'000}, BasisPoints{500}, pick(10'000, 100'000), pick(10'000, 150'000), chance(20) ? Money{pick(1, 100'000)} : Money{0}, chance(80) ? DebtRefusal::None : DebtRefusal::ExcludedBidder});
			if (chance(20)) credit.offers.push_back({static_cast<uint32_t>(30 + id.base()), id, SELF, chance(50), {pick(10'000, 2'000'000), BasisPoints{static_cast<int32_t>(credit.base_rate.base() + pick(0, 1'500))}, 36, {}, false}, chance(80) ? DebtRefusal::None : DebtRefusal::OfferExpired});
			if (rival.in_play) {
				DirectorTenderOffer offer;
				offer.id = static_cast<uint32_t>(40 + id.base());
				offer.bidder = chance(30) ? SELF : (id == RIVAL ? OTHER : RIVAL);
				offer.target = id;
				offer.price = ScaleSharePrice(rival.price, BasisPoints{static_cast<int32_t>(pick(11'000, 14'000))}, Rounding::Down);
				offer.sought = rival.public_float;
				offer.condition = DIRECTOR_TENDER_CONDITION;
				offer.best = chance(50);
				offer.raises_left = static_cast<uint8_t>(pick(0, 3));
				offer.success_chance = BasisPoints{static_cast<int32_t>(pick(0, 10'000))};
				offer.months_left = static_cast<uint8_t>(pick(1, 3));
				offer.market_price = rival.price;
				offer.fair_value = rival.fair_value;
				offer.viewer_free = rival.held - rival.pledged;
				credit.tenders_open.push_back(offer);
			}
			if (rival.rung == InsolvencyRung::Solvent && chance(5)) credit.for_sale.push_back({id, pick(100'000, 5'000'000), chance(60)});
		}

		INFO("round " << round);
		const DirectorDecision decision = Decide(snapshot);

		/* The same snapshot always gives the same decision. */
		const DirectorDecision again = DecideDirectorActions(snapshot, TestMarkets(snapshot));
		CHECK(again.memory == decision.memory);
		REQUIRE(again.actions.size() == decision.actions.size());
		for (size_t i = 0; i < decision.actions.size(); i++) {
			CHECK(again.actions[i].kind == decision.actions[i].kind);
			CHECK(again.actions[i].reason == decision.actions[i].reason);
			CHECK(again.actions[i].amount == decision.actions[i].amount);
			CHECK(again.actions[i].subject == decision.actions[i].subject);
		}
		/* In arrears, the first action cures (or files), whatever else follows. */
		if (own.arrears > 0 && !decision.actions.empty()) {
			const DirectorReason first = decision.actions.front().reason;
			const bool cures = first == DirectorReason::CureArrears || first == DirectorReason::SellToCureArrears || first == DirectorReason::InjectToCureArrears ||
					first == DirectorReason::FileForRestructuring || first == DirectorReason::DividendCutProfits || first == DirectorReason::DividendCutCashTight ||
					first == DirectorReason::SellForCash || first == DirectorReason::BorrowToMeetDue || first == DirectorReason::RepayDue || first == DirectorReason::RepayCovenant ||
					decision.actions.front().kind == DirectorActionKind::DeclineLoan || decision.actions.front().kind == DirectorActionKind::AcceptLoan ||
					decision.actions.front().kind == DirectorActionKind::TenderShares;
			CHECK(cures);
		}
	}
}
