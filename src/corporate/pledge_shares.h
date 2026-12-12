/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file pledge_shares.h Shareholdings in other companies as a class of pledgeable assets, read from the stock exchange's model. */

#ifndef PLEDGE_SHARES_H
#define PLEDGE_SHARES_H

#include "pledge_asset.h"
#include "stock_market.h"

/** Shares held in other companies: worth their settled price, the price the score and every valuation of holdings use. */
class ShareAssets : public PledgeableAssetClass {
public:
	/**
	 * Read shareholdings from a stock exchange.
	 * @param market The stock exchange; must outlive this object.
	 */
	explicit ShareAssets(const StockMarket &market) : market(market) {}

	bool Exists(const AssetRef &asset) const override;
	int64_t GetHolding(CompanyID owner, const AssetRef &asset) const override;
	Money GetValue(const AssetRef &asset) const override;
	int64_t GetQuantityWorth(const AssetRef &asset, Money amount) const override;
	bool MayHold(CompanyID company, const AssetRef &asset) const override;

private:
	const StockMarket &market; ///< The stock exchange.
};

#endif /* PLEDGE_SHARES_H */
