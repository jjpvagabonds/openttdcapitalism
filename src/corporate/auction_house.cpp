/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file auction_house.cpp The auction house: every open auction and its sealed bids. */

#include "../stdafx.h"
#include "auction_house.h"

#include "../safeguards.h"

/** Drop every auction. */
void AuctionHouse::Clear()
{
	this->auctions.clear();
	this->results.clear();
	this->next_id = DEBT_FIRST_ID;
}

/**
 * Keep a closed auction in the record of recent auctions, with its bids, which are no longer sealed:
 * the newest #AUCTION_RESULTS_KEPT, oldest first.
 * @param auction The auction, taken out of the house.
 * @param winner The buyer; invalid for the public.
 * @param price What the buyer paid.
 * @param cancelled Whether it ended without a sale.
 * @param today The day it closed.
 */
void AuctionHouse::RecordResult(const Auction &auction, CompanyID winner, Money price, bool cancelled, TimerGameEconomy::Date today)
{
	AuctionResult result;
	result.id = auction.id;
	result.reason = auction.reason;
	result.asset = auction.asset;
	result.seller = auction.seller;
	result.reserve = auction.reserve;
	result.closed = today;
	result.winner = winner;
	result.price = cancelled ? Money{0} : price;
	result.cancelled = cancelled;
	result.bids = auction.bids;
	this->results.push_back(std::move(result));
	if (this->results.size() > AUCTION_RESULTS_KEPT) this->results.erase(this->results.begin(), this->results.end() - AUCTION_RESULTS_KEPT);
}

/**
 * Find an open auction.
 * @param id The auction.
 * @return The auction, or nullptr.
 */
const Auction *AuctionHouse::Find(uint32_t id) const
{
	for (const Auction &auction : this->auctions) {
		if (auction.id == id) return &auction;
	}
	return nullptr;
}

/**
 * Find an open auction for changing it.
 * @param id The auction.
 * @return The auction, or nullptr.
 */
Auction *AuctionHouse::FindMutable(uint32_t id)
{
	for (Auction &auction : this->auctions) {
		if (auction.id == id) return &auction;
	}
	return nullptr;
}

/**
 * Open an auction; the caller has checked the asset.
 * @param reason Why it is sold.
 * @param asset What is sold.
 * @param seller Whose asset it is.
 * @param lien The lien whose seizure it sells, or zero.
 * @param claims The claims the proceeds pay, in order.
 * @param reserve The lowest valid bid, and the public's price.
 * @param today Today.
 * @param closes The day it closes; after today.
 * @return The auction's number.
 */
uint32_t AuctionHouse::Open(AuctionReason reason, const AssetRef &asset, CompanyID seller, uint32_t lien, const std::vector<AuctionClaim> &claims, Money reserve, TimerGameEconomy::Date today, TimerGameEconomy::Date closes)
{
	Auction auction;
	auction.id = this->next_id++;
	auction.reason = reason;
	auction.asset = asset;
	auction.seller = seller;
	auction.lien = lien;
	auction.claims = claims;
	auction.reserve = reserve;
	auction.opened = today;
	auction.closes = closes;
	this->auctions.push_back(auction);
	return auction.id;
}

/**
 * Check whether a company is barred from an auction by the protocol: the seller (bidding for its own
 * seized asset would let a defaulter buy it back below its debt) and every company the proceeds pay
 * (a creditor bidding pays itself: its bid would cost it nothing up to the debt). The asset class may
 * bar more companies (a company never holds its own shares): the debt market asks it.
 * @param auction The auction.
 * @param company The company.
 * @return True when it may not bid.
 */
bool AuctionHouse::IsExcluded(const Auction &auction, CompanyID company)
{
	if (company == auction.seller) return true;
	return std::ranges::any_of(auction.claims, [company](const AuctionClaim &claim) { return claim.creditor.kind == CreditorKind::Company && claim.creditor.company == company; });
}

/**
 * Check a bid against the protocol: the auction is open, the bidder is not barred, the bid reaches the
 * reserve. An auction takes bids until it is closed, by the monthly work of its closing day.
 * @param id The auction.
 * @param bidder The bidding company.
 * @param amount The bid.
 * @param today Today.
 * @return DebtRefusal::None, or why the bid is refused.
 */
DebtRefusal AuctionHouse::CheckBid(uint32_t id, CompanyID bidder, Money amount, TimerGameEconomy::Date today) const
{
	const Auction *auction = this->Find(id);
	if (auction == nullptr) return DebtRefusal::UnknownAuction;
	if (today > auction->closes) return DebtRefusal::AuctionClosed;
	if (IsExcluded(*auction, bidder)) return DebtRefusal::ExcludedBidder;
	if (amount <= 0) return DebtRefusal::InvalidAmount;
	if (amount < auction->reserve) return DebtRefusal::BelowReserve;
	return DebtRefusal::None;
}

/**
 * Place a bid, or change the company's bid: a changed bid counts as placed now.
 * @param id The auction; the bid must have been checked.
 * @param bidder The bidding company.
 * @param amount The bid.
 * @param today Today.
 */
void AuctionHouse::PlaceBid(uint32_t id, CompanyID bidder, Money amount, TimerGameEconomy::Date today)
{
	Auction *auction = this->FindMutable(id);
	assert(auction != nullptr);
	std::erase_if(auction->bids, [bidder](const AuctionBid &bid) { return bid.bidder == bidder; });
	auction->bids.push_back({bidder, amount, today});
}

/**
 * Check whether a company may withdraw its bid.
 * @param id The auction.
 * @param bidder The company.
 * @param today Today.
 * @return DebtRefusal::None, or why not.
 */
DebtRefusal AuctionHouse::CheckWithdraw(uint32_t id, CompanyID bidder, TimerGameEconomy::Date today) const
{
	const Auction *auction = this->Find(id);
	if (auction == nullptr) return DebtRefusal::UnknownAuction;
	if (today > auction->closes) return DebtRefusal::AuctionClosed;
	if (this->FindBid(id, bidder) == nullptr) return DebtRefusal::NoBid;
	return DebtRefusal::None;
}

/**
 * Withdraw a company's bid.
 * @param id The auction.
 * @param bidder The company.
 */
void AuctionHouse::WithdrawBid(uint32_t id, CompanyID bidder)
{
	Auction *auction = this->FindMutable(id);
	if (auction != nullptr) std::erase_if(auction->bids, [bidder](const AuctionBid &bid) { return bid.bidder == bidder; });
}

/**
 * Find a company's bid.
 * @param id The auction.
 * @param bidder The company.
 * @return The bid, or nullptr.
 */
const AuctionBid *AuctionHouse::FindBid(uint32_t id, CompanyID bidder) const
{
	const Auction *auction = this->Find(id);
	if (auction == nullptr) return nullptr;
	for (const AuctionBid &bid : auction->bids) {
		if (bid.bidder == bidder) return &bid;
	}
	return nullptr;
}

/**
 * Get the auctions that close now.
 * @param today Today.
 * @return Their numbers, ascending.
 */
std::vector<uint32_t> AuctionHouse::GetDue(TimerGameEconomy::Date today) const
{
	std::vector<uint32_t> due;
	for (const Auction &auction : this->auctions) {
		if (today >= auction.closes) due.push_back(auction.id);
	}
	return due;
}

/**
 * Close an auction and take it out of the house.
 * @param id The auction; it must be open.
 * @return The auction.
 */
Auction AuctionHouse::Take(uint32_t id)
{
	auto it = std::ranges::find_if(this->auctions, [id](const Auction &auction) { return auction.id == id; });
	assert(it != this->auctions.end());
	Auction auction = *it;
	this->auctions.erase(it);
	return auction;
}

/**
 * A company merges into another: the acquirer becomes the seller and the creditor where the absorbed
 * company was. The absorbed company's bids end; so do the acquirer's where it is now barred.
 * @param from The absorbed company.
 * @param to The acquirer.
 */
void AuctionHouse::ReplaceCompany(CompanyID from, CompanyID to)
{
	for (Auction &auction : this->auctions) {
		if (auction.seller == from) auction.seller = to;
		for (AuctionClaim &claim : auction.claims) {
			if (claim.creditor.kind == CreditorKind::Company && claim.creditor.company == from) claim.creditor.company = to;
			if (claim.debt.debtor == from) claim.debt.debtor = to;
		}
		std::erase_if(auction.bids, [&](const AuctionBid &bid) { return bid.bidder == from || IsExcluded(auction, bid.bidder); });
	}
	/* The record follows the company into the acquirer, as its other dealings do. */
	for (AuctionResult &result : this->results) {
		if (result.seller == from) result.seller = to;
		if (result.winner == from) result.winner = to;
		for (AuctionBid &bid : result.bids) {
			if (bid.bidder == from) bid.bidder = to;
		}
	}
}

/**
 * A company ceases to exist: its bids end.
 * @param company The company.
 */
void AuctionHouse::DropBidder(CompanyID company)
{
	for (Auction &auction : this->auctions) {
		std::erase_if(auction.bids, [company](const AuctionBid &bid) { return bid.bidder == company; });
	}
	/* The record keeps what happened, but no longer names a company that is gone: its number may be reused. */
	for (AuctionResult &result : this->results) {
		if (result.seller == company) result.seller = CompanyID::Invalid();
		if (result.winner == company) result.winner = CompanyID::Invalid();
		std::erase_if(result.bids, [company](const AuctionBid &bid) { return bid.bidder == company; });
	}
}

/**
 * Check every invariant of the house: numbers ascending, an asset for sale, at most one bid per company
 * and none by a barred company, every bid at least the reserve.
 * @return A description of the first broken invariant, or std::nullopt.
 */
std::optional<std::string> AuctionHouse::FindInconsistency() const
{
	if (this->results.size() > AUCTION_RESULTS_KEPT) return fmt::format("{} results kept", this->results.size());
	uint32_t previous = 0;
	for (const Auction &auction : this->auctions) {
		if (auction.id <= previous || auction.id >= this->next_id) return fmt::format("auction {}: number out of order", auction.id);
		previous = auction.id;
		if (!auction.asset.IsValid() || auction.asset.quantity <= 0 || auction.seller >= MAX_COMPANIES) return fmt::format("auction {}: nothing for sale", auction.id);
		if (auction.closes <= auction.opened) return fmt::format("auction {}: closes before it opened", auction.id);
		if (auction.bids.size() > AUCTION_MAX_BIDS) return fmt::format("auction {}: {} bids", auction.id, auction.bids.size());
		for (size_t i = 0; i < auction.bids.size(); i++) {
			const AuctionBid &bid = auction.bids[i];
			if (IsExcluded(auction, bid.bidder) || bid.amount < auction.reserve) return fmt::format("auction {}: invalid bid of company {}", auction.id, bid.bidder);
			for (size_t j = 0; j < i; j++) {
				if (auction.bids[j].bidder == bid.bidder) return fmt::format("auction {}: two bids of company {}", auction.id, bid.bidder);
			}
		}
	}
	return std::nullopt;
}
