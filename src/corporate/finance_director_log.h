/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file finance_director_log.h What the finance director's decisions are called in the debug log:
 * what an action does and which rule chose it, with the figure behind it. Wording only; the rules
 * are in finance_director_calc.h.
 */

#ifndef FINANCE_DIRECTOR_LOG_H
#define FINANCE_DIRECTOR_LOG_H

#include "finance_director_type.h"

std::string DescribeDirectorAction(const DirectorAction &action, const DirectorSnapshot &snapshot);

#endif /* FINANCE_DIRECTOR_LOG_H */
