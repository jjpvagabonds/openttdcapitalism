/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file disclosure_type.h Types of disclosure: how much of a company's affairs another company sees
 * (GAME_PLAN.md §4 "rivals see them at reduced precision", §5.2 "≥ 10 %: insider view").
 *
 * Display policy only: nothing in game state depends on it. Commands and game logic always use the
 * exact figures; the windows ask what a viewer may see and show the rest coarsely or not at all.
 */

#ifndef DISCLOSURE_TYPE_H
#define DISCLOSURE_TYPE_H

#include "corporate_type.h"

/** How much of a company's affairs a viewer sees. */
enum class DisclosureLevel : uint8_t {
	Outsider, ///< A spectator or another company with less than an insider's stake: public facts exactly, the company's figures coarsely, its private dealings not at all.
	Insider, ///< A holder of an insider's stake (#DISCLOSURE_INSIDER_LEVEL): the full statements, as the company itself sees them.
	Own, ///< The company itself.

	End, ///< End marker.
};

#endif /* DISCLOSURE_TYPE_H */
