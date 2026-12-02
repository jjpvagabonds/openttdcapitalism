/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file pledge_shares.cpp Shareholdings in other companies as a class of pledgeable assets. */

#include "../stdafx.h"
#include "pledge_shares.h"

#include "../safeguards.h"

/**
 * Check whether the issuer of shares is on the exchange.
 * @param asset The shares.
 * @return True for shares of a company the exchange knows.
 */
bool ShareAssets::Exists(const AssetRef &asset) const
{
	return asset.kind == AssetKind::Shares && this->market.HasCompany(asset.issuer);
}

/**
 * Get how many shares of an issuer a company holds.
 * @param owner The company.
 * @param asset The shares.
 * @return The shares held; zero for an unknown issuer or holder.
 */
int64_t ShareAssets::GetHolding(CompanyID owner, const AssetRef &asset) const
{
	if (!this->Exists(asset) || owner >= MAX_COMPANIES) return 0;
	return this->market.Get(asset.issuer).holdings[owner].base();
}

/**
 * Get what shares are worth at the issuer's price without any tender offer: a lender values its
 * security at what the shares fetch when the offer is gone, so an offer (a friend's, say) never raises
 * what may be borrowed against them.
 * @param asset The shares.
 * @return The value, rounded down.
 */
Money ShareAssets::GetValue(const AssetRef &asset) const
{
	if (!this->Exists(asset) || asset.quantity <= 0) return 0;
	return GetSharesValue(ShareCount{asset.quantity}, this->market.Get(asset.issuer).GetUndisturbedPrice(), Rounding::Down);
}

/**
 * Get the fewest shares worth at least an amount at the price without any tender offer (GetValue()).
 * @param asset The shares.
 * @param amount The amount.
 * @return The shares; the most a holding can have when the price is zero.
 */
int64_t ShareAssets::GetQuantityWorth(const AssetRef &asset, Money amount) const
{
	if (amount <= 0 || !this->Exists(asset)) return 0;
	const SharePrice price = this->market.Get(asset.issuer).GetUndisturbedPrice();
	if (price <= 0) return STOCK_MAX_TOTAL_SHARES.base();
	return MulDivSaturating(static_cast<int64_t>(amount), SHARE_PRICE_SCALE, price.base(), Rounding::Up);
}

/**
 * Check whether a company may hold shares: never its own.
 * @param company The company.
 * @param asset The shares.
 * @return True when the company is not the issuer.
 */
bool ShareAssets::MayHold(CompanyID company, const AssetRef &asset) const
{
	return company != asset.issuer;
}
