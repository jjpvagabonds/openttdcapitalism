/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_company_state.h Storage of fork-owned per-company state, indexed by #CompanyID.
 *
 * #CompanyProperties is never extended by the fork. Instead every corporate subsystem keeps its
 * per-company state in a #CompanyStateTable and maintains it from its lifecycle callbacks
 * (see corporate_subsystem.h): ResetAll() on reset, Create() on company creation, Remove() on
 * company removal and Reconcile() after loading a savegame.
 */

#ifndef CORPORATE_COMPANY_STATE_H
#define CORPORATE_COMPANY_STATE_H

#include "../company_type.h"
#include "../core/convertible_through_base.hpp"

/**
 * One optional slot of state per company.
 * The table itself never looks at the company pool, so it can be unit-tested in isolation.
 * @tparam T The per-company state; default construction gives the state of a newly founded company.
 */
template <typename T>
class CompanyStateTable {
public:
	/** Result of #Reconcile. */
	struct ReconcileResult {
		uint created = 0; ///< Number of slots created with default state.
		uint dropped = 0; ///< Number of slots dropped because their company does not exist.
	};

	/** Drop the state of all companies. */
	void ResetAll()
	{
		for (auto &slot : this->slots) slot.reset();
	}

	/**
	 * Create the default state for a company.
	 * @param company The company; it must not have state yet.
	 * @return The newly created state.
	 */
	T &Create(CompanyID company)
	{
		assert(company < MAX_COMPANIES);
		assert(!this->Has(company));
		return this->slots[company].emplace();
	}

	/**
	 * Drop the state of a company, if it has any.
	 * @param company The company.
	 */
	void Remove(CompanyID company)
	{
		assert(company < MAX_COMPANIES);
		this->slots[company].reset();
	}

	/**
	 * Check whether a company has state.
	 * @param company The company.
	 * @return True when the company has state.
	 */
	bool Has(CompanyID company) const
	{
		return company < MAX_COMPANIES && this->slots[company].has_value();
	}

	/**
	 * Get the state of a company.
	 * @param company The company; it must have state.
	 * @return The state.
	 */
	T &Get(CompanyID company)
	{
		assert(this->Has(company));
		return *this->slots[company];
	}

	/**
	 * Get the state of a company.
	 * @param company The company; it must have state.
	 * @return The state.
	 */
	const T &Get(CompanyID company) const
	{
		assert(this->Has(company));
		return *this->slots[company];
	}

	/**
	 * Make the table match the set of existing companies: create default state for every
	 * existing company without state and drop the state of companies that do not exist.
	 * Used after loading a savegame, which may lack fork state (stock savegames) or be damaged.
	 * @param exists Predicate telling whether a #CompanyID belongs to an existing company.
	 * @return How many slots were created and dropped.
	 */
	template <typename TExists>
	ReconcileResult Reconcile(TExists &&exists)
	{
		ReconcileResult result;
		for (CompanyID company = CompanyID::Begin(); company < MAX_COMPANIES; ++company) {
			const bool company_exists = exists(company);
			if (company_exists && !this->Has(company)) {
				this->Create(company);
				result.created++;
			} else if (!company_exists && this->Has(company)) {
				this->Remove(company);
				result.dropped++;
			}
		}
		return result;
	}

private:
	TypedIndexContainer<std::array<std::optional<T>, MAX_COMPANIES>, CompanyID> slots{}; ///< State per company; empty when the company has none.
};

#endif /* CORPORATE_COMPANY_STATE_H */
