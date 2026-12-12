/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_tender_calc.cpp Tests of the pure formulas of tender offers: the public's acceptance
 * (bounded, deterministic for a given random number, never fewer shares for a better price — checked over
 * random targets and prices), its estimate, the outcome of a close and its chance (monotone in the price),
 * the market's reaction (between the undisturbed price and the offer, rising with the chance), the pro-rata
 * allocation (exact, never more than tendered), the price rules, the costs and the financing kept.
 */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../corporate/finance_director_calc.h"
#include "../corporate/stock_calc.h"
#include "../corporate/tender_calc.h"
#include "../core/random_func.hpp"

#include "../safeguards.h"

/**
 * Make a price from pounds.
 * @param pounds The pounds.
 * @return The price.
 */
static SharePrice Pounds(int64_t pounds)
{
	return SharePrice{pounds * SHARE_PRICE_SCALE};
}

/**
 * Make the inputs of a target worth ten pounds a share, without loyalty.
 * @param offer The offer's price.
 * @return The inputs.
 */
static TenderAcceptanceInputs TenPoundTarget(SharePrice offer)
{
	TenderAcceptanceInputs inputs;
	inputs.offer_price = offer;
	inputs.market_price = Pounds(10);
	inputs.fair_value = Pounds(10);
	return inputs;
}

TEST_CASE("Tender calc - the public's acceptance at its reservation price and with a premium", "[corporate]")
{
	/* At exactly the reservation price the base tenders; every percent of premium adds two and a half. */
	CHECK(GetPublicAcceptance(TenPoundTarget(Pounds(10))) == TENDER_ACCEPTANCE_BASE);
	CHECK(GetPublicAcceptance(TenPoundTarget(SharePrice{11 * SHARE_PRICE_SCALE})) == BasisPoints{TENDER_ACCEPTANCE_BASE.base() + 2'500});
	CHECK(GetPublicAcceptance(TenPoundTarget(SharePrice{12 * SHARE_PRICE_SCALE})) == BasisPoints{TENDER_ACCEPTANCE_BASE.base() + 5'000});
	/* Far above it, everybody but the most loyal; far below, nobody. */
	CHECK(GetPublicAcceptance(TenPoundTarget(Pounds(20))) == TENDER_ACCEPTANCE_MAX);
	CHECK(GetPublicAcceptance(TenPoundTarget(Pounds(5))) == BASIS_POINTS_NONE);

	/* The public weighs the offer against the higher of market price and fair value. */
	TenderAcceptanceInputs cool = TenPoundTarget(SharePrice{11 * SHARE_PRICE_SCALE});
	cool.market_price = Pounds(8);
	CHECK(GetPublicAcceptance(cool) == GetPublicAcceptance(TenPoundTarget(SharePrice{11 * SHARE_PRICE_SCALE})));
	TenderAcceptanceInputs warm = TenPoundTarget(SharePrice{11 * SHARE_PRICE_SCALE});
	warm.market_price = SharePrice{11 * SHARE_PRICE_SCALE};
	CHECK(GetPublicAcceptance(warm) == TENDER_ACCEPTANCE_BASE);

	/* Holders of a reliable payer hold out; holders of a shaky company sell cheaper. */
	TenderAcceptanceInputs loyal = TenPoundTarget(SharePrice{11 * SHARE_PRICE_SCALE});
	loyal.dividend_bonus = BasisPoints{800};
	CHECK(GetPublicAcceptance(loyal) < GetPublicAcceptance(TenPoundTarget(SharePrice{11 * SHARE_PRICE_SCALE})));
	TenderAcceptanceInputs shaky = TenPoundTarget(SharePrice{11 * SHARE_PRICE_SCALE});
	shaky.credit_adjustment = BasisPoints{-3'500};
	CHECK(GetPublicAcceptance(shaky) > GetPublicAcceptance(TenPoundTarget(SharePrice{11 * SHARE_PRICE_SCALE})));
	CHECK(GetPublicLoyalty(BasisPoints{800}, BasisPoints{-3'500}) == BasisPoints{800 - 1'750});
	CHECK(GetPublicLoyalty(BasisPoints{5'000}, BasisPoints{0}) == TENDER_LOYALTY_MAX);

	/* The estimate's range is the noise's, within the bounds. */
	const TenderAcceptanceEstimate estimate = EstimatePublicAcceptance(TenPoundTarget(SharePrice{11 * SHARE_PRICE_SCALE}));
	CHECK(estimate.premium == BasisPoints{1'000});
	CHECK(estimate.low == BasisPoints{estimate.expected.base() - TENDER_ACCEPTANCE_NOISE.base()});
	CHECK(estimate.high == BasisPoints{estimate.expected.base() + TENDER_ACCEPTANCE_NOISE.base()});
	const TenderAcceptanceEstimate low = EstimatePublicAcceptance(TenPoundTarget(Pounds(10)));
	CHECK(low.low >= 0);
	const TenderAcceptanceEstimate high = EstimatePublicAcceptance(TenPoundTarget(Pounds(30)));
	CHECK(high.high == TENDER_ACCEPTANCE_MAX);
}

TEST_CASE("Tender calc - a better price never attracts fewer shares", "[corporate]")
{
	Randomizer random;
	random.SetSeed(4242);
	for (int trial = 0; trial < 2'000; trial++) {
		TenderAcceptanceInputs inputs;
		inputs.market_price = SharePrice{1 + static_cast<int64_t>(random.Next(1'000'000'000))};
		inputs.fair_value = SharePrice{1 + static_cast<int64_t>(random.Next(1'000'000'000))};
		inputs.dividend_bonus = BasisPoints{static_cast<int32_t>(random.Next(801))};
		inputs.credit_adjustment = BasisPoints{static_cast<int32_t>(random.Next(4'001)) - 3'500};
		const uint32_t draw = random.Next();
		SharePrice previous_price{0};
		BasisPoints previous{-1};
		BasisPoints previous_drawn{-1};
		for (int step = 0; step < 40; step++) {
			const SharePrice price = previous_price + SharePrice{1 + static_cast<int64_t>(random.Next(100'000'000))};
			inputs.offer_price = price;
			const BasisPoints expected = GetPublicAcceptance(inputs);
			const BasisPoints drawn = ApplyAcceptanceNoise(expected, DrawAcceptanceNoise(draw));
			/* Bounded, monotone in the price, also for a given random number. */
			REQUIRE(expected >= 0);
			REQUIRE(expected <= TENDER_ACCEPTANCE_MAX);
			REQUIRE(drawn >= 0);
			REQUIRE(drawn <= TENDER_ACCEPTANCE_MAX);
			REQUIRE(expected >= previous);
			REQUIRE(drawn >= previous_drawn);
			/* Deterministic: the same inputs and the same number give the same answer. */
			REQUIRE(ApplyAcceptanceNoise(GetPublicAcceptance(inputs), DrawAcceptanceNoise(draw)) == drawn);
			previous = expected;
			previous_drawn = drawn;
			previous_price = price;
		}
	}
}

TEST_CASE("Tender calc - the noise is uniform within its bounds", "[corporate]")
{
	CHECK(DrawAcceptanceNoise(0) == BasisPoints{-TENDER_ACCEPTANCE_NOISE.base()});
	CHECK(DrawAcceptanceNoise(UINT32_MAX) == TENDER_ACCEPTANCE_NOISE);
	Randomizer random;
	random.SetSeed(7);
	int64_t sum = 0;
	constexpr int DRAWS = 100'000;
	for (int i = 0; i < DRAWS; i++) {
		const BasisPoints noise = DrawAcceptanceNoise(random.Next());
		REQUIRE(noise.base() >= -TENDER_ACCEPTANCE_NOISE.base());
		REQUIRE(noise.base() <= TENDER_ACCEPTANCE_NOISE.base());
		sum += noise.base();
	}
	/* Centred: the mean is within a few basis points of zero. */
	CHECK(std::abs(sum / DRAWS) <= 10);
}

TEST_CASE("Tender calc - pro-rata allocation", "[corporate]")
{
	/* Not over-subscribed: everything tendered is bought. */
	const std::vector<ShareCount> all{ShareCount{100}, ShareCount{0}, ShareCount{50}};
	CHECK(AllocateProRata(ShareCount{200}, all) == all);
	/* Over-subscribed: in proportion, the rounding's shares one each in order, exactly what is sought. */
	const std::vector<ShareCount> some = AllocateProRata(ShareCount{100}, std::vector<ShareCount>{ShareCount{100}, ShareCount{50}, ShareCount{50}});
	CHECK(some == std::vector<ShareCount>{ShareCount{50}, ShareCount{25}, ShareCount{25}});
	const std::vector<ShareCount> odd = AllocateProRata(ShareCount{10}, std::vector<ShareCount>{ShareCount{7}, ShareCount{7}, ShareCount{7}});
	CHECK(odd == std::vector<ShareCount>{ShareCount{4}, ShareCount{3}, ShareCount{3}});

	Randomizer random;
	random.SetSeed(99);
	for (int trial = 0; trial < 5'000; trial++) {
		std::vector<ShareCount> tendered;
		ShareCount total{0};
		const uint32_t count = 1 + random.Next(16);
		for (uint32_t i = 0; i < count; i++) {
			tendered.push_back(ShareCount{random.Next(3) == 0 ? 0 : static_cast<int64_t>(random.Next(1'000'000))});
			total += tendered.back();
		}
		const ShareCount sought{1 + static_cast<int64_t>(random.Next(2'000'000))};
		const std::vector<ShareCount> bought = AllocateProRata(sought, tendered);
		REQUIRE(bought.size() == tendered.size());
		ShareCount sum{0};
		for (size_t i = 0; i < bought.size(); i++) {
			REQUIRE(bought[i] >= 0);
			REQUIRE(bought[i] <= tendered[i]);
			sum += bought[i];
		}
		REQUIRE(sum == std::min(sought, total));
	}
}

TEST_CASE("Tender calc - conditions, outcome, chance and the market's reaction", "[corporate]")
{
	/* "More than": 50 % is control, as a merger needs it. */
	CHECK_FALSE(MeetsTenderCondition(ShareCount{5'000}, ShareCount{10'000}, BasisPoints{5'000}));
	CHECK(MeetsTenderCondition(ShareCount{5'001}, ShareCount{10'000}, BasisPoints{5'000}));
	CHECK(MeetsTenderCondition(ShareCount{1}, ShareCount{10'000}, BASIS_POINTS_NONE));
	CHECK_FALSE(MeetsTenderCondition(ShareCount{0}, ShareCount{10'000}, BASIS_POINTS_NONE));
	CHECK(IsTenderConditionReachable(ShareCount{3'000}, ShareCount{2'001}, ShareCount{10'000}, BasisPoints{5'000}));
	CHECK_FALSE(IsTenderConditionReachable(ShareCount{3'000}, ShareCount{2'000}, ShareCount{10'000}, BasisPoints{5'000}));

	/* A raider with 30 % seeking the 40 % float for control: it needs 2,001 shares of 4,000 tendered. */
	TenderOutcomeInputs inputs;
	inputs.public_float = ShareCount{4'000};
	inputs.held = ShareCount{3'000};
	inputs.total_shares = ShareCount{10'000};
	inputs.sought = ShareCount{4'000};
	inputs.condition = BasisPoints{5'000};
	inputs.expected = BasisPoints{5'000};
	const TenderOutcome even = GetTenderOutcome(inputs, BASIS_POINTS_NONE);
	CHECK(even.public_tendered == ShareCount{2'000});
	CHECK(even.bought == ShareCount{2'000});
	CHECK_FALSE(even.succeeds);
	CHECK(GetTenderOutcome(inputs, BasisPoints{3}).succeeds);
	/* Success from a deviation of +3 bp on: 998 of the 2001 possible draws. */
	CHECK(GetTenderSuccessChance(inputs) == ToBasisPoints(TENDER_ACCEPTANCE_NOISE.base() - 3 + 1, 2 * TENDER_ACCEPTANCE_NOISE.base() + 1, Rounding::Down));
	/* Companies' tenders count; enough of them make it certain. */
	inputs.companies_tendered = ShareCount{2'100};
	CHECK(GetTenderSuccessChance(inputs) == BASIS_POINTS_FULL);
	inputs.companies_tendered = ShareCount{0};
	inputs.expected = BASIS_POINTS_NONE;
	CHECK(GetTenderSuccessChance(inputs) == BASIS_POINTS_NONE);

	/* The chance never falls with the expected acceptance (a better price). */
	BasisPoints previous{0};
	for (int32_t expected = 0; expected <= TENDER_ACCEPTANCE_MAX.base(); expected += 37) {
		inputs.expected = BasisPoints{expected};
		const BasisPoints chance = GetTenderSuccessChance(inputs);
		REQUIRE(chance >= previous);
		previous = chance;
	}

	/* Over-subscription: a third of the float sought, all of it expected. */
	inputs.condition = BASIS_POINTS_NONE;
	inputs.sought = ShareCount{1'000};
	inputs.expected = TENDER_ACCEPTANCE_MAX;
	CHECK(GetTenderFillRatio(inputs) == ToBasisPoints(1'000, 3'800, Rounding::Down));

	/* The market moves part of the way, never past the offer, never below the undisturbed price. */
	CHECK(GetBidSupportWeight(BASIS_POINTS_FULL, BASIS_POINTS_FULL) == TENDER_PRICE_CONFIDENCE);
	CHECK(GetBidSupportWeight(BasisPoints{5'000}, BASIS_POINTS_FULL) == BasisPoints{TENDER_PRICE_CONFIDENCE.base() / 2});
	CHECK(GetBidSupportWeight(BASIS_POINTS_NONE, BASIS_POINTS_FULL) == BASIS_POINTS_NONE);
	CHECK(GetBidSupportedPrice(Pounds(10), Pounds(12), BasisPoints{5'000}) == Pounds(11));
	CHECK(GetBidSupportedPrice(Pounds(10), Pounds(12), BASIS_POINTS_NONE) == Pounds(10));
	CHECK(GetBidSupportedPrice(Pounds(10), Pounds(9), BASIS_POINTS_FULL) == Pounds(10));
	CHECK(GetBidSupportedPrice(Pounds(10), Pounds(12), BASIS_POINTS_FULL) == Pounds(12));
	SharePrice last = Pounds(10);
	for (int32_t weight = 0; weight <= BASIS_POINTS_PER_UNIT; weight += 250) {
		const SharePrice price = GetBidSupportedPrice(Pounds(10), Pounds(13), BasisPoints{weight});
		REQUIRE(price >= last);
		REQUIRE(price <= Pounds(13));
		last = price;
	}
}

TEST_CASE("Tender calc - price rules, costs and the financing kept", "[corporate]")
{
	CHECK(GetTenderMinimumPrice(Pounds(10), SharePrice{0}) == Pounds(11));
	/* A rival must beat the best offer by the step. */
	CHECK(GetTenderMinimumPrice(Pounds(10), Pounds(12)) == ScaleSharePrice(Pounds(12), BasisPoints{BASIS_POINTS_PER_UNIT + TENDER_MIN_STEP.base()}, Rounding::Up));
	CHECK(GetTenderMinimumPrice(Pounds(10), SharePrice{10 * SHARE_PRICE_SCALE + 1}) == Pounds(11));

	CHECK(GetTenderConsideration(SharePrice{SHARE_PRICE_SCALE + 1}, ShareCount{3}) == 4);
	CHECK(GetTenderAdviserFee(Money{1'000'000}) == 10'000);
	CHECK(GetTenderAdviserFee(Money{-5}) == 0);
	CHECK(GetTenderFailureCost(Money{1'000'000}) == 10'000);
	CHECK(GetTenderMinimumSought(ShareCount{10'000}, ShareCount{4'000}) == ShareCount{500});
	CHECK(GetTenderMinimumSought(ShareCount{10'000}, ShareCount{200}) == ShareCount{200});

	/* The bank keeps lending in proportion to the shares bought, rounded up, never more than it lent. */
	CHECK(GetAcquisitionDebtKept(Money{1'000}, ShareCount{1}, ShareCount{3}) == 334);
	CHECK(GetAcquisitionDebtKept(Money{1'000}, ShareCount{3}, ShareCount{3}) == 1'000);
	CHECK(GetAcquisitionDebtKept(Money{1'000}, ShareCount{0}, ShareCount{3}) == 0);
	CHECK(GetAcquisitionDebtKept(Money{0}, ShareCount{2}, ShareCount{3}) == 0);
}

TEST_CASE("Tender calc - the directors tender when the offer pays well and they are no contender", "[corporate]")
{
	DirectorTenderView view;
	view.offer_price = Pounds(12);
	view.market_price = Pounds(10);
	view.fair_value = Pounds(10);
	view.stake = BasisPoints{800};
	view.free = ShareCount{800};
	CHECK(DecideDirectorTender(view) == ShareCount{800});
	/* Only what is free; nothing more once tendered. */
	view.tendered = ShareCount{800};
	CHECK(DecideDirectorTender(view) == ShareCount{0});
	view.tendered = ShareCount{0};
	/* Not when the offer pays too little over what the shares are worth. */
	view.fair_value = SharePrice{12 * SHARE_PRICE_SCALE};
	CHECK(DecideDirectorTender(view) == ShareCount{0});
	view.fair_value = Pounds(10);
	/* Not a contender: a quarter of the shares, or a raid on the target. */
	view.stake = BasisPoints{2'500};
	CHECK(DecideDirectorTender(view) == ShareCount{0});
	view.stake = BasisPoints{800};
	view.raid_target = true;
	CHECK(DecideDirectorTender(view) == ShareCount{0});
}

TEST_CASE("Tender calc - the price at which the public tenders all it ever tenders", "[corporate]")
{
	/* Ten pounds without loyalty: 30 % over the reservation price reaches the ceiling (20 % + 2.5 % per 1 %). */
	CHECK(GetTenderFullAcceptancePrice(Pounds(10)) == Pounds(13));
	CHECK(GetPublicAcceptance(TenPoundTarget(Pounds(13))) == TENDER_ACCEPTANCE_MAX);
	CHECK(GetPublicAcceptance(TenPoundTarget(Pounds(13) - SharePrice{1})) < TENDER_ACCEPTANCE_MAX);

	/* The lowest such price, for any reservation price: at it the ceiling, a unit below short of it. */
	Randomizer random;
	random.SetSeed(1208);
	for (int trial = 0; trial < 2'000; trial++) {
		const SharePrice reservation{STOCK_MIN_PRICE.base() + static_cast<int64_t>(random.Next(1'000'000'000))};
		TenderAcceptanceInputs inputs;
		inputs.market_price = reservation;
		inputs.fair_value = reservation;
		const SharePrice full = GetTenderFullAcceptancePrice(reservation);
		REQUIRE(EstimatePublicAcceptance(inputs).reservation_price == reservation);
		inputs.offer_price = full;
		REQUIRE(GetPublicAcceptance(inputs) == TENDER_ACCEPTANCE_MAX);
		inputs.offer_price = full - SharePrice{1};
		REQUIRE(GetPublicAcceptance(inputs) < TENDER_ACCEPTANCE_MAX);
	}
}

TEST_CASE("Tender calc - the shares a condition needs", "[corporate]")
{
	/* More than half of 10,000 shares: 5,001; a holder of 2,500 needs 2,501 more. */
	CHECK(GetTenderSharesForCondition(ShareCount{2'500}, ShareCount{10'000}, BasisPoints{5'000}) == ShareCount{2'501});
	CHECK(GetTenderSharesForCondition(ShareCount{5'001}, ShareCount{10'000}, BasisPoints{5'000}) == ShareCount{0});
	CHECK(GetTenderSharesForCondition(ShareCount{0}, ShareCount{10'000}, BasisPoints{0}) == ShareCount{1});
	CHECK(GetTenderSharesForCondition(ShareCount{0}, ShareCount{0}, BasisPoints{5'000}) == ShareCount{0});

	/* The fewest: with them the condition is met, with one fewer it is not. */
	Randomizer random;
	random.SetSeed(812);
	for (int trial = 0; trial < 5'000; trial++) {
		const ShareCount total{1 + static_cast<int64_t>(random.Next(1'000'000))};
		const ShareCount held{static_cast<int64_t>(random.Next(static_cast<uint32_t>(total.base()) + 1))};
		const BasisPoints condition{static_cast<int32_t>(random.Next(BASIS_POINTS_FULL.base()))};
		const ShareCount needed = GetTenderSharesForCondition(held, total, condition);
		REQUIRE(needed >= 0);
		if (needed > 0) {
			REQUIRE(MeetsTenderCondition(held + needed, total, condition));
			REQUIRE_FALSE(MeetsTenderCondition(held + needed - ShareCount{1}, total, condition));
		} else {
			REQUIRE(MeetsTenderCondition(held, total, condition));
		}
	}
}
