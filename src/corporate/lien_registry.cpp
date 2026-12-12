/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file lien_registry.cpp The registry of security interests. */

#include "../stdafx.h"
#include "lien_registry.h"

#include "../safeguards.h"

/** Drop every lien. */
void LienRegistry::Clear()
{
	this->liens.clear();
	this->next_id = DEBT_FIRST_ID;
}

/**
 * Find a lien.
 * @param id The lien.
 * @return The lien, or nullptr.
 */
const Lien *LienRegistry::Find(uint32_t id) const
{
	for (const Lien &lien : this->liens) {
		if (lien.id == id) return &lien;
	}
	return nullptr;
}

/**
 * Find a lien for changing it.
 * @param id The lien.
 * @return The lien, or nullptr.
 */
Lien *LienRegistry::FindMutable(uint32_t id)
{
	for (Lien &lien : this->liens) {
		if (lien.id == id) return &lien;
	}
	return nullptr;
}

/**
 * Get how much of an asset a company has pledged, seized assets included: none of it may be sold or
 * pledged again.
 * @param owner The company.
 * @param asset The asset (its quantity does not matter).
 * @return The quantity pledged.
 */
int64_t LienRegistry::GetPledged(CompanyID owner, const AssetRef &asset) const
{
	int64_t pledged = 0;
	for (const Lien &lien : this->liens) {
		if (lien.owner == owner && lien.asset.kind == asset.kind && lien.asset.issuer == asset.issuer) pledged += lien.asset.quantity;
	}
	return pledged;
}

/**
 * Count a company's liens.
 * @param owner The company.
 * @return The number of assets it has pledged.
 */
size_t LienRegistry::CountOf(CompanyID owner) const
{
	return static_cast<size_t>(std::ranges::count_if(this->liens, [owner](const Lien &lien) { return lien.owner == owner; }));
}

/**
 * Get the liens securing a debt.
 * @param debt The debt.
 * @return Their numbers, ascending.
 */
std::vector<uint32_t> LienRegistry::OnDebt(const DebtRef &debt) const
{
	std::vector<uint32_t> ids;
	for (const Lien &lien : this->liens) {
		if (lien.debt == debt) ids.push_back(lien.id);
	}
	return ids;
}

/**
 * Get the liens on an asset, whoever pledged it.
 * @param kind The class of the asset.
 * @param issuer The issuer of the shares.
 * @return Their numbers, ascending.
 */
std::vector<uint32_t> LienRegistry::WithAsset(AssetKind kind, CompanyID issuer) const
{
	std::vector<uint32_t> ids;
	for (const Lien &lien : this->liens) {
		if (lien.asset.kind == kind && lien.asset.issuer == issuer) ids.push_back(lien.id);
	}
	return ids;
}

/**
 * Get the liens a company is party to: as the owner, as the creditor, or as the issuer of the asset.
 * @param company The company.
 * @return Their numbers, ascending.
 */
std::vector<uint32_t> LienRegistry::Involving(CompanyID company) const
{
	std::vector<uint32_t> ids;
	for (const Lien &lien : this->liens) {
		const bool creditor = lien.creditor.kind == CreditorKind::Company && lien.creditor.company == company;
		if (lien.owner == company || creditor || lien.asset.issuer == company) ids.push_back(lien.id);
	}
	return ids;
}

/**
 * Record a pledge; the debt market has checked it.
 * @param owner Who pledges the asset.
 * @param creditor Who holds the security.
 * @param debt The debt it secures.
 * @param asset The asset.
 * @param today Today.
 * @return The lien's number.
 */
uint32_t LienRegistry::Add(CompanyID owner, const Creditor &creditor, const DebtRef &debt, const AssetRef &asset, TimerGameEconomy::Date today)
{
	Lien lien;
	lien.id = this->next_id++;
	lien.owner = owner;
	lien.creditor = creditor;
	lien.debt = debt;
	lien.asset = asset;
	lien.since = today;
	this->liens.push_back(lien);
	return lien.id;
}

/**
 * Remove a lien: it was released, it lapsed or its asset was sold.
 * @param id The lien.
 */
void LienRegistry::Remove(uint32_t id)
{
	std::erase_if(this->liens, [id](const Lien &lien) { return lien.id == id; });
}

/**
 * Check every invariant of the registry: numbers ascending, a positive quantity of a known class, a
 * creditor that is not the owner, the owner as the debtor, an auction exactly while seized.
 * @return A description of the first broken invariant, or std::nullopt.
 */
std::optional<std::string> LienRegistry::FindInconsistency() const
{
	uint32_t previous = 0;
	for (const Lien &lien : this->liens) {
		if (lien.id <= previous || lien.id >= this->next_id) return fmt::format("lien {}: number out of order", lien.id);
		previous = lien.id;
		if (!lien.asset.IsValid() || lien.asset.quantity <= 0) return fmt::format("lien {}: no asset", lien.id);
		if (lien.owner >= MAX_COMPANIES || lien.debt.debtor != lien.owner) return fmt::format("lien {}: the owner is not the debtor", lien.id);
		if (lien.creditor.kind == CreditorKind::Company && lien.creditor.company == lien.owner) return fmt::format("lien {}: pledged to its owner", lien.id);
		if (lien.asset.issuer == lien.owner) return fmt::format("lien {}: shares of the owner itself", lien.id);
		if ((lien.state == LienState::Seized) != (lien.auction != 0)) return fmt::format("lien {}: state and auction disagree", lien.id);
	}
	return std::nullopt;
}
