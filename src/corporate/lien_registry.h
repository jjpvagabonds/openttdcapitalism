/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file lien_registry.h The registry of security interests: who pledged what to whom for which debt.
 *
 * The registry only records; the debt market decides when a lien is made, released or seized. It
 * answers the one question the rest of the game asks: how much of an asset a company has pledged, so
 * the stock exchange refuses to sell it and nobody pledges the same shares twice.
 */

#ifndef LIEN_REGISTRY_H
#define LIEN_REGISTRY_H

#include "lien_type.h"

/** Every lien. */
class LienRegistry {
public:
	std::vector<Lien> liens; ///< Every lien, in the order of their numbers. Change only through the operations below; the savegame code loads it directly.
	uint32_t next_id = DEBT_FIRST_ID; ///< Number of the next lien.

	void Clear();
	const Lien *Find(uint32_t id) const;
	Lien *FindMutable(uint32_t id);
	int64_t GetPledged(CompanyID owner, const AssetRef &asset) const;
	size_t CountOf(CompanyID owner) const;
	std::vector<uint32_t> OnDebt(const DebtRef &debt) const;
	std::vector<uint32_t> WithAsset(AssetKind kind, CompanyID issuer) const;
	std::vector<uint32_t> Involving(CompanyID company) const;

	uint32_t Add(CompanyID owner, const Creditor &creditor, const DebtRef &debt, const AssetRef &asset, TimerGameEconomy::Date today);
	void Remove(uint32_t id);

	std::optional<std::string> FindInconsistency() const;
};

#endif /* LIEN_REGISTRY_H */
