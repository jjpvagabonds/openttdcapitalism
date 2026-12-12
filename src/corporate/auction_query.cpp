/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file auction_query.cpp Queries of auctions for the bidder (debt_func.h): what a bid would do if it won
 * (the stake and its thresholds, the cash it takes), and the results of the auctions a company took part in.
 */

#include "../stdafx.h"
#include "debt_base.h"
#include "stock_calc.h"

#include "../company_base.h"

#include "../safeguards.h"

/**
 * Preview a bid in an auction: whether it is allowed now (#CMD_COLLATERAL's own check), the reserve and
 * the lot's value, the cash a winner pays at the close, and for shares the stake and its threshold before
 * and after winning. The bid of a winner is paid in full from cash when the auction closes.
 * @param company The bidder.
 * @param auction The auction.
 * @param amount The bid.
 * @return The preview.
 */
AuctionBidPreview PreviewAuctionBid(CompanyID company, uint32_t auction, Money amount)
{
	AuctionBidPreview preview;
	preview.refusal = QuoteCollateralAction(company, CollateralAction::Bid, auction, Lender::End, {}, amount, StockQueryBasis::LastValuation);
	const Auction *lot = _debt_market.auctions.Find(auction);
	if (lot == nullptr) {
		if (preview.refusal == DebtRefusal::None) preview.refusal = DebtRefusal::UnknownAuction;
		return preview;
	}
	preview.reserve = lot->reserve;
	preview.value_now = GetPledgeAssets().GetValue(lot->asset);
	if (preview.value_now > 0) preview.premium = ToBasisPoints(static_cast<int64_t>(amount - preview.value_now), static_cast<int64_t>(preview.value_now), Rounding::TowardZero);
	if (!Company::IsValidID(company)) return preview;
	preview.cash_available = GameDebtEnvironment(StockQueryBasis::LastValuation).GetAvailableCash(company);
	preview.cash_after = preview.cash_available - amount;
	if (lot->asset.kind == AssetKind::Shares && Company::IsValidID(lot->asset.issuer)) {
		const StockShareholders holders = GetStockShareholders(lot->asset.issuer);
		preview.held_before = holders.companies[company.base()];
		preview.held_after = preview.held_before + ShareCount{lot->asset.quantity};
		preview.stake_before = GetStakeShare(preview.held_before, holders.total);
		preview.stake_after = GetStakeShare(preview.held_after, holders.total);
		preview.level_before = GetStakeLevel(preview.held_before, holders.total);
		preview.level_after = GetStakeLevel(preview.held_after, holders.total);
	}
	return preview;
}

/**
 * Get the closed auctions a company took part in: as the seller, the buyer or a bidder. Their bids are no
 * longer sealed.
 * @param viewer The company; a spectator took part in none.
 * @return The results, oldest first.
 */
std::vector<AuctionResult> GetAuctionResults(CompanyID viewer)
{
	std::vector<AuctionResult> list;
	if (!IsBankingEnabled() || !Company::IsValidID(viewer)) return list;
	for (const AuctionResult &result : _debt_market.auctions.results) {
		const bool bid = std::ranges::any_of(result.bids, [viewer](const AuctionBid &b) { return b.bidder == viewer; });
		if (bid || result.seller == viewer || result.winner == viewer) list.push_back(result);
	}
	return list;
}
