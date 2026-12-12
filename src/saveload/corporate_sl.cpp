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
#include "../corporate/bank_base.h"
#include "../corporate/climate_base.h"
#include "../corporate/climate_calc.h"
#include "../corporate/corporate_save_version.h"
#include "../corporate/debt_base.h"
#include "../corporate/finance_director_base.h"
#include "../corporate/insolvency_base.h"
#include "../corporate/ledger_base.h"
#include "../corporate/stock_base.h"
#include "../corporate/tender_base.h"

#include "../table/strings.h"

#include "../safeguards.h"

CorporateSaveVersion _corporate_sl_version = CSV_NONE;

/** Corporate save version as stored in or read from the CPHD chunk. */
static uint16_t _corporate_header_version = CSV_NONE;

/** Whether the savegame was saved by a single player whose company had been taken over, watching as a spectator (IsLocalPlayerRetiredSpectator()). */
static bool _corporate_header_local_player_retired = false;

/** Description of the corporate header. */
static const SaveLoad _corporate_header_desc[] = {
	SLEG_VAR("version", _corporate_header_version, SLE_UINT16),
	SLEG_VAR("local_player_retired", _corporate_header_local_player_retired, SLE_BOOL),
};

/**
 * Corporate header: the corporate save version, and whether the single player had retired. Saved
 * first, so later fork chunks may consult it while loading. The retired player is not game state
 * (nothing in the simulation depends on it, and network games never record it): it only keeps a
 * single player who was taken over a spectator when the game is loaded again.
 */
struct CPHDChunkHandler : ChunkHandler {
	CPHDChunkHandler() : ChunkHandler('CPHD', CH_TABLE) {}

	void Save() const override
	{
		SlTableHeader(_corporate_header_desc);

		_corporate_header_version = CSV_CURRENT;
		_corporate_header_local_player_retired = IsLocalPlayerRetiredSpectator();
		SlSetArrayIndex(0);
		SlGlobList(_corporate_header_desc);
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_corporate_header_desc);

		_corporate_header_version = CSV_NONE;
		_corporate_header_local_player_retired = false;
		if (SlIterateArray() == -1) SlErrorCorrupt("Missing CPHD entry");
		SlGlobList(slt);
		if (SlIterateArray() != -1) SlErrorCorrupt("Too many CPHD entries");
		SetLocalFounderRetired(_corporate_header_local_player_retired);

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
	SLE_VAR(ClimateState, credit_appetite, SLE_INT32),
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

/** One shareholding (or one trader's monthly volume) of a stock issuer. */
struct SlStockSharesEntry {
	CompanyID company = CompanyID::Invalid(); ///< The holder or trader.
	ShareCount shares{0}; ///< The shares.
};

/** The shareholding being saved or loaded. */
static SlStockSharesEntry _sl_stock_shares;

/** One price sample of a stock issuer, while it is saved or loaded. */
static SharePrice _sl_stock_price;

/** One quarter of a stock issuer's profit adjustments, while it is saved or loaded. */
static Money _sl_stock_profit_adjustment;

/** One trader's price impact in a stock issuer, while it is saved or loaded. */
struct SlStockPressureEntry {
	CompanyID company = CompanyID::Invalid(); ///< The trader.
	SharePrice pressure{0}; ///< Its price impact this month.
};

/** The price impact being saved or loaded. */
static SlStockPressureEntry _sl_stock_pressure;

/** The piece of sentiment news being saved or loaded. */
static SentimentNews _sl_sentiment_news;

/**
 * Shares of an issuer held (or traded this month) by each company, saved as a list of the non-zero entries.
 * @tparam TMember The member of #StockIssuer.
 */
template <CompanyShares StockIssuer::*TMember>
class SlStockCompanyShares : public DefaultSaveLoadHandler<SlStockCompanyShares<TMember>, StockIssuer> {
public:
	/** Fields of one entry. */
	static inline const SaveLoad description[] = {
		SLEG_VAR("company", _sl_stock_shares.company, SLE_UINT8),
		SLEG_VAR("shares", _sl_stock_shares.shares, SLE_INT64),
	};
	static inline const SaveLoadCompatTable compat_description = {}; ///< No pre-table savegames contain this chunk.

	void Save(StockIssuer *issuer) const override
	{
		const CompanyShares &shares = issuer->*TMember;
		SlSetStructListLength(static_cast<size_t>(std::ranges::count_if(shares, [](ShareCount count) { return count != 0; })));
		for (CompanyID company = CompanyID::Begin(); company < MAX_COMPANIES; ++company) {
			if (shares[company] == 0) continue;
			_sl_stock_shares = {company, shares[company]};
			SlObject(nullptr, this->GetDescription());
		}
	}

	void Load(StockIssuer *issuer) const override
	{
		CompanyShares &shares = issuer->*TMember;
		const size_t count = SlGetStructListLength(MAX_COMPANIES);
		for (size_t i = 0; i < count; i++) {
			_sl_stock_shares = {};
			SlObject(nullptr, this->GetLoadDescription());
			if (_sl_stock_shares.company >= MAX_COMPANIES || _sl_stock_shares.shares < 0) SlErrorCorrupt("Invalid shares in CPSM");
			shares[_sl_stock_shares.company] = _sl_stock_shares.shares;
		}
	}
};

/**
 * A price history of an issuer, oldest sample first.
 * @tparam TMember The member of #StockIssuer.
 */
template <std::vector<SharePrice> StockIssuer::*TMember>
class SlStockPriceSeries : public DefaultSaveLoadHandler<SlStockPriceSeries<TMember>, StockIssuer> {
public:
	/** Fields of one sample. */
	static inline const SaveLoad description[] = {
		SLEG_VAR("price", _sl_stock_price, SLE_INT64),
	};
	static inline const SaveLoadCompatTable compat_description = {}; ///< No pre-table savegames contain this chunk.

	/** Upper limit for the number of samples in a savegame, to detect corrupt data. */
	static constexpr size_t MAX_SAVED_SAMPLES = UINT16_MAX;
	/** Samples this build keeps; older samples of a longer saved history are dropped. */
	static constexpr size_t CAPACITY = TMember == &StockIssuer::daily_closes ? STOCK_HISTORY_DAYS : STOCK_HISTORY_MONTHS;

	void Save(StockIssuer *issuer) const override
	{
		const std::vector<SharePrice> &series = issuer->*TMember;
		SlSetStructListLength(series.size());
		for (SharePrice price : series) {
			_sl_stock_price = price;
			SlObject(nullptr, this->GetDescription());
		}
	}

	void Load(StockIssuer *issuer) const override
	{
		std::vector<SharePrice> &series = issuer->*TMember;
		const size_t count = SlGetStructListLength(MAX_SAVED_SAMPLES);
		for (size_t i = 0; i < count; i++) {
			_sl_stock_price = SharePrice{0};
			SlObject(nullptr, this->GetLoadDescription());
			AppendPriceSample(series, _sl_stock_price, CAPACITY);
		}
	}
};

/** Each trader's price impact in an issuer this month, saved as a list of the non-zero entries. */
class SlStockTraderPressure : public DefaultSaveLoadHandler<SlStockTraderPressure, StockIssuer> {
public:
	/** Fields of one entry. */
	static inline const SaveLoad description[] = {
		SLEG_VAR("company", _sl_stock_pressure.company, SLE_UINT8),
		SLEG_VAR("pressure", _sl_stock_pressure.pressure, SLE_INT64),
	};
	static inline const SaveLoadCompatTable compat_description = {}; ///< No pre-table savegames contain this chunk.

	void Save(StockIssuer *issuer) const override
	{
		SlSetStructListLength(static_cast<size_t>(std::ranges::count_if(issuer->pressure, [](SharePrice price) { return price != 0; })));
		for (CompanyID company = CompanyID::Begin(); company < MAX_COMPANIES; ++company) {
			if (issuer->pressure[company] == 0) continue;
			_sl_stock_pressure = {company, issuer->pressure[company]};
			SlObject(nullptr, this->GetDescription());
		}
	}

	void Load(StockIssuer *issuer) const override
	{
		const size_t count = SlGetStructListLength(MAX_COMPANIES);
		for (size_t i = 0; i < count; i++) {
			_sl_stock_pressure = {};
			SlObject(nullptr, this->GetLoadDescription());
			if (_sl_stock_pressure.company >= MAX_COMPANIES) SlErrorCorrupt("Invalid price impact in CPSM");
			issuer->pressure[_sl_stock_pressure.company] = _sl_stock_pressure.pressure;
		}
	}
};

/** The news that moved an issuer's market sentiment, newest first. */
class SlStockSentimentNews : public DefaultSaveLoadHandler<SlStockSentimentNews, StockIssuer> {
public:
	/** Fields of one piece of news. */
	static inline const SaveLoad description[] = {
		SLEG_VAR("kind", _sl_sentiment_news.kind, SLE_UINT8),
		SLEG_VAR("impact", _sl_sentiment_news.impact, SLE_INT32),
		SLEG_VAR("age_months", _sl_sentiment_news.age_months, SLE_UINT8),
		SLEG_VAR("other", _sl_sentiment_news.other, SLE_UINT8),
	};
	static inline const SaveLoadCompatTable compat_description = {}; ///< No pre-table savegames contain this chunk.

	void Save(StockIssuer *issuer) const override
	{
		SlSetStructListLength(issuer->sentiment.recent.size());
		for (const SentimentNews &news : issuer->sentiment.recent) {
			_sl_sentiment_news = news;
			SlObject(nullptr, this->GetDescription());
		}
	}

	void Load(StockIssuer *issuer) const override
	{
		const size_t count = SlGetStructListLength(UINT8_MAX);
		for (size_t i = 0; i < count; i++) {
			_sl_sentiment_news = {};
			SlObject(nullptr, this->GetLoadDescription());
			if (to_underlying(_sl_sentiment_news.kind) >= to_underlying(SentimentNewsKind::End)) SlErrorCorrupt("Invalid sentiment news in CPSM");
			/* News beyond what this build keeps is dropped. */
			if (issuer->sentiment.recent.size() < STOCK_SENTIMENT_NEWS_KEPT) issuer->sentiment.recent.push_back(_sl_sentiment_news);
		}
	}
};

/** The profit adjustments of an issuer per quarter, saved as a list so the number of quarters kept may change. */
class SlStockProfitAdjustments : public DefaultSaveLoadHandler<SlStockProfitAdjustments, StockIssuer> {
public:
	/** Fields of one quarter. */
	static inline const SaveLoad description[] = {
		SLEG_VAR("amount", _sl_stock_profit_adjustment, SLE_INT64),
	};
	static inline const SaveLoadCompatTable compat_description = {}; ///< No pre-table savegames contain this chunk.

	/** Upper limit for the number of quarters in a savegame, to detect corrupt data. */
	static constexpr size_t MAX_SAVED_QUARTERS = UINT8_MAX;

	void Save(StockIssuer *issuer) const override
	{
		SlSetStructListLength(issuer->profit_adjustments.size());
		for (Money amount : issuer->profit_adjustments) {
			_sl_stock_profit_adjustment = amount;
			SlObject(nullptr, this->GetDescription());
		}
	}

	void Load(StockIssuer *issuer) const override
	{
		const size_t count = SlGetStructListLength(MAX_SAVED_QUARTERS);
		for (size_t i = 0; i < count; i++) {
			_sl_stock_profit_adjustment = 0;
			SlObject(nullptr, this->GetLoadDescription());
			/* Quarters beyond the history this build keeps are dropped. */
			if (i < issuer->profit_adjustments.size()) issuer->profit_adjustments[i] = _sl_stock_profit_adjustment;
		}
	}
};

/** Description of a company on the stock exchange. */
static const SaveLoad _stock_issuer_desc[] = {
	SLE_VAR(StockIssuer, listed, SLE_BOOL),
	SLE_VAR(StockIssuer, total_shares, SLE_INT64),
	SLE_VAR(StockIssuer, founder_shares, SLE_INT64),
	SLE_VAR(StockIssuer, public_shares, SLE_INT64),
	SLEG_STRUCTLIST("holdings", SlStockCompanyShares<&StockIssuer::holdings>),
	/* Before #CSV_MARKET_SENTIMENT the price was a "base_price" that converged on the fair value, plus a shared "order_pressure"; both are skipped, so such a savegame starts with a neutral sentiment. */
	SLE_VARNAME(StockIssuer, sentiment.mood, "sentiment_mood", SLE_INT32),
	SLE_VARNAME(StockIssuer, sentiment.news, "sentiment_news", SLE_INT32),
	SLE_VARNAME(StockIssuer, sentiment.month_ago, "sentiment_month_ago", SLE_INT32),
	SLEG_STRUCTLIST("sentiment_recent", SlStockSentimentNews),
	SLEG_STRUCTLIST("pressure", SlStockTraderPressure),
	SLE_VAR(StockIssuer, previous_close, SLE_INT64),
	SLE_VARNAME(StockIssuer, valuation.book_value, "book_value", SLE_INT64),
	SLE_VARNAME(StockIssuer, valuation.annual_earnings, "annual_earnings", SLE_INT64),
	SLE_VARNAME(StockIssuer, valuation.multiple, "multiple", SLE_INT32),
	SLE_VARNAME(StockIssuer, valuation.fair_equity, "fair_equity", SLE_INT64),
	SLE_VARNAME(StockIssuer, valuation.fair_value, "fair_value", SLE_INT64),
	SLE_VAR(StockIssuer, dividend_per_share, SLE_INT64),
	SLE_VARNAME(StockIssuer, dividend_record.streak, "dividend_streak", SLE_UINT8),
	/* Before #CSV_MARKET_SENTIMENT a cut or a missed dividend marked the multiple down for some quarters ("dividend_penalty_quarters", skipped). */
	SLE_VARNAME(StockIssuer, dividend_record.payout, "dividend_payout", SLE_INT32),
	SLE_VARNAME(StockIssuer, dividend_record.last_paid, "dividend_last_paid", SLE_INT64),
	SLE_VAR(StockIssuer, retained_earnings, SLE_INT64),
	SLE_VAR(StockIssuer, issued_this_year, SLE_INT64),
	SLE_VAR(StockIssuer, issue_allowance_base, SLE_INT64),
	SLE_VAR(StockIssuer, months_since_issue, SLE_UINT8),
	SLE_VAR(StockIssuer, months_since_buyback, SLE_UINT8),
	/* Before #CSV_FINANCE_DIRECTOR the volume was counted per day, as "traded_today"; that field is skipped, so such a savegame starts the month with the full volume. */
	SLEG_STRUCTLIST("traded_this_month", SlStockCompanyShares<&StockIssuer::traded_this_month>),
	SLEG_STRUCTLIST("profit_adjustments", SlStockProfitAdjustments),
	SLE_VAR(StockIssuer, fortune, SLE_INT64),
	SLEG_STRUCTLIST("daily_closes", SlStockPriceSeries<&StockIssuer::daily_closes>),
	SLEG_STRUCTLIST("monthly_closes", SlStockPriceSeries<&StockIssuer::monthly_closes>),
	SLE_VAR(StockIssuer, bid_price, SLE_INT64),
	SLE_VAR(StockIssuer, bid_weight, SLE_INT32),
};

/**
 * The stock exchange: one entry per company, indexed by #CompanyID. Savegames before
 * #CSV_STOCK_EXCHANGE lack it; the stock exchange's after_load registers every company unlisted.
 * The invariants across fields (shares adding up) are checked after loading.
 */
struct CPSMChunkHandler : ChunkHandler {
	CPSMChunkHandler() : ChunkHandler('CPSM', CH_TABLE) {}

	void Save() const override
	{
		SlTableHeader(_stock_issuer_desc);

		for (CompanyID company = CompanyID::Begin(); company < MAX_COMPANIES; ++company) {
			if (!_stock_market.HasCompany(company)) continue;
			SlSetArrayIndex(company.base());
			SlObject(&_stock_market.issuers.Get(company), _stock_issuer_desc);
		}
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_stock_issuer_desc);

		int index;
		while ((index = SlIterateArray()) != -1) {
			if (index >= MAX_COMPANIES) SlErrorCorrupt("Invalid company in CPSM");
			const CompanyID company{static_cast<CompanyID::BaseType>(index)};
			if (_stock_market.HasCompany(company)) SlErrorCorrupt("Duplicate company in CPSM");
			StockIssuer &issuer = _stock_market.issuers.Create(company);
			SlObject(&issuer, slt);
			if (issuer.founder_shares <= 0 || issuer.total_shares > STOCK_MAX_TOTAL_SHARES) SlErrorCorrupt("Invalid share counts in CPSM");
			issuer.sentiment.mood = std::clamp(issuer.sentiment.mood, BasisPoints{-STOCK_SENTIMENT_MOOD_MAX.base()}, STOCK_SENTIMENT_MOOD_MAX);
			issuer.sentiment.news = std::clamp(issuer.sentiment.news, BasisPoints{-STOCK_SENTIMENT_NEWS_MAX.base()}, STOCK_SENTIMENT_NEWS_MAX);
			if (issuer.bid_price < 0 || issuer.bid_weight < 0 || issuer.bid_weight > BASIS_POINTS_FULL) SlErrorCorrupt("Invalid bid support in CPSM");
		}
	}
};

/** Description of a retired founder. */
static const SaveLoad _retired_founder_desc[] = {
	SLE_VAR(RetiredFounder, company, SLE_UINT8),
	SLE_SSTR(RetiredFounder, company_name, SLE_STR | SLF_ALLOW_CONTROL),
	SLE_VAR(RetiredFounder, company_name_1, SLE_STRINGID),
	SLE_VAR(RetiredFounder, company_name_2, SLE_UINT32),
	SLE_SSTR(RetiredFounder, president_name, SLE_STR | SLF_ALLOW_CONTROL),
	SLE_VAR(RetiredFounder, president_name_1, SLE_STRINGID),
	SLE_VAR(RetiredFounder, president_name_2, SLE_UINT32),
	SLE_VAR(RetiredFounder, colour, SLE_UINT8),
	SLE_VAR(RetiredFounder, net_worth, SLE_INT64),
	SLE_VAR(RetiredFounder, year, SLE_INT32),
	SLE_VAR(RetiredFounder, exit, SLE_UINT8),
};

/** Founders whose companies ceased to exist, in the order they retired. Absent from older savegames: the list is empty. */
struct CPSFChunkHandler : ChunkHandler {
	CPSFChunkHandler() : ChunkHandler('CPSF', CH_TABLE) {}

	void Save() const override
	{
		SlTableHeader(_retired_founder_desc);

		int index = 0;
		for (RetiredFounder &founder : _stock_market.retired_founders) {
			SlSetArrayIndex(index++);
			SlObject(&founder, _retired_founder_desc);
		}
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_retired_founder_desc);

		while (SlIterateArray() != -1) {
			RetiredFounder &founder = _stock_market.retired_founders.emplace_back();
			SlObject(&founder, slt);
			if (to_underlying(founder.exit) >= to_underlying(FounderExit::End) || founder.colour >= COLOUR_END) SlErrorCorrupt("Invalid retired founder in CPSF");
		}
	}
};

/** One holding period of a director, while it is saved or loaded. */
struct SlDirectorHoldingEntry {
	CompanyID company = CompanyID::Invalid(); ///< The company whose shares are held.
	uint8_t months = 0; ///< Months since the director last bought them.
};

/** The holding period being saved or loaded. */
static SlDirectorHoldingEntry _sl_director_holding;

/** A director's holding periods, saved as a list of the non-zero entries. */
class SlDirectorHoldings : public DefaultSaveLoadHandler<SlDirectorHoldings, DirectorState> {
public:
	/** Fields of one entry. */
	static inline const SaveLoad description[] = {
		SLEG_VAR("company", _sl_director_holding.company, SLE_UINT8),
		SLEG_VAR("months", _sl_director_holding.months, SLE_UINT8),
	};
	static inline const SaveLoadCompatTable compat_description = {}; ///< No pre-table savegames contain this chunk.

	void Save(DirectorState *state) const override
	{
		const CompanyMonths &months = state->memory.months_held;
		SlSetStructListLength(static_cast<size_t>(std::ranges::count_if(months, [](uint8_t value) { return value != 0; })));
		for (CompanyID company = CompanyID::Begin(); company < MAX_COMPANIES; ++company) {
			if (months[company] == 0) continue;
			_sl_director_holding = {company, months[company]};
			SlObject(nullptr, this->GetDescription());
		}
	}

	void Load(DirectorState *state) const override
	{
		const size_t count = SlGetStructListLength(MAX_COMPANIES);
		for (size_t i = 0; i < count; i++) {
			_sl_director_holding = {};
			SlObject(nullptr, this->GetLoadDescription());
			if (_sl_director_holding.company >= MAX_COMPANIES) SlErrorCorrupt("Invalid holding period in CPFD");
			state->memory.months_held[_sl_director_holding.company] = _sl_director_holding.months;
		}
	}
};

/** Description of a company's finance director. */
static const SaveLoad _finance_director_desc[] = {
	SLE_VAR(DirectorState, personality, SLE_UINT8),
	SLE_VARNAME(DirectorState, memory.raid_target, "raid_target", SLE_UINT8),
	SLE_VARNAME(DirectorState, memory.months_eligible, "months_eligible", SLE_UINT8),
	SLE_VARNAME(DirectorState, memory.months_since_dividend_cut, "months_since_dividend_cut", SLE_UINT8),
	SLE_VARNAME(DirectorState, memory.months_since_defence, "months_since_defence", SLE_UINT8),
	SLEG_STRUCTLIST("months_held", SlDirectorHoldings),
	SLE_VARNAME(DirectorState, memory.months_since_borrowing, "months_since_borrowing", SLE_UINT8),
	SLE_VARNAME(DirectorState, memory.months_since_bond, "months_since_bond", SLE_UINT8),
	SLE_VARNAME(DirectorState, memory.months_since_deal, "months_since_deal", SLE_UINT8),
	SLE_VARNAME(DirectorState, memory.months_since_loan_offer, "months_since_loan_offer", SLE_UINT8),
	SLE_VARNAME(DirectorState, memory.loan_offer_to, "loan_offer_to", SLE_UINT8),
};

/**
 * The finance directors: one entry per company, indexed by #CompanyID. Savegames before
 * #CSV_FINANCE_DIRECTOR lack it; the director's after_load derives every company's personality.
 */
struct CPFDChunkHandler : ChunkHandler {
	CPFDChunkHandler() : ChunkHandler('CPFD', CH_TABLE) {}

	void Save() const override
	{
		SlTableHeader(_finance_director_desc);

		for (CompanyID company = CompanyID::Begin(); company < MAX_COMPANIES; ++company) {
			if (!_director_states.Has(company)) continue;
			SlSetArrayIndex(company.base());
			SlObject(&_director_states.Get(company), _finance_director_desc);
		}
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_finance_director_desc);

		int index;
		while ((index = SlIterateArray()) != -1) {
			if (index >= MAX_COMPANIES) SlErrorCorrupt("Invalid company in CPFD");
			const CompanyID company{static_cast<CompanyID::BaseType>(index)};
			if (_director_states.Has(company)) SlErrorCorrupt("Duplicate company in CPFD");
			DirectorState &state = _director_states.Create(company);
			SlObject(&state, slt);
			if (to_underlying(state.personality) >= DIRECTOR_PERSONALITY_COUNT) SlErrorCorrupt("Invalid personality in CPFD");
		}
	}
};

/** One bank facility of a company, while it is saved or loaded. */
struct SlBankFacilityEntry {
	uint8_t lender = UINT8_MAX; ///< The bank (#Lender).
	BankFacility facility{}; ///< The facility.
};

/** The bank facility being saved or loaded. */
static SlBankFacilityEntry _sl_bank_facility;

/** A company's facilities, one entry per bank, named by the bank. */
class SlBankFacilities : public DefaultSaveLoadHandler<SlBankFacilities, CompanyCredit> {
public:
	/** Fields of one facility. */
	static inline const SaveLoad description[] = {
		SLEG_VAR("lender", _sl_bank_facility.lender, SLE_UINT8),
		SLEG_VAR("drawn", _sl_bank_facility.facility.drawn, SLE_INT64),
		SLEG_VAR("arrears", _sl_bank_facility.facility.arrears, SLE_INT64),
		SLEG_VAR("line", _sl_bank_facility.facility.line, SLE_INT64),
		SLEG_VAR("review_months", _sl_bank_facility.facility.review_months, SLE_UINT8),
		SLEG_VAR("due", _sl_bank_facility.facility.due, SLE_INT64),
		SLEG_VAR("due_months", _sl_bank_facility.facility.due_months, SLE_UINT8),
		SLEG_VAR("called", _sl_bank_facility.facility.called, SLE_BOOL),
		SLEG_VAR("balance_days", _sl_bank_facility.facility.balance_days, SLE_INT64),
		SLEG_VAR("rate", _sl_bank_facility.facility.rate, SLE_INT32),
	};
	static inline const SaveLoadCompatTable compat_description = {}; ///< No pre-table savegames contain this chunk.

	void Save(CompanyCredit *credit) const override
	{
		SlSetStructListLength(credit->facilities.size());
		for (size_t i = 0; i < credit->facilities.size(); i++) {
			_sl_bank_facility = {static_cast<uint8_t>(i), credit->facilities[i]};
			SlObject(nullptr, this->GetDescription());
		}
	}

	void Load(CompanyCredit *credit) const override
	{
		const size_t count = SlGetStructListLength(UINT8_MAX);
		for (size_t i = 0; i < count; i++) {
			_sl_bank_facility = {};
			SlObject(nullptr, this->GetLoadDescription());
			if (_sl_bank_facility.lender >= LENDER_COUNT) SlErrorCorrupt("Invalid bank in CPBK");
			credit->facilities[_sl_bank_facility.lender] = _sl_bank_facility.facility;
		}
	}
};

/** One quarter of a company's interest record, while it is saved or loaded. */
static Money _sl_bank_interest;

/** A company's interest per quarter, saved as a list so the number of quarters kept may change. */
class SlBankInterest : public DefaultSaveLoadHandler<SlBankInterest, CompanyCredit> {
public:
	/** Fields of one quarter. */
	static inline const SaveLoad description[] = {
		SLEG_VAR("amount", _sl_bank_interest, SLE_INT64),
	};
	static inline const SaveLoadCompatTable compat_description = {}; ///< No pre-table savegames contain this chunk.

	void Save(CompanyCredit *credit) const override
	{
		SlSetStructListLength(credit->interest_paid.size());
		for (Money amount : credit->interest_paid) {
			_sl_bank_interest = amount;
			SlObject(nullptr, this->GetDescription());
		}
	}

	void Load(CompanyCredit *credit) const override
	{
		const size_t count = SlGetStructListLength(UINT8_MAX);
		for (size_t i = 0; i < count; i++) {
			_sl_bank_interest = 0;
			SlObject(nullptr, this->GetLoadDescription());
			/* Quarters beyond the history this build keeps are dropped. */
			if (i < credit->interest_paid.size()) credit->interest_paid[i] = _sl_bank_interest;
		}
	}
};

/** One component of a company's last credit review, while it is saved or loaded. */
struct SlCreditComponentEntry {
	int64_t value = 0; ///< The measure.
	int16_t points = 0; ///< The points.
	CreditMeasure measure = CreditMeasure::Measured; ///< Whether it was measured; savegames from before the M2 review lack it (Measured, as they were shown).
};

/** The component being saved or loaded. */
static SlCreditComponentEntry _sl_credit_component;

/** The components of a company's last credit review, in #CreditComponent order. */
class SlCreditComponents : public DefaultSaveLoadHandler<SlCreditComponents, CompanyCredit> {
public:
	/** Fields of one component. */
	static inline const SaveLoad description[] = {
		SLEG_VAR("value", _sl_credit_component.value, SLE_INT64),
		SLEG_VAR("points", _sl_credit_component.points, SLE_INT16),
		SLEG_VAR("measure", _sl_credit_component.measure, SLE_UINT8),
	};
	static inline const SaveLoadCompatTable compat_description = {}; ///< No pre-table savegames contain this chunk.

	void Save(CompanyCredit *credit) const override
	{
		SlSetStructListLength(CREDIT_COMPONENT_COUNT);
		for (size_t i = 0; i < CREDIT_COMPONENT_COUNT; i++) {
			_sl_credit_component = {credit->record.values[i], credit->record.points[i], credit->record.measures[i]};
			SlObject(nullptr, this->GetDescription());
		}
	}

	void Load(CompanyCredit *credit) const override
	{
		const size_t count = SlGetStructListLength(UINT8_MAX);
		for (size_t i = 0; i < count; i++) {
			_sl_credit_component = {};
			SlObject(nullptr, this->GetLoadDescription());
			if (i >= CREDIT_COMPONENT_COUNT) continue;
			if (to_underlying(_sl_credit_component.measure) >= to_underlying(CreditMeasure::End)) SlErrorCorrupt("Invalid credit measure");
			credit->record.values[i] = _sl_credit_component.value;
			credit->record.points[i] = _sl_credit_component.points;
			credit->record.measures[i] = _sl_credit_component.measure;
		}
	}
};

/** Description of a company's credit: its facilities, interest record and rating. */
static const SaveLoad _bank_company_desc[] = {
	SLEG_STRUCTLIST("facilities", SlBankFacilities),
	SLE_VAR(CompanyCredit, overdraft_balance_days, SLE_INT64),
	SLEG_STRUCTLIST("interest_paid", SlBankInterest),
	SLE_VARNAME(CompanyCredit, record.grade, "grade", SLE_UINT8),
	SLE_VARNAME(CompanyCredit, record.score, "score", SLE_INT16),
	SLEG_STRUCTLIST("components", SlCreditComponents),
	SLE_VARNAME(CompanyCredit, record.reviewed, "reviewed", SLE_INT32),
	SLE_VARNAME(CompanyCredit, record.months_since_arrears, "months_since_arrears", SLE_UINT8),
	SLE_VARNAME(CompanyCredit, record.arrears_months, "arrears_months", SLE_UINT8),
	SLE_VARNAME(CompanyCredit, record.arrears_since, "arrears_since", SLE_INT32),
	SLE_VARNAME(CompanyCredit, record.in_arrears, "in_arrears", SLE_BOOL),
	SLE_VARNAME(CompanyCredit, record.court, "court", SLE_UINT8),
	SLE_VARNAME(CompanyCredit, record.grade_ceiling, "grade_ceiling", SLE_UINT8),
};

/**
 * The banks: one entry per company, indexed by #CompanyID. Savegames before #CSV_BANKING lack it;
 * the banks' after_load keeps every company's loan as its Crown loan and rates it.
 */
struct CPBKChunkHandler : ChunkHandler {
	CPBKChunkHandler() : ChunkHandler('CPBK', CH_TABLE) {}

	void Save() const override
	{
		SlTableHeader(_bank_company_desc);

		for (CompanyID company = CompanyID::Begin(); company < MAX_COMPANIES; ++company) {
			if (!_credit_market.HasCompany(company)) continue;
			SlSetArrayIndex(company.base());
			SlObject(&_credit_market.companies.Get(company), _bank_company_desc);
		}
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_bank_company_desc);

		int index;
		while ((index = SlIterateArray()) != -1) {
			if (index >= MAX_COMPANIES) SlErrorCorrupt("Invalid company in CPBK");
			const CompanyID company{static_cast<CompanyID::BaseType>(index)};
			if (_credit_market.HasCompany(company)) SlErrorCorrupt("Duplicate company in CPBK");
			CompanyCredit &credit = _credit_market.companies.Create(company);
			SlObject(&credit, slt);
			if (to_underlying(credit.record.grade) >= CREDIT_GRADE_COUNT) SlErrorCorrupt("Invalid credit grade in CPBK");
			if (to_underlying(credit.record.court) >= to_underlying(CourtRestriction::End) || to_underlying(credit.record.grade_ceiling) > CREDIT_GRADE_COUNT) SlErrorCorrupt("Invalid court order in CPBK");
		}
	}
};

/** Description of the debt market's counters: the number of the next bond, loan, offer, lien and auction (numbers are never reused). */
static const SaveLoad _debt_market_desc[] = {
	SLEG_VAR("next_bond", _debt_market.bonds.next_id, SLE_UINT32),
	SLEG_VAR("next_loan", _debt_market.loans.next_id, SLE_UINT32),
	SLEG_VAR("next_offer", _debt_market.offers.next_id, SLE_UINT32),
	SLEG_VAR("next_lien", _debt_market.liens.next_id, SLE_UINT32),
	SLEG_VAR("next_auction", _debt_market.auctions.next_id, SLE_UINT32),
	SLEG_VAR("next_restructured", _debt_market.restructured.next_id, SLE_UINT32),
};

/**
 * The debt market's counters, one entry. Savegames before #CSV_DEBT_INSTRUMENTS lack it, and every
 * list of the debt market with it: the counters keep their first values.
 */
struct CPDMChunkHandler : ChunkHandler {
	CPDMChunkHandler() : ChunkHandler('CPDM', CH_TABLE) {}

	void Save() const override
	{
		SlTableHeader(_debt_market_desc);
		SlSetArrayIndex(0);
		SlGlobList(_debt_market_desc);
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_debt_market_desc);
		if (SlIterateArray() == -1) SlErrorCorrupt("Missing CPDM entry");
		SlGlobList(slt);
		if (SlIterateArray() != -1) SlErrorCorrupt("Too many CPDM entries");
		for (uint32_t next : {_debt_market.bonds.next_id, _debt_market.loans.next_id, _debt_market.offers.next_id, _debt_market.liens.next_id, _debt_market.auctions.next_id, _debt_market.restructured.next_id}) {
			if (next < DEBT_FIRST_ID) SlErrorCorrupt("Invalid counter in CPDM");
		}
	}
};

/**
 * Save the entries of a list of the debt market, numbered in order.
 * @tparam T The type of an entry.
 * @param list The list.
 * @param desc The description of an entry.
 */
template <typename T>
static void SaveDebtList(std::vector<T> &list, std::span<const SaveLoad> desc)
{
	SlTableHeader(desc);
	int index = 0;
	for (T &entry : list) {
		SlSetArrayIndex(index++);
		SlObject(&entry, desc);
	}
}

/** Description of a bond. */
static const SaveLoad _bond_desc[] = {
	SLE_VAR(Bond, id, SLE_UINT32),
	SLE_VAR(Bond, issuer, SLE_UINT8),
	SLE_VAR(Bond, face, SLE_INT64),
	SLE_VAR(Bond, coupon, SLE_INT32),
	SLE_VAR(Bond, term_years, SLE_UINT8),
	SLE_VAR(Bond, issued, SLE_INT32),
	SLE_VAR(Bond, accrual_start, SLE_INT32),
	SLE_VAR(Bond, period_start, SLE_INT32),
	SLE_VAR(Bond, next_coupon, SLE_INT32),
	SLE_VAR(Bond, maturity, SLE_INT32),
	SLE_VAR(Bond, coupons_overdue, SLE_INT64),
	SLE_VAR(Bond, principal_overdue, SLE_INT64),
};

/** Every bond outstanding. Absent from older savegames: there are none. */
struct CPBOChunkHandler : ChunkHandler {
	CPBOChunkHandler() : ChunkHandler('CPBO', CH_TABLE) {}

	void Save() const override
	{
		SaveDebtList(_debt_market.bonds.bonds, _bond_desc);
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_bond_desc);
		while (SlIterateArray() != -1) {
			Bond &bond = _debt_market.bonds.bonds.emplace_back();
			SlObject(&bond, slt);
			if (bond.id < DEBT_FIRST_ID || bond.issuer >= MAX_COMPANIES) SlErrorCorrupt("Invalid bond in CPBO");
		}
	}
};

/** Description of a loan between companies. */
static const SaveLoad _company_loan_desc[] = {
	SLE_VAR(CompanyLoan, id, SLE_UINT32),
	SLE_VAR(CompanyLoan, lender, SLE_UINT8),
	SLE_VAR(CompanyLoan, borrower, SLE_UINT8),
	SLE_VAR(CompanyLoan, principal, SLE_INT64),
	SLE_VAR(CompanyLoan, arrears, SLE_INT64),
	SLE_VAR(CompanyLoan, rate, SLE_INT32),
	SLE_VAR(CompanyLoan, start, SLE_INT32),
	SLE_VAR(CompanyLoan, maturity, SLE_INT32),
	SLE_VAR(CompanyLoan, balance_days, SLE_INT64),
	SLE_VAR(CompanyLoan, arrears_months, SLE_UINT8),
	SLE_VAR(CompanyLoan, keep_collateral, SLE_BOOL),
};

/** Every loan between companies. Absent from older savegames: there are none. */
struct CPCOChunkHandler : ChunkHandler {
	CPCOChunkHandler() : ChunkHandler('CPCO', CH_TABLE) {}

	void Save() const override
	{
		SaveDebtList(_debt_market.loans.loans, _company_loan_desc);
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_company_loan_desc);
		while (SlIterateArray() != -1) {
			CompanyLoan &loan = _debt_market.loans.loans.emplace_back();
			SlObject(&loan, slt);
			/* A lender of CompanyID::Invalid() is the public, which bought the loan when its lender ceased to exist. */
			if (loan.id < DEBT_FIRST_ID || (loan.lender >= MAX_COMPANIES && !loan.IsHeldByPublic()) || loan.borrower >= MAX_COMPANIES) SlErrorCorrupt("Invalid loan in CPCO");
		}
	}
};

/** An open offer or request of a loan between companies. */
using LoanOffer = Offer<LoanProposal>;

/** Description of an open offer or request of a loan between companies. */
static const SaveLoad _loan_offer_desc[] = {
	SLE_VAR(LoanOffer, id, SLE_UINT32),
	SLE_VAR(LoanOffer, from, SLE_UINT8),
	SLE_VAR(LoanOffer, to, SLE_UINT8),
	SLE_VAR(LoanOffer, made, SLE_INT32),
	SLE_VAR(LoanOffer, expires, SLE_INT32),
	SLE_VARNAME(LoanOffer, payload.by_lender, "by_lender", SLE_BOOL),
	SLE_VARNAME(LoanOffer, payload.terms.principal, "principal", SLE_INT64),
	SLE_VARNAME(LoanOffer, payload.terms.rate, "rate", SLE_INT32),
	SLE_VARNAME(LoanOffer, payload.terms.term_months, "term_months", SLE_UINT16),
	SLE_VARNAME(LoanOffer, payload.terms.security.kind, "security_kind", SLE_UINT8),
	SLE_VARNAME(LoanOffer, payload.terms.security.issuer, "security_issuer", SLE_UINT8),
	SLE_VARNAME(LoanOffer, payload.terms.security.quantity, "security_quantity", SLE_INT64),
	SLE_VARNAME(LoanOffer, payload.terms.keep_collateral, "keep_collateral", SLE_BOOL),
	SLE_VARNAME(LoanOffer, payload.borrower_grade, "borrower_grade", SLE_UINT8),
};

/** The open offers and requests of loans between companies. Absent from older savegames: there are none. */
struct CPLOChunkHandler : ChunkHandler {
	CPLOChunkHandler() : ChunkHandler('CPLO', CH_TABLE) {}

	void Save() const override
	{
		SaveDebtList(_debt_market.offers.offers, _loan_offer_desc);
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_loan_offer_desc);
		while (SlIterateArray() != -1) {
			LoanOffer &offer = _debt_market.offers.offers.emplace_back();
			SlObject(&offer, slt);
			const AssetRef &security = offer.payload.terms.security;
			if (offer.id < DEBT_FIRST_ID || offer.from >= MAX_COMPANIES || offer.to >= MAX_COMPANIES || to_underlying(security.kind) > to_underlying(AssetKind::End)) SlErrorCorrupt("Invalid offer in CPLO");
			if (to_underlying(offer.payload.borrower_grade) > CREDIT_GRADE_COUNT) SlErrorCorrupt("Invalid grade in CPLO");
		}
	}
};

/** Description of a lien. */
static const SaveLoad _lien_desc[] = {
	SLE_VAR(Lien, id, SLE_UINT32),
	SLE_VAR(Lien, owner, SLE_UINT8),
	SLE_VARNAME(Lien, creditor.kind, "creditor_kind", SLE_UINT8),
	SLE_VARNAME(Lien, creditor.lender, "creditor_lender", SLE_UINT8),
	SLE_VARNAME(Lien, creditor.company, "creditor_company", SLE_UINT8),
	SLE_VARNAME(Lien, debt.kind, "debt_kind", SLE_UINT8),
	SLE_VARNAME(Lien, debt.debtor, "debt_debtor", SLE_UINT8),
	SLE_VARNAME(Lien, debt.lender, "debt_lender", SLE_UINT8),
	SLE_VARNAME(Lien, debt.id, "debt_id", SLE_UINT32),
	SLE_VARNAME(Lien, asset.kind, "asset_kind", SLE_UINT8),
	SLE_VARNAME(Lien, asset.issuer, "asset_issuer", SLE_UINT8),
	SLE_VARNAME(Lien, asset.quantity, "asset_quantity", SLE_INT64),
	SLE_VAR(Lien, state, SLE_UINT8),
	SLE_VAR(Lien, since, SLE_INT32),
	SLE_VAR(Lien, auction, SLE_UINT32),
};

/** Every lien. Absent from older savegames: there are none. */
struct CPLIChunkHandler : ChunkHandler {
	CPLIChunkHandler() : ChunkHandler('CPLI', CH_TABLE) {}

	void Save() const override
	{
		SaveDebtList(_debt_market.liens.liens, _lien_desc);
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_lien_desc);
		while (SlIterateArray() != -1) {
			Lien &lien = _debt_market.liens.liens.emplace_back();
			SlObject(&lien, slt);
			const bool valid_kinds = to_underlying(lien.creditor.kind) < to_underlying(CreditorKind::End) && to_underlying(lien.debt.kind) < to_underlying(DebtKind::End) &&
					to_underlying(lien.asset.kind) < to_underlying(AssetKind::End) && to_underlying(lien.state) < to_underlying(LienState::End);
			if (lien.id < DEBT_FIRST_ID || lien.owner >= MAX_COMPANIES || !valid_kinds) SlErrorCorrupt("Invalid lien in CPLI");
		}
	}
};

/** The claim of an auction being saved or loaded. */
static AuctionClaim _sl_auction_claim;

/** The claims of an auction, in the order they are paid. */
class SlAuctionClaims : public DefaultSaveLoadHandler<SlAuctionClaims, Auction> {
public:
	/** Fields of one claim. */
	static inline const SaveLoad description[] = {
		SLEG_VAR("debt_kind", _sl_auction_claim.debt.kind, SLE_UINT8),
		SLEG_VAR("debt_debtor", _sl_auction_claim.debt.debtor, SLE_UINT8),
		SLEG_VAR("debt_lender", _sl_auction_claim.debt.lender, SLE_UINT8),
		SLEG_VAR("debt_id", _sl_auction_claim.debt.id, SLE_UINT32),
		SLEG_VAR("creditor_kind", _sl_auction_claim.creditor.kind, SLE_UINT8),
		SLEG_VAR("creditor_lender", _sl_auction_claim.creditor.lender, SLE_UINT8),
		SLEG_VAR("creditor_company", _sl_auction_claim.creditor.company, SLE_UINT8),
	};
	static inline const SaveLoadCompatTable compat_description = {}; ///< No pre-table savegames contain this chunk.

	void Save(Auction *auction) const override
	{
		SlSetStructListLength(auction->claims.size());
		for (const AuctionClaim &claim : auction->claims) {
			_sl_auction_claim = claim;
			SlObject(nullptr, this->GetDescription());
		}
	}

	void Load(Auction *auction) const override
	{
		const size_t count = SlGetStructListLength(UINT8_MAX);
		for (size_t i = 0; i < count; i++) {
			_sl_auction_claim = {};
			SlObject(nullptr, this->GetLoadDescription());
			if (to_underlying(_sl_auction_claim.debt.kind) >= to_underlying(DebtKind::End) || to_underlying(_sl_auction_claim.creditor.kind) >= to_underlying(CreditorKind::End)) SlErrorCorrupt("Invalid claim in CPAU");
			auction->claims.push_back(_sl_auction_claim);
		}
	}
};

/** The bid of an auction being saved or loaded. */
static AuctionBid _sl_auction_bid;

/** The sealed bids of an auction, in the order they were placed. */
class SlAuctionBids : public DefaultSaveLoadHandler<SlAuctionBids, Auction> {
public:
	/** Fields of one bid. */
	static inline const SaveLoad description[] = {
		SLEG_VAR("bidder", _sl_auction_bid.bidder, SLE_UINT8),
		SLEG_VAR("amount", _sl_auction_bid.amount, SLE_INT64),
		SLEG_VAR("placed", _sl_auction_bid.placed, SLE_INT32),
	};
	static inline const SaveLoadCompatTable compat_description = {}; ///< No pre-table savegames contain this chunk.

	void Save(Auction *auction) const override
	{
		SlSetStructListLength(auction->bids.size());
		for (const AuctionBid &bid : auction->bids) {
			_sl_auction_bid = bid;
			SlObject(nullptr, this->GetDescription());
		}
	}

	void Load(Auction *auction) const override
	{
		const size_t count = SlGetStructListLength(MAX_COMPANIES);
		for (size_t i = 0; i < count; i++) {
			_sl_auction_bid = {};
			SlObject(nullptr, this->GetLoadDescription());
			if (_sl_auction_bid.bidder >= MAX_COMPANIES) SlErrorCorrupt("Invalid bid in CPAU");
			auction->bids.push_back(_sl_auction_bid);
		}
	}
};

/** Description of an auction. */
static const SaveLoad _auction_desc[] = {
	SLE_VAR(Auction, id, SLE_UINT32),
	SLE_VAR(Auction, reason, SLE_UINT8),
	SLE_VARNAME(Auction, asset.kind, "asset_kind", SLE_UINT8),
	SLE_VARNAME(Auction, asset.issuer, "asset_issuer", SLE_UINT8),
	SLE_VARNAME(Auction, asset.quantity, "asset_quantity", SLE_INT64),
	SLE_VAR(Auction, seller, SLE_UINT8),
	SLE_VAR(Auction, lien, SLE_UINT32),
	SLE_VAR(Auction, reserve, SLE_INT64),
	SLE_VAR(Auction, opened, SLE_INT32),
	SLE_VAR(Auction, closes, SLE_INT32),
	SLEG_STRUCTLIST("claims", SlAuctionClaims),
	SLEG_STRUCTLIST("bids", SlAuctionBids),
};

/** Every open auction. Absent from older savegames: there are none. */
struct CPAUChunkHandler : ChunkHandler {
	CPAUChunkHandler() : ChunkHandler('CPAU', CH_TABLE) {}

	void Save() const override
	{
		SaveDebtList(_debt_market.auctions.auctions, _auction_desc);
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_auction_desc);
		while (SlIterateArray() != -1) {
			Auction &auction = _debt_market.auctions.auctions.emplace_back();
			SlObject(&auction, slt);
			if (auction.id < DEBT_FIRST_ID || auction.seller >= MAX_COMPANIES || to_underlying(auction.reason) >= to_underlying(AuctionReason::End) ||
					to_underlying(auction.asset.kind) >= to_underlying(AssetKind::End)) {
				SlErrorCorrupt("Invalid auction in CPAU");
			}
		}
	}
};

/** The share of a restructured loan being saved or loaded. */
static RestructuredShare _sl_restructured_share;

/** The creditors' shares of a restructured loan, in their order. */
class SlRestructuredShares : public DefaultSaveLoadHandler<SlRestructuredShares, RestructuredLoan> {
public:
	/** Fields of one share. */
	static inline const SaveLoad description[] = {
		SLEG_VAR("creditor_kind", _sl_restructured_share.creditor.kind, SLE_UINT8),
		SLEG_VAR("creditor_lender", _sl_restructured_share.creditor.lender, SLE_UINT8),
		SLEG_VAR("creditor_company", _sl_restructured_share.creditor.company, SLE_UINT8),
		SLEG_VAR("seniority", _sl_restructured_share.seniority, SLE_UINT8),
		SLEG_VAR("principal", _sl_restructured_share.principal, SLE_INT64),
		SLEG_VAR("arrears", _sl_restructured_share.arrears, SLE_INT64),
	};
	static inline const SaveLoadCompatTable compat_description = {}; ///< No pre-table savegames contain this chunk.

	void Save(RestructuredLoan *loan) const override
	{
		SlSetStructListLength(loan->shares.size());
		for (const RestructuredShare &share : loan->shares) {
			_sl_restructured_share = share;
			SlObject(nullptr, this->GetDescription());
		}
	}

	void Load(RestructuredLoan *loan) const override
	{
		const size_t count = SlGetStructListLength(UINT16_MAX);
		for (size_t i = 0; i < count; i++) {
			_sl_restructured_share = {};
			SlObject(nullptr, this->GetLoadDescription());
			if (to_underlying(_sl_restructured_share.creditor.kind) >= to_underlying(CreditorKind::End) || to_underlying(_sl_restructured_share.seniority) >= to_underlying(DebtSeniority::End)) SlErrorCorrupt("Invalid share in CPRL");
			loan->shares.push_back(_sl_restructured_share);
		}
	}
};

/** Description of a restructured loan. */
static const SaveLoad _restructured_loan_desc[] = {
	SLE_VAR(RestructuredLoan, id, SLE_UINT32),
	SLE_VAR(RestructuredLoan, debtor, SLE_UINT8),
	SLE_VAR(RestructuredLoan, start, SLE_INT32),
	SLE_VAR(RestructuredLoan, first_payment, SLE_INT32),
	SLE_VAR(RestructuredLoan, maturity, SLE_INT32),
	SLE_VAR(RestructuredLoan, rate, SLE_INT32),
	SLE_VAR(RestructuredLoan, arrears_months, SLE_UINT8),
	SLEG_STRUCTLIST("shares", SlRestructuredShares),
};

/** Every term loan a restructuring left. Absent from savegames before #CSV_INSOLVENCY: there are none. */
struct CPRLChunkHandler : ChunkHandler {
	CPRLChunkHandler() : ChunkHandler('CPRL', CH_TABLE) {}

	void Save() const override
	{
		SaveDebtList(_debt_market.restructured.loans, _restructured_loan_desc);
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_restructured_loan_desc);
		while (SlIterateArray() != -1) {
			RestructuredLoan &loan = _debt_market.restructured.loans.emplace_back();
			SlObject(&loan, slt);
			if (loan.id < DEBT_FIRST_ID || loan.debtor >= MAX_COMPANIES) SlErrorCorrupt("Invalid restructured loan in CPRL");
		}
	}
};

/** Description of a company's standing with the insolvency court. */
static const SaveLoad _insolvency_record_desc[] = {
	SLE_VAR(InsolvencyRecord, stage, SLE_UINT8),
	SLE_VAR(InsolvencyRecord, phase, SLE_UINT8),
	SLE_VAR(InsolvencyRecord, voluntary, SLE_BOOL),
	SLE_VAR(InsolvencyRecord, opened, SLE_INT32),
	SLE_VAR(InsolvencyRecord, deadline, SLE_INT32),
	SLE_VAR(InsolvencyRecord, probation_until, SLE_INT32),
	SLE_VAR(InsolvencyRecord, restructured, SLE_INT32),
	SLE_VAR(InsolvencyRecord, sale_price, SLE_INT64),
	SLE_VAR(InsolvencyRecord, max_loan_before, SLE_INT64),
	SLE_VAR(InsolvencyRecord, max_loan_frozen, SLE_BOOL),
	SLE_VARNAME(InsolvencyRecord, founder_dividends[0], "founder_dividends_0", SLE_INT64),
	SLE_VARNAME(InsolvencyRecord, founder_dividends[1], "founder_dividends_1", SLE_INT64),
	SLE_VARNAME(InsolvencyRecord, founder_dividends[2], "founder_dividends_2", SLE_INT64),
	SLE_VARNAME(InsolvencyRecord, founder_dividends[3], "founder_dividends_3", SLE_INT64),
	SLE_VAR(InsolvencyRecord, clawed_back, SLE_INT64),
};
static_assert(INSOLVENCY_CLAWBACK_QUARTERS == 4, "save every quarter of the founders' dividends");

/**
 * The insolvency court: one entry per company, indexed by #CompanyID. Savegames before #CSV_INSOLVENCY
 * lack it: every company is in no proceedings and was never restructured.
 */
struct CPINChunkHandler : ChunkHandler {
	CPINChunkHandler() : ChunkHandler('CPIN', CH_TABLE) {}

	void Save() const override
	{
		SlTableHeader(_insolvency_record_desc);
		for (CompanyID company = CompanyID::Begin(); company < MAX_COMPANIES; ++company) {
			if (!_insolvency_court.HasCompany(company)) continue;
			SlSetArrayIndex(company.base());
			SlObject(&_insolvency_court.records.Get(company), _insolvency_record_desc);
		}
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_insolvency_record_desc);
		int index;
		while ((index = SlIterateArray()) != -1) {
			if (index >= MAX_COMPANIES) SlErrorCorrupt("Invalid company in CPIN");
			const CompanyID company{static_cast<CompanyID::BaseType>(index)};
			if (_insolvency_court.HasCompany(company)) SlErrorCorrupt("Duplicate company in CPIN");
			InsolvencyRecord &record = _insolvency_court.records.Create(company);
			SlObject(&record, slt);
			if (to_underlying(record.stage) >= to_underlying(InsolvencyStage::End) || to_underlying(record.phase) >= to_underlying(LiquidationPhase::End)) SlErrorCorrupt("Invalid stage in CPIN");
		}
	}
};

/** Description of the tender book's counter: the number of the next offer (numbers are never reused). */
static const SaveLoad _tender_book_desc[] = {
	SLEG_VAR("next_offer", _tender_book.next_id, SLE_UINT32),
};

/** The tender book's counter, one entry. Savegames before #CSV_TENDER_OFFERS lack it, and every offer with it. */
struct CPTBChunkHandler : ChunkHandler {
	CPTBChunkHandler() : ChunkHandler('CPTB', CH_TABLE) {}

	void Save() const override
	{
		SlTableHeader(_tender_book_desc);
		SlSetArrayIndex(0);
		SlGlobList(_tender_book_desc);
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_tender_book_desc);
		if (SlIterateArray() == -1) SlErrorCorrupt("Missing CPTB entry");
		SlGlobList(slt);
		if (SlIterateArray() != -1) SlErrorCorrupt("Too many CPTB entries");
		if (_tender_book.next_id < 1) SlErrorCorrupt("Invalid counter in CPTB");
	}
};

/** The shares each company tendered to an offer, saved as a list of the non-zero entries. */
class SlTenderShares : public DefaultSaveLoadHandler<SlTenderShares, TenderOffer> {
public:
	/** Fields of one entry. */
	static inline const SaveLoad description[] = {
		SLEG_VAR("company", _sl_stock_shares.company, SLE_UINT8),
		SLEG_VAR("shares", _sl_stock_shares.shares, SLE_INT64),
	};
	static inline const SaveLoadCompatTable compat_description = {}; ///< No pre-table savegames contain this chunk.

	void Save(TenderOffer *offer) const override
	{
		SlSetStructListLength(static_cast<size_t>(std::ranges::count_if(offer->tendered, [](ShareCount count) { return count != 0; })));
		for (CompanyID company = CompanyID::Begin(); company < MAX_COMPANIES; ++company) {
			if (offer->tendered[company] == 0) continue;
			_sl_stock_shares = {company, offer->tendered[company]};
			SlObject(nullptr, this->GetDescription());
		}
	}

	void Load(TenderOffer *offer) const override
	{
		const size_t count = SlGetStructListLength(MAX_COMPANIES);
		for (size_t i = 0; i < count; i++) {
			_sl_stock_shares = {};
			SlObject(nullptr, this->GetLoadDescription());
			if (_sl_stock_shares.company >= MAX_COMPANIES || _sl_stock_shares.shares < 0) SlErrorCorrupt("Invalid tender in CPTO");
			offer->tendered[_sl_stock_shares.company] = _sl_stock_shares.shares;
		}
	}
};

/** Description of a tender offer. */
static const SaveLoad _tender_offer_desc[] = {
	SLE_VAR(TenderOffer, id, SLE_UINT32),
	SLE_VAR(TenderOffer, bidder, SLE_UINT8),
	SLE_VAR(TenderOffer, target, SLE_UINT8),
	SLE_VAR(TenderOffer, price, SLE_INT64),
	SLE_VAR(TenderOffer, sought, SLE_INT64),
	SLE_VAR(TenderOffer, condition, SLE_INT32),
	SLE_VAR(TenderOffer, launched, SLE_INT32),
	SLE_VAR(TenderOffer, closes, SLE_INT32),
	SLE_VAR(TenderOffer, escrow, SLE_INT64),
	SLE_VAR(TenderOffer, lender, SLE_UINT8),
	SLE_VAR(TenderOffer, borrowed, SLE_INT64),
	SLE_VAR(TenderOffer, collateral, SLE_INT64),
	SLE_VAR(TenderOffer, raises, SLE_UINT8),
	SLEG_STRUCTLIST("tendered", SlTenderShares),
};

/** Every open tender offer, in the order of their numbers. Absent from savegames before #CSV_TENDER_OFFERS: there are none. */
struct CPTOChunkHandler : ChunkHandler {
	CPTOChunkHandler() : ChunkHandler('CPTO', CH_TABLE) {}

	void Save() const override
	{
		SaveDebtList(_tender_book.offers, _tender_offer_desc);
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_tender_offer_desc);
		while (SlIterateArray() != -1) {
			TenderOffer &offer = _tender_book.offers.emplace_back();
			SlObject(&offer, slt);
			if (offer.id < 1 || offer.bidder >= MAX_COMPANIES || offer.target >= MAX_COMPANIES || (offer.lender != Lender::End && to_underlying(offer.lender) >= LENDER_COUNT)) {
				SlErrorCorrupt("Invalid offer in CPTO");
			}
		}
	}
};

/** Description of a failed bidder waiting. */
static const SaveLoad _tender_cooldown_desc[] = {
	SLE_VAR(TenderCooldown, bidder, SLE_UINT8),
	SLE_VAR(TenderCooldown, target, SLE_UINT8),
	SLE_VAR(TenderCooldown, until, SLE_INT32),
};

/** The failed bidders waiting before they may bid for the same company again. Absent from savegames before #CSV_TENDER_OFFERS: nobody waits. */
struct CPTCChunkHandler : ChunkHandler {
	CPTCChunkHandler() : ChunkHandler('CPTC', CH_TABLE) {}

	void Save() const override
	{
		SaveDebtList(_tender_book.cooldowns, _tender_cooldown_desc);
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_tender_cooldown_desc);
		while (SlIterateArray() != -1) {
			TenderCooldown &cooldown = _tender_book.cooldowns.emplace_back();
			SlObject(&cooldown, slt);
			if (cooldown.bidder >= MAX_COMPANIES || cooldown.target >= MAX_COMPANIES) SlErrorCorrupt("Invalid cooldown in CPTC");
		}
	}
};

/** The revealed bids of a closed auction, as a list. */
class SlAuctionResultBids : public DefaultSaveLoadHandler<SlAuctionResultBids, AuctionResult> {
public:
	/** Fields of one bid. */
	static inline const SaveLoad description[] = {
		SLEG_VAR("bidder", _sl_auction_bid.bidder, SLE_UINT8),
		SLEG_VAR("amount", _sl_auction_bid.amount, SLE_INT64),
		SLEG_VAR("placed", _sl_auction_bid.placed, SLE_INT32),
	};
	static inline const SaveLoadCompatTable compat_description = {}; ///< No pre-table savegames contain this chunk.

	void Save(AuctionResult *result) const override
	{
		SlSetStructListLength(result->bids.size());
		for (const AuctionBid &bid : result->bids) {
			_sl_auction_bid = bid;
			SlObject(nullptr, this->GetDescription());
		}
	}

	void Load(AuctionResult *result) const override
	{
		const size_t count = SlGetStructListLength(MAX_COMPANIES);
		for (size_t i = 0; i < count; i++) {
			_sl_auction_bid = {};
			SlObject(nullptr, this->GetLoadDescription());
			if (_sl_auction_bid.bidder >= MAX_COMPANIES) SlErrorCorrupt("Invalid bid in CPAR");
			result->bids.push_back(_sl_auction_bid);
		}
	}
};

/** Description of a closed auction in the record of recent auctions. */
static const SaveLoad _auction_result_desc[] = {
	SLE_VAR(AuctionResult, id, SLE_UINT32),
	SLE_VAR(AuctionResult, reason, SLE_UINT8),
	SLE_VARNAME(AuctionResult, asset.kind, "asset_kind", SLE_UINT8),
	SLE_VARNAME(AuctionResult, asset.issuer, "asset_issuer", SLE_UINT8),
	SLE_VARNAME(AuctionResult, asset.quantity, "asset_quantity", SLE_INT64),
	SLE_VAR(AuctionResult, seller, SLE_UINT8),
	SLE_VAR(AuctionResult, reserve, SLE_INT64),
	SLE_VAR(AuctionResult, closed, SLE_INT32),
	SLE_VAR(AuctionResult, winner, SLE_UINT8),
	SLE_VAR(AuctionResult, price, SLE_INT64),
	SLE_VAR(AuctionResult, cancelled, SLE_BOOL),
	SLEG_STRUCTLIST("bids", SlAuctionResultBids),
};

/** The record of recent auctions: how the last ones closed. Absent from older savegames: the record starts empty. */
struct CPARChunkHandler : ChunkHandler {
	CPARChunkHandler() : ChunkHandler('CPAR', CH_TABLE) {}

	void Save() const override
	{
		SaveDebtList(_debt_market.auctions.results, _auction_result_desc);
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_auction_result_desc);
		while (SlIterateArray() != -1) {
			AuctionResult &result = _debt_market.auctions.results.emplace_back();
			SlObject(&result, slt);
			const bool seller_ok = result.seller == CompanyID::Invalid() || result.seller < MAX_COMPANIES;
			const bool winner_ok = result.winner == CompanyID::Invalid() || result.winner < MAX_COMPANIES;
			if (!seller_ok || !winner_ok || to_underlying(result.reason) >= to_underlying(AuctionReason::End) || _debt_market.auctions.results.size() > AUCTION_RESULTS_KEPT) {
				SlErrorCorrupt("Invalid result in CPAR");
			}
		}
	}
};

/** Description of the end of an offer in the record of recent takeovers. */
static const SaveLoad _tender_result_desc[] = {
	SLE_VAR(TenderResult, offer, SLE_UINT32),
	SLE_VAR(TenderResult, kind, SLE_UINT8),
	SLE_VAR(TenderResult, bidder, SLE_UINT8),
	SLE_VAR(TenderResult, target, SLE_UINT8),
	SLE_VAR(TenderResult, price, SLE_INT64),
	SLE_VAR(TenderResult, bought, SLE_INT64),
	SLE_VAR(TenderResult, tendered, SLE_INT64),
	SLE_VAR(TenderResult, condition, SLE_INT32),
	SLE_VAR(TenderResult, stake_after, SLE_INT32),
	SLE_VAR(TenderResult, amount, SLE_INT64),
	SLE_VAR(TenderResult, ended, SLE_INT32),
};

/** The record of recent takeovers: how the last offers ended. Absent from older savegames: the record starts empty. */
struct CPTRChunkHandler : ChunkHandler {
	CPTRChunkHandler() : ChunkHandler('CPTR', CH_TABLE) {}

	void Save() const override
	{
		SaveDebtList(_tender_book.results, _tender_result_desc);
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_tender_result_desc);
		while (SlIterateArray() != -1) {
			TenderResult &result = _tender_book.results.emplace_back();
			SlObject(&result, slt);
			const bool bidder_ok = result.bidder == CompanyID::Invalid() || result.bidder < MAX_COMPANIES;
			const bool target_ok = result.target == CompanyID::Invalid() || result.target < MAX_COMPANIES;
			if (!bidder_ok || !target_ok || result.kind >= TenderEventKind::End || _tender_book.results.size() > TENDER_RESULTS_KEPT) SlErrorCorrupt("Invalid result in CPTR");
		}
	}
};

static const CPHDChunkHandler CPHD;
static const CPLGChunkHandler CPLG;
static const CPCLChunkHandler CPCL;
static const CPSMChunkHandler CPSM;
static const CPSFChunkHandler CPSF;
static const CPFDChunkHandler CPFD;
static const CPBKChunkHandler CPBK;
static const CPDMChunkHandler CPDM;
static const CPBOChunkHandler CPBO;
static const CPCOChunkHandler CPCO;
static const CPLOChunkHandler CPLO;
static const CPLIChunkHandler CPLI;
static const CPAUChunkHandler CPAU;
static const CPRLChunkHandler CPRL;
static const CPINChunkHandler CPIN;
static const CPTBChunkHandler CPTB;
static const CPTOChunkHandler CPTO;
static const CPTCChunkHandler CPTC;
static const CPTRChunkHandler CPTR;
static const CPARChunkHandler CPAR;
static const ChunkHandlerRef corporate_chunk_handlers[] = {
	CPHD,
	CPLG,
	CPCL,
	CPSM,
	CPSF,
	CPFD,
	CPBK,
	CPDM,
	CPBO,
	CPCO,
	CPLO,
	CPLI,
	CPAU,
	CPRL,
	CPIN,
	CPTB,
	CPTO,
	CPTC,
	CPTR,
	CPAR,
};

extern const ChunkHandlerTable _corporate_chunk_handlers(corporate_chunk_handlers);
