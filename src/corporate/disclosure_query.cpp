/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file disclosure_query.cpp The query of disclosure (disclosure_func.h). */

#include "../stdafx.h"
#include "disclosure_func.h"
#include "stock_func.h"

#include "../company_base.h"

#include "../safeguards.h"

/**
 * Get what a viewer may see of a company: everything for the company itself and an insider (a stake of
 * #DISCLOSURE_INSIDER_LEVEL or more), public facts and coarse figures for everyone else.
 * @param viewer The viewing company; a spectator (or any invalid company) is an outsider.
 * @param company The company looked at.
 * @return What the viewer may see.
 */
CompanyDisclosure GetCompanyDisclosure(CompanyID viewer, CompanyID company)
{
	CompanyDisclosure disclosure;
	if (!Company::IsValidID(viewer) || !Company::IsValidID(company)) return disclosure;
	const bool own = viewer == company;
	disclosure.level = GetDisclosureLevel(own, own ? StakeLevel::None : GetStockStakeLevel(viewer, company));
	return disclosure;
}
