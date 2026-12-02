/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file pledge_asset.h What the debt market needs to know about a class of assets to take it as
 * security and to sell it: whether it exists, who holds how much, what it is worth, who may hold it.
 *
 * To make a new class pledgeable (industries, in M3): add an #AssetKind, implement this interface over
 * the system that owns the asset (read only), register it in the #PledgeAssets the shell passes in,
 * and teach the shell to move it (the debt market only says which #AssetTransfer happens; the shell
 * applies it, so the owning system can announce it).
 */

#ifndef PLEDGE_ASSET_H
#define PLEDGE_ASSET_H

#include "debt_type.h"

/** One class of assets that can be pledged and auctioned. */
class PledgeableAssetClass {
public:
	virtual ~PledgeableAssetClass() = default;

	/**
	 * Check whether an asset exists, so that it can be held and sold.
	 * @param asset The asset (its quantity does not matter).
	 * @return True when it exists.
	 */
	virtual bool Exists(const AssetRef &asset) const = 0;

	/**
	 * Get how much of an asset a company holds.
	 * @param owner The company.
	 * @param asset The asset (its quantity does not matter).
	 * @return The quantity held; zero when the asset does not exist.
	 */
	virtual int64_t GetHolding(CompanyID owner, const AssetRef &asset) const = 0;

	/**
	 * Get what an amount of an asset is worth now: the price it would fetch at its market value.
	 * @param asset The asset and the quantity.
	 * @return The value, rounded down; zero when the asset does not exist.
	 */
	virtual Money GetValue(const AssetRef &asset) const = 0;

	/**
	 * Get the smallest quantity of an asset worth at least an amount, at the value GetValue() gives.
	 * @param asset The asset (its quantity does not matter).
	 * @param amount The amount.
	 * @return The quantity; it may exceed any holding. Zero for an amount of zero or less.
	 */
	virtual int64_t GetQuantityWorth(const AssetRef &asset, Money amount) const = 0;

	/**
	 * Check whether a company may hold an asset (a company never holds its own shares).
	 * @param company The company.
	 * @param asset The asset.
	 * @return True when it may.
	 */
	virtual bool MayHold(CompanyID company, const AssetRef &asset) const = 0;
};

/** Every class of pledgeable assets, by kind. */
class PledgeAssets {
public:
	/**
	 * Register the implementation of a class.
	 * @param kind The class.
	 * @param assets Its implementation; must outlive this object.
	 */
	void Set(AssetKind kind, const PledgeableAssetClass *assets)
	{
		assert(to_underlying(kind) < this->classes.size());
		this->classes[to_underlying(kind)] = assets;
	}

	/**
	 * Get the implementation of a class.
	 * @param kind The class.
	 * @return The implementation; nullptr for an invalid class or one that was not registered.
	 */
	const PledgeableAssetClass *Get(AssetKind kind) const
	{
		return to_underlying(kind) < this->classes.size() ? this->classes[to_underlying(kind)] : nullptr;
	}

	/**
	 * Check whether an asset exists.
	 * @param asset The asset.
	 * @return False for an unknown class.
	 */
	bool Exists(const AssetRef &asset) const
	{
		const PledgeableAssetClass *assets = this->Get(asset.kind);
		return assets != nullptr && assets->Exists(asset);
	}

	/**
	 * Get what an asset is worth now.
	 * @param asset The asset.
	 * @return Zero for an unknown class.
	 */
	Money GetValue(const AssetRef &asset) const
	{
		const PledgeableAssetClass *assets = this->Get(asset.kind);
		return assets != nullptr ? assets->GetValue(asset) : Money{0};
	}

private:
	std::array<const PledgeableAssetClass *, to_underlying(AssetKind::End)> classes{}; ///< The implementations, by kind.
};

#endif /* PLEDGE_ASSET_H */
