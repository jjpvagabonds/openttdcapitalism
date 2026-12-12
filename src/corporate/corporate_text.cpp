/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file corporate_text.cpp Untranslated text of the corporate layer: figures in logs, decimals typed by players. */

#include "../stdafx.h"
#include "corporate_text.h"

#include "../core/string_consumer.hpp"

#include "../safeguards.h"

/** Decimals a share price in a log has at most (the price unit is a millionth; four show a hundredth of a penny). */
static constexpr int LOG_PRICE_DECIMALS = 4;
/** Decimals a share price in a log has at least, as money is written. */
static constexpr int LOG_PRICE_MIN_DECIMALS = 2;
/** One million, for formatting amounts of money. */
static constexpr uint64_t ONE_MILLION = 1'000'000;
/** One thousand, for formatting amounts of money. */
static constexpr uint64_t ONE_THOUSAND = 1'000;
/** Amounts below this are written out in full. */
static constexpr uint64_t COMPACT_MONEY_FROM = 10'000;
/** Basis points per tenth of a multiple. */
static constexpr int32_t BASIS_POINTS_PER_MULTIPLE_TENTH = BASIS_POINTS_PER_UNIT / 10;

/**
 * Get the magnitude of a number, also for the most negative one.
 * @param value The number.
 * @return Its absolute value.
 */
static uint64_t GetMagnitude(int64_t value)
{
	return value < 0 ? uint64_t{0} - static_cast<uint64_t>(value) : static_cast<uint64_t>(value);
}

/**
 * Format a share price for a log, in pounds with two to four decimals, e.g. "212.50" or "0.0025".
 * @param price The price; may be negative (earnings per share).
 * @return The text.
 */
std::string FormatLogPrice(SharePrice price)
{
	constexpr int64_t divisor = SHARE_PRICE_SCALE / 10'000;
	const int64_t shown = price.base() / divisor;
	const uint64_t magnitude = GetMagnitude(shown);
	std::string fraction = fmt::format("{:04}", magnitude % 10'000);
	while (static_cast<int>(fraction.size()) > LOG_PRICE_MIN_DECIMALS && fraction.back() == '0') fraction.pop_back();
	static_assert(LOG_PRICE_DECIMALS == 4);
	return fmt::format("{}{}.{}", shown < 0 ? "-" : "", magnitude / 10'000, fraction);
}

/**
 * Format an amount of money compactly for a log, e.g. "8500", "120k", "1.2M".
 * @param amount The amount.
 * @return The text.
 */
std::string FormatLogMoney(Money amount)
{
	const int64_t value = static_cast<int64_t>(amount);
	const std::string_view sign = value < 0 ? "-" : "";
	const uint64_t magnitude = GetMagnitude(value);
	if (magnitude < COMPACT_MONEY_FROM) return fmt::format("{}{}", sign, magnitude);
	if (magnitude < ONE_MILLION) return fmt::format("{}{}k", sign, (magnitude + ONE_THOUSAND / 2) / ONE_THOUSAND);
	const uint64_t tenths = (magnitude + ONE_MILLION / 20) / (ONE_MILLION / 10);
	return fmt::format("{}{}.{}M", sign, tenths / 10, tenths % 10);
}

/**
 * Format a ratio as a percentage for a log, e.g. "31%" or "4.5%".
 * @param ratio The ratio.
 * @return The text.
 */
std::string FormatLogPercent(BasisPoints ratio)
{
	const int32_t value = ratio.base();
	const int32_t magnitude = std::abs(value);
	const std::string_view sign = value < 0 ? "-" : "";
	if (magnitude >= 10 * BASIS_POINTS_PER_PERCENT) return fmt::format("{}{}%", sign, (magnitude + BASIS_POINTS_PER_PERCENT / 2) / BASIS_POINTS_PER_PERCENT);
	const int32_t tenths = (magnitude + BASIS_POINTS_PER_PERCENT / 20) / (BASIS_POINTS_PER_PERCENT / 10);
	return fmt::format("{}{}.{}%", sign, tenths / 10, tenths % 10);
}

/**
 * Format a multiple for a log, e.g. "13.4x" or, for an interest cover of losses, "-2.3x".
 * @param multiple The multiple.
 * @return The text.
 */
std::string FormatLogMultiple(BasisPoints multiple)
{
	const int32_t tenths = std::abs(multiple.base() / BASIS_POINTS_PER_MULTIPLE_TENTH);
	return fmt::format("{}{}.{}x", multiple < 0 ? "-" : "", tenths / 10, tenths % 10);
}

/**
 * Read a non-negative decimal number as typed, "12", "12.5", "12,50" or ".25", as a whole number of
 * its smallest unit: ParseDecimal("12.5", 2) is 1250.
 * @param text The text.
 * @param decimals The decimals of the unit; more typed decimals are refused.
 * @return The number in units of 10^-decimals, if the text is a valid number that fits.
 */
std::optional<int64_t> ParseDecimal(std::string_view text, int decimals)
{
	assert(decimals >= 0 && decimals < std::numeric_limits<int64_t>::digits10);
	const size_t point = text.find_first_of(".,");
	const std::string_view whole_text = text.substr(0, point);
	const std::optional<int64_t> whole = whole_text.empty() ? std::optional<int64_t>{0} : ParseInteger<int64_t>(whole_text);
	if (!whole.has_value() || *whole < 0) return std::nullopt;

	int64_t scale = 1;
	for (int i = 0; i < decimals; i++) scale *= 10;
	if (*whole > std::numeric_limits<int64_t>::max() / scale) return std::nullopt;

	int64_t fraction = 0;
	if (point != std::string_view::npos) {
		std::string digits{text.substr(point + 1)};
		if (static_cast<int>(digits.size()) > decimals || (digits.empty() && whole_text.empty())) return std::nullopt;
		if (digits.empty()) return *whole * scale;
		digits.resize(decimals, '0');
		const std::optional<int64_t> parsed = ParseInteger<int64_t>(digits);
		if (!parsed.has_value() || *parsed < 0) return std::nullopt;
		fraction = *parsed;
	}
	return *whole * scale + fraction;
}
