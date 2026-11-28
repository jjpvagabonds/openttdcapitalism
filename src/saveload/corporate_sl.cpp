/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file corporate_sl.cpp Savegame chunks of the corporate layer.
 *
 * All fork chunks are table chunks with IDs starting with 'CP'. Fields are matched by name, so
 * fields may be added (older savegames leave them at the value the object had before loading,
 * so always load into default-constructed state) or removed (unknown fields are skipped).
 * The type of a field must never change, and an SLE_ARR must keep its length; use a struct list
 * where the number of elements may change. Stock savegames contain none of these chunks; the
 * after_load callbacks of the subsystems fill in defaults.
 */

#include "../stdafx.h"

#include "saveload.h"

#include "../company_type.h"
#include "../corporate/climate_base.h"
#include "../corporate/climate_calc.h"
#include "../corporate/corporate_save_version.h"
#include "../corporate/ledger_base.h"

#include "../table/strings.h"

#include "../safeguards.h"

CorporateSaveVersion _corporate_sl_version = CSV_NONE;

/** Corporate save version as stored in or read from the CPHD chunk. */
static uint16_t _corporate_header_version = CSV_NONE;

/** Description of the corporate header. */
static const SaveLoad _corporate_header_desc[] = {
	SLEG_VAR("version", _corporate_header_version, SLE_UINT16),
};

/** Corporate header: the corporate save version. Saved first, so later fork chunks may consult it while loading. */
struct CPHDChunkHandler : ChunkHandler {
	CPHDChunkHandler() : ChunkHandler('CPHD', CH_TABLE) {}

	void Save() const override
	{
		SlTableHeader(_corporate_header_desc);

		_corporate_header_version = CSV_CURRENT;
		SlSetArrayIndex(0);
		SlGlobList(_corporate_header_desc);
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_corporate_header_desc);

		_corporate_header_version = CSV_NONE;
		if (SlIterateArray() == -1) SlErrorCorrupt("Missing CPHD entry");
		SlGlobList(slt);
		if (SlIterateArray() != -1) SlErrorCorrupt("Too many CPHD entries");

		if (_corporate_header_version == CSV_NONE) SlErrorCorrupt("Invalid corporate save version");
		if (_corporate_header_version > CSV_CURRENT) {
			SlError(STR_GAME_SAVELOAD_ERROR_TOO_NEW_SAVEGAME, fmt::format("corporate save version {} is newer than {}", _corporate_header_version, to_underlying(CSV_CURRENT)));
		}
		_corporate_sl_version = static_cast<CorporateSaveVersion>(_corporate_header_version);
	}
};

/**
 * Description of one field of a ledger year: the amount of one category, named by its save key.
 * @tparam I Index of the category.
 * @return The description.
 */
template <size_t I>
static SaveLoad GetLedgerYearField()
{
	return SLE_VARNAME(LedgerYear, amounts[I], _ledger_categories[I].save_key, SLE_INT64);
}

/**
 * Description of a ledger year: one named field per category.
 * @tparam I Indices of all categories.
 * @return The description.
 */
template <size_t... I>
static std::array<SaveLoad, sizeof...(I)> MakeLedgerYearDescription(std::index_sequence<I...>)
{
	return {GetLedgerYearField<I>()...};
}

/** The years of a ledger, saved as a list so that the number of years kept may change. */
class SlLedgerYears : public DefaultSaveLoadHandler<SlLedgerYears, LedgerBook> {
public:
	static inline const std::array<SaveLoad, LEDGER_CATEGORY_COUNT> description = MakeLedgerYearDescription(std::make_index_sequence<LEDGER_CATEGORY_COUNT>{}); ///< Fields of one year.
	static inline const SaveLoadCompatTable compat_description = {}; ///< No pre-table savegames contain this chunk.

	/** Upper limit for the number of years in a savegame, to detect corrupt data. */
	static constexpr size_t MAX_SAVED_YEARS = UINT8_MAX;

	void Save(LedgerBook *book) const override
	{
		SlSetStructListLength(book->years.size());
		for (LedgerYear &year : book->years) {
			SlObject(&year, this->GetDescription());
		}
	}

	void Load(LedgerBook *book) const override
	{
		const size_t saved_years = SlGetStructListLength(MAX_SAVED_YEARS);
		for (size_t i = 0; i < saved_years; i++) {
			/* Years beyond the history this build keeps are read and dropped. */
			LedgerYear dropped{};
			SlObject(i < book->years.size() ? &book->years[i] : &dropped, this->GetLoadDescription());
		}
	}
};

/** Description of the ledger of one company. */
static const SaveLoad _corporate_ledger_desc[] = {
	SLEG_STRUCTLIST("years", SlLedgerYears),
};

/** Corporate ledgers, one entry per company that has one, indexed by #CompanyID. */
struct CPLGChunkHandler : ChunkHandler {
	CPLGChunkHandler() : ChunkHandler('CPLG', CH_TABLE) {}

	void Save() const override
	{
		SlTableHeader(_corporate_ledger_desc);

		for (CompanyID company = CompanyID::Begin(); company < MAX_COMPANIES; ++company) {
			if (!_corporate_ledgers.Has(company)) continue;
			SlSetArrayIndex(company.base());
			SlObject(&_corporate_ledgers.Get(company), _corporate_ledger_desc);
		}
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_corporate_ledger_desc);

		int index;
		while ((index = SlIterateArray()) != -1) {
			if (index >= MAX_COMPANIES) SlErrorCorrupt("Invalid company in CPLG");
			const CompanyID company{static_cast<CompanyID::BaseType>(index)};
			if (_corporate_ledgers.Has(company)) SlErrorCorrupt("Duplicate company in CPLG");
			SlObject(&_corporate_ledgers.Create(company), slt);
		}
	}
};

/** Description of the economic climate. */
static const SaveLoad _corporate_climate_desc[] = {
	SLE_VAR(ClimateState, phase, SLE_UINT8),
	SLE_VAR(ClimateState, months_in_phase, SLE_UINT16),
	SLE_VAR(ClimateState, phase_length, SLE_UINT16),
	SLE_VAR(ClimateState, base_rate, SLE_INT32),
	SLE_VAR(ClimateState, price_earnings, SLE_INT32),
	SLE_VAR(ClimateState, demand, SLE_INT32),
};

/** The economic climate: a single entry. Savegames before #CSV_CLIMATE lack it; the climate's after_load derives it. */
struct CPCLChunkHandler : ChunkHandler {
	CPCLChunkHandler() : ChunkHandler('CPCL', CH_TABLE) {}

	void Save() const override
	{
		SlTableHeader(_corporate_climate_desc);

		SlSetArrayIndex(0);
		SlObject(&_climate, _corporate_climate_desc);
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_corporate_climate_desc);

		/* Fields missing from the savegame keep these values. */
		_climate = CLIMATE_NEUTRAL_STATE;
		if (SlIterateArray() == -1) SlErrorCorrupt("Missing CPCL entry");
		SlObject(&_climate, slt);
		if (SlIterateArray() != -1) SlErrorCorrupt("Too many CPCL entries");

		if (!IsValidClimatePhase(_climate.phase)) SlErrorCorrupt("Invalid climate phase");
	}
};

static const CPHDChunkHandler CPHD;
static const CPLGChunkHandler CPLG;
static const CPCLChunkHandler CPCL;
static const ChunkHandlerRef corporate_chunk_handlers[] = {
	CPHD,
	CPLG,
	CPCL,
};

extern const ChunkHandlerTable _corporate_chunk_handlers(corporate_chunk_handlers);
