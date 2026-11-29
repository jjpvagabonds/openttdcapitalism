/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_text.h Plain text of the corporate layer that is not translated: figures in debug
 * logs, and decimal numbers typed in the console or a window. One set of helpers for the stock
 * exchange's log, the finance directors' log, the console and the order dialog.
 */

#ifndef CORPORATE_TEXT_H
#define CORPORATE_TEXT_H

#include "stock_type.h"

std::string FormatLogPrice(SharePrice price);
std::string FormatLogMoney(Money amount);
std::string FormatLogPercent(BasisPoints ratio);
std::string FormatLogMultiple(BasisPoints multiple);
std::optional<int64_t> ParseDecimal(std::string_view text, int decimals);

#endif /* CORPORATE_TEXT_H */
