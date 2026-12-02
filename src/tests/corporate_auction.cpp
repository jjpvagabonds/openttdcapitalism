/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_auction.cpp Tests of the auction facility on its own: the reserve, the ranking of
 * sealed bids, the fee and the split of the proceeds (conserved exactly), and the protocol (who may
 * bid, one bid per company, closing, a company merging away).
 */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../corporate/auction_house.h"

#include "../safeguards.h"

TEST_CASE("Auctions - reserve, fee and the split of the proceeds", "[corporate]")
{
	CHECK(GetAuctionReserve(100'000) == 80'000);
	CHECK(GetAuctionReserve(1) == 1);
	CHECK(GetAuctionReserve(0) == 0);
	CHECK(GetAuctionReserve(-5) == 0);

	const AuctionOutcome outcome = GetAuctionOutcome(CompanyID{3}, 100'001);
	CHECK(outcome.winner == CompanyID{3});
	CHECK(outcome.fee == 2'001); // 2 % rounded up
	CHECK(outcome.fee + outcome.net == outcome.price);
	CHECK(GetAuctionOutcome(CompanyID::Invalid(), 0).net == 0);

	/* Claims are paid in order, each up to what is owed; the seller keeps the rest. */
	const std::array<Money, 2> owed{60'000, 50'000};
	const std::vector<Money> paid = DistributeAuctionProceeds(100'000, owed);
	CHECK(paid == std::vector<Money>{60'000, 40'000});
	const std::vector<Money> surplus = DistributeAuctionProceeds(200'000, owed);
	CHECK(surplus == std::vector<Money>{60'000, 50'000});
	const std::vector<Money> nothing = DistributeAuctionProceeds(0, owed);
	CHECK(nothing == std::vector<Money>{0, 0});
	/* Exact conservation for any proceeds. */
	for (int64_t proceeds = 0; proceeds < 250'000; proceeds += 7'919) {
		const Money net{proceeds};
		const std::vector<Money> shares = DistributeAuctionProceeds(net, owed);
		Money sum = 0;
		for (Money share : shares) sum += share;
		CHECK(sum <= net);
		CHECK(net - sum == std::max<Money>(net - 110'000, 0));
	}
}

TEST_CASE("Auctions - sealed bids rank by amount, then by time, then by company", "[corporate]")
{
	const std::array<AuctionBid, 4> bids{{
		{CompanyID{4}, 90'000, TimerGameEconomy::Date{12}},
		{CompanyID{2}, 95'000, TimerGameEconomy::Date{15}},
		{CompanyID{1}, 95'000, TimerGameEconomy::Date{11}},
		{CompanyID{3}, 95'000, TimerGameEconomy::Date{11}},
	}};
	const std::vector<AuctionBid> ranked = RankAuctionBids(bids);
	REQUIRE(ranked.size() == 4);
	CHECK(ranked[0].bidder == CompanyID{1});
	CHECK(ranked[1].bidder == CompanyID{3});
	CHECK(ranked[2].bidder == CompanyID{2});
	CHECK(ranked[3].bidder == CompanyID{4});
}

TEST_CASE("Auctions - the protocol: who may bid, one bid each, closing", "[corporate]")
{
	AuctionHouse house;
	const AssetRef lot{AssetKind::Shares, CompanyID{5}, 1'000};
	const AuctionClaim claim{{DebtKind::CompanyLoan, CompanyID{0}, Lender::End, 7}, {CreditorKind::Company, Lender::End, CompanyID{1}}};
	const TimerGameEconomy::Date opened{100};
	const TimerGameEconomy::Date closes{131};
	const uint32_t id = house.Open(AuctionReason::Seizure, lot, CompanyID{0}, 3, {claim}, 40'000, opened, closes);
	CHECK(id == DEBT_FIRST_ID);

	/* The seller (a defaulter buying back cheaply) and the creditor (bidding against itself) may not bid. */
	CHECK(house.CheckBid(id, CompanyID{0}, 50'000, opened) == DebtRefusal::ExcludedBidder);
	CHECK(house.CheckBid(id, CompanyID{1}, 50'000, opened) == DebtRefusal::ExcludedBidder);
	CHECK(house.CheckBid(id, CompanyID{2}, 39'999, opened) == DebtRefusal::BelowReserve);
	CHECK(house.CheckBid(id, CompanyID{2}, 0, opened) == DebtRefusal::InvalidAmount);
	CHECK(house.CheckBid(id, CompanyID{2}, 40'000, closes) == DebtRefusal::None); // until the closing day's work closes it
	CHECK(house.CheckBid(id, CompanyID{2}, 40'000, closes + 1) == DebtRefusal::AuctionClosed);
	CHECK(house.CheckBid(99, CompanyID{2}, 40'000, opened) == DebtRefusal::UnknownAuction);
	CHECK(house.CheckBid(id, CompanyID{2}, 40'000, opened) == DebtRefusal::None);

	/* One bid per company; a changed bid replaces it and counts as placed anew. */
	house.PlaceBid(id, CompanyID{2}, 45'000, opened);
	house.PlaceBid(id, CompanyID{3}, 47'000, opened);
	house.PlaceBid(id, CompanyID{2}, 48'000, TimerGameEconomy::Date{110});
	REQUIRE(house.Find(id)->bids.size() == 2);
	CHECK(house.FindBid(id, CompanyID{2})->amount == 48'000);
	CHECK(house.FindBid(id, CompanyID{2})->placed == TimerGameEconomy::Date{110});
	CHECK(house.CheckWithdraw(id, CompanyID{4}, opened) == DebtRefusal::NoBid);
	CHECK(house.CheckWithdraw(id, CompanyID{3}, opened) == DebtRefusal::None);
	house.WithdrawBid(id, CompanyID{3});
	CHECK(house.Find(id)->bids.size() == 1);
	CHECK_FALSE(house.FindInconsistency().has_value());

	/* The seller merges into a bidder: the bidder is the seller now and its bid ends. */
	house.PlaceBid(id, CompanyID{3}, 41'000, opened);
	house.ReplaceCompany(CompanyID{0}, CompanyID{3});
	CHECK(house.Find(id)->seller == CompanyID{3});
	CHECK(house.FindBid(id, CompanyID{3}) == nullptr);
	CHECK(house.FindBid(id, CompanyID{2}) != nullptr);
	house.DropBidder(CompanyID{2});
	CHECK(house.Find(id)->bids.empty());

	/* Due auctions close on their day. */
	CHECK(house.GetDue(TimerGameEconomy::Date{130}).empty());
	CHECK(house.GetDue(closes) == std::vector<uint32_t>{id});
	const Auction closed = house.Take(id);
	CHECK(closed.asset == lot);
	CHECK(house.auctions.empty());
	CHECK(house.Open(AuctionReason::Seizure, lot, CompanyID{0}, 0, {}, 1, opened, closes) == id + 1);
}
