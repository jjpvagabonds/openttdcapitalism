# Magnate developer notes

Terse recipes for working on the corporate layer, written from what M0 had to find out in the
OpenTTD 15.3 code. Read `CLAUDE.md` first; this file assumes it. Paths are relative to the repo root.

## Map of the foundation

| File | Role |
|------|------|
| `src/corporate/corporate_type.h` | `BasisPoints`, `ShareCount`, `Rounding`, `MulDivSaturating`, `ApplyBasisPoints`, `ToBasisPoints` |
| `src/corporate/corporate_hooks.h/.cpp` | Functions upstream calls; subsystem table; the four economy timers |
| `src/corporate/corporate_subsystem.h` | `CorporateSubsystem`: lifecycle + periodic callbacks of one system |
| `src/corporate/corporate_company_state.h` | `CompanyStateTable<T>`: fork per-company state by `CompanyID` |
| `src/corporate/corporate_save_version.h` | `CorporateSaveVersion`, `IsCorporateSaveVersionBefore()` |
| `src/corporate/corporate_settings_type.h` | `struct CorporateSettings` (= `_settings_game.corporate`) |
| `src/corporate/corporate_settings_gui.cpp` | "Corporate economy" settings page |
| `src/corporate/ledger_*.h`, `ledger.cpp`, `ledger_calc.cpp` | Corporate ledger and the money gateway |
| `src/corporate/climate_*.h`, `climate.cpp`, `climate_calc.cpp` | Economic climate: business cycle, base rate, sentiment, demand (see "Climate") |
| `src/saveload/corporate_sl.cpp` | Chunks `CPHD` (header), `CPLG` (ledger), `CPCL` (climate) |
| `src/table/settings/corporate_settings.ini` | Setting descriptions |

## Upstream touchpoints (`git grep -n "MAGNATE:"`)

| Where | What | Why there |
|-------|------|-----------|
| `misc.cpp` `InitializeGame()` after `InitializeEconomy()` | `CorporateOnInitializeGame()` | Runs before every new game (genworld), before every savegame load (`SaveOrLoad` calls it before reading chunks) and for the title game. `PoolBase::Clean` there does **not** run `~Company` hooks. |
| `company_cmd.cpp` `DoStartupNewCompany()` after `GeneratePresidentName()` | `CorporateOnCompanyCreated()` | Only path that founds a live company (CCA_NEW, CCA_NEW_AI, first company after load). Before `AI::StartNew`. |
| `company_cmd.cpp` `Company::~Company()` after `CleaningPool()` | `CorporateOnCompanyRemoved()` | Single choke point of all deletions: CCA_DELETE (manual, autoclean, bankruptcy — `CompanyCheckBankrupt` posts CCA_DELETE), merger (`delete c` in `DoAcquireCompany`), scenario-editor "reset landscape". Runs *after* `ChangeOwnershipOfCompanyItems(c, INVALID_OWNER)`, which sets the company's money to a huge placeholder: never read money there. |
| `economy.cpp` `DoAcquireCompany()` before `ChangeOwnershipOfCompanyItems()` | `CorporateOnCompanyMerged()` | Both companies intact, `_current_company` = acquirer. Reached from `CmdBuyCompany` (bankruptcy sale, hostile takeover). The removed hook follows via `delete c`. |
| `saveload/afterload.cpp` `AfterLoadGame()` after `AfterLoadStoryBook()` | `CorporateOnAfterLoad()` | All chunks loaded and upstream fix-ups done; before scripts start and before the "create a first company" fallback (which fires the created hook). |
| `genworld.cpp` `_GenerateWorld()` after `StartupDisasters()` | `CorporateOnNewGame()` (+ include) | Every generated world (new game, scenario editor, title screen); never for savegames. The RNG was seeded from the generation seed at the start of `_GenerateWorld()`, so draws are reproducible; being after the map, they do not change the world a seed gives. `StartupEconomy()` would be too early (before the map). |
| `economy.cpp` `HandleEconomyFluctuations()` first line | `if (CorporateOwnsEconomyFluctuations()) return;` | While the business cycle runs, upstream neither starts nor ends recessions nor posts its recession news; the climate sets `_economy.fluct` instead. |
| `settingentry_gui.cpp` `GetSettingsTree()` | `AddCorporateSettingsPage()` | Page between "Environment" and "Competitors". |
| `timer/timer_game_common.h` | `Priority::CORPORATE` | Last priority, see "Timing" below. |
| `saveload/saveload.cpp` | `_corporate_chunk_handlers` (extern + last table entry) | Last, so `PLYR` (companies) is loaded before fork chunks. |
| `settings.cpp` (2 lists), `settings_table.cpp/.h`, `settings_type.h` (include + member), `table/settings/CMakeLists.txt` | settings table | `GenericSettingTables()` = config file + lookup by name (GUI, console); `GetSaveLoadSettingTable()` = savegame `PATS`. |
| `debug.h`, `debug.cpp` (2) | `_debug_corporate_level` | `-d corporate=N`. |
| `rev.cpp.in` | revision prefix `Magnate-` | Title bar ("OpenTTD Magnate-…"), main menu, logs, gamelog, network. Never equals a stock revision, so no joining stock servers. |
| `cmake/Options.cmake` | `DEFAULT_PERSONAL_DIR` Magnate / Documents/Magnate / .magnate | Own config and saves. Compile definition, so a change rebuilds everything. |
| `CMakeLists.txt` in `src/`, `src/saveload/`, `src/tests/` | file lists | |
| `lang/english.txt` | `# MAGNATE:` comment inside the block | so the grep lists it |

`dev/build.cmd` re-runs configure with `-DPERSONAL_DIR:STRING=Magnate` when an existing
`build/CMakeCache.txt` lacks `PERSONAL_DIR:STRING=Magnate` (cache values beat changed defaults). Pass
the type: a bare `-DPERSONAL_DIR=…` is cached as `PERSONAL_DIR:UNINITIALIZED=…` and never matches.

## Timing (economy timers)

`TimerManager<TimerGameEconomy>` runs, on each new day: all DAY timers, then (new month) all MONTH
timers, then (month % 3 == 0) all QUARTER timers, then (new year) all YEAR timers. Within a trigger,
timers run by priority. `CORPORATE` is the last priority, so the fork's four timers (in
`corporate_hooks.cpp`) run after every upstream timer of the same trigger:

* `economy_month` runs after `CompaniesGenStatistics()` + `CompaniesPayInterest()` (COMPANY), industries,
  stations, subsidies, towns.
* `economy_quarter` runs after all MONTH timers, i.e. after `cur_economy` was moved to `old_economy[0]`
  (the quarter that just ended) and the rating was updated. Flows booked now count for the new quarter.
* `economy_year` runs after upstream shifted `yearly_expenses`. The ledger is first in the subsystem
  table, so it shifts first; later systems' yearly flows land in the new year. Month/quarter flows on
  the first day of a year run before the shift and land in the closing year (as upstream's).
* One timer per (trigger, priority) is asserted (`TimerManager::Validate`) — but asserts are off in
  the dev build, and timers with equal priority are ordered by object address (ASLR: differs between
  clients, i.e. a desync). **Never add another `IntervalTimer<TimerGameEconomy>` with
  `Priority::CORPORATE`**; use the subsystem callbacks, whose order the subsystem table fixes.
* Periodic callbacks are skipped while `_settings_game.corporate.enabled` is false (it is
  `NewgameOnly`, so it cannot flip during a game). Lifecycle callbacks always run.

## Recipe: add a subsystem (or hook)

1. State in `src/corporate/<sys>_base.h`: `extern CompanyStateTable<FooState> _foo_states;` (+ globals).
2. In `<sys>.cpp`: `extern const CorporateSubsystem _foo_subsystem{ .name = "foo", .reset = …, .new_game = …, .company_created = …, .company_removed = …, .after_load = …, .economy_day = … };`
   Designated initialisers must follow member order; unused callbacks stay nullptr.
3. Declare it in `<sys>_base.h`; add `&_foo_subsystem,` to `_corporate_subsystems[]` in
   `corporate_hooks.cpp` after every subsystem it depends on. Removal runs in reverse order.
   Table today: ledger, climate.
4. `after_load` must cope with its chunk being absent (stock or older fork save): call
   `table.Reconcile([](CompanyID c) { return Company::IsValidID(c); })` and fill globals with defaults.
   A global (not per-company) state cannot tell "absent" from "default": bump the corporate save
   version with the chunk and test `IsCorporateSaveVersionBefore(CSV_X)` (the climate does this).
   Derive defaults deterministically; do not call `Random()` in `after_load`.
5. Random initial state of a new game goes in `new_game`, never in `reset`: `reset` runs before the
   generation seed is applied (and before every load), so draws there are not reproducible.
6. Own state other systems need: expose queries in `<sys>_func.h`; check the system's setting in
   the query layer so consumers see a documented neutral value while the system is off.
5. A new upstream event: add `CorporateOnX()` to `corporate_hooks.h/.cpp`, a callback member to
   `CorporateSubsystem`, and call it from upstream on one line ending in `// MAGNATE: why`. Include
   `corporate/corporate_hooks.h` on its own tagged line.

## Recipe: move money (ledger)

* Only `BookCorporateCashFlow(company, category, amount)` or `TransferCorporateCash(payer, cat, payee, cat, amount)`
  (`ledger_func.h`). Positive amount = company receives. Never touch `Company::money` directly.
* It books `EXPENSES_OTHER` through `SubtractMoneyFromCompany` (under a `_current_company` backup), so the
  finance window shows it under "Other", records the ledger, and for operating categories adds to
  `cur_economy.income` (OperatingIncome) or `.expenses` (OperatingExpense; negative = cost). Routing is
  by category, not by sign.
* It does **not** check affordability. In a command: `CommandCost cost(EXPENSES_OTHER, amount); if (!CheckCompanyHasMoney(cost)) return cost;`
  in the test run, book in `Execute`, and return `CommandCost()` — returning the cost would make the
  command framework subtract it a second time, outside the ledger.

## Recipe: add a ledger category

1. `src/corporate/ledger_type.h`: enumerator in `LedgerCategory` (before `End`) **and** a row at the
   same position in `_ledger_categories` (a `static_assert` checks the order).
2. Pick `LedgerFlowClass`: OperatingIncome / OperatingExpense count as earnings; Capital moves cash only.
3. `save_key`: lower_snake_case, unique, never renamed. No save version bump: old saves lack the field
   and load 0. Update `src/tests/corporate_ledger.cpp` if you change a classification.

## Recipe: add a setting

1. Member in `src/corporate/corporate_settings_type.h` (included by `settings_type.h`: full rebuild).
2. Section in `src/table/settings/corporate_settings.ini` (`[SDT_BOOL]` / `[SDT_VAR]`, `var = corporate.foo`,
   `flags`, `def`/`min`/`max`/`interval`, `str`, `strhelp`, `strval`, `cat`). Keep `from` at its default
   `SL_MIN_VERSION`: savegames without the field (stock, older fork) load the default
   (`ResetSettings()` runs before every load).
3. Strings `STR_CORPORATE_CONFIG_SETTING_FOO` (`…: {STRING2}`) and `…_HELPTEXT` in the Magnate block.
4. `corporate->Add(new SettingEntry("corporate.foo"));` in `corporate_settings_gui.cpp`
   (sub-pages: `corporate->Add(new SettingsPage(STR_…))`). Nothing else to register. Add the name to
   the expected page entries in `src/tests/corporate_settings.cpp`.
5. Settings structs are not default-initialised: in unit tests `_settings_game` is all zero.
6. A system switch that hands upstream state over to the fork (e.g. `corporate.business_cycle`)
   should be `NewgameOnly, SceneditToo` like the master switch; `NewgameOnly` settings are refused
   in `GM_NORMAL` (`SettingDesc::IsEditable`), also from the console. `;` comments work in the `.ini`.

## Recipe: add a savegame chunk

1. In `src/saveload/corporate_sl.cpp`: a descriptor (`SLE_VARNAME`/`SLE_VAR` for struct members,
   `SLEG_VAR` for globals, `SLEG_STRUCTLIST` + a `DefaultSaveLoadHandler` for lists), a
   `ChunkHandler('CPxx', CH_TABLE)` with `Save()`/`Load()`, and an entry in `corporate_chunk_handlers[]`
   after `CPHD` (table order = save order = load order). IDs: `CP` + 2 chars; check
   `git grep "ChunkHandler('"` for collisions.
2. Save: `SlTableHeader(desc); for (…) { SlSetArrayIndex(i); SlObject(obj, desc); }` in index order.
3. Load: `auto slt = SlTableHeader(desc); while ((i = SlIterateArray()) != -1) { validate i (SlErrorCorrupt); obj = fresh default; SlObject(obj, slt); }`.
   Per company: copy `CPLGChunkHandler` (index = `company.base()`, `CompanyStateTable::Create`).
4. Rules verified in `saveload.cpp` (`SlTableHeader`, `SlArray`):
   * Fields are matched by name. Unknown fields in the file are skipped. Fields missing from the file
     are **not touched** — load into default-constructed objects or they keep stale values.
   * A field's type must never change ("Field type is different than expected" → load fails). Rename it.
   * An `SLE_ARR` stores its length; a different length fails ("Fixed-length array is of wrong length").
     Use a struct list (`SlSetStructListLength`/`SlGetStructListLength`, see `SlLedgerYears`) when the
     count may change.
   * Bump `CSV_*` in `corporate_save_version.h` for semantic changes and for a new global chunk whose
     absence after_load must detect; migrate in `after_load` with `IsCorporateSaveVersionBefore(CSV_X)`
     (true for stock saves, `CSV_NONE`). A save with a newer corporate version is refused.
   * A single global struct (see `CPCLChunkHandler`): `SlTableHeader(desc); SlSetArrayIndex(0); SlObject(&g, desc);`
     to save; to load, set `g` to its default, then `SlIterateArray()` once (`-1` = corrupt), `SlObject(&g, slt)`,
     and `SlIterateArray()` must return `-1`. `SLE_VAR` works on `enum class` members and on strong types
     such as `BasisPoints` (`SLE_INT32`); validate enum values after loading.
5. Never edit upstream `SaveLoad` descriptors or `SaveLoadVersion`. Stock OpenTTD refuses fork saves
   ("Unknown chunk type"), which is intended.

## Recipe: add a command (from reading the code; not yet exercised in the fork)

1. `src/corporate/<sys>_cmd.h`: `CommandCost CmdFoo(DoCommandFlags flags, FooAction action, …);` and
   `DEF_CMD_TRAIT(CMD_FOO, CmdFoo, CommandFlags{}, CommandType::MoneyManagement)` (see `misc_cmd.h`).
   Multiplex actions with an `enum class` parameter — `Commands` is a `uint8_t`.
2. `src/command_type.h`: `CMD_FOO, ///< MAGNATE: …` directly before `CMD_END` (full rebuild).
3. Include `corporate/<sys>_cmd.h` (tagged) in **both** `src/command.cpp` and
   `src/network/network_command.cpp`: both build tables over every `Commands` value from
   `CommandTraits`, so a missing include is a compile error about an incomplete `CommandTraits`.
4. A GUI callback (`CcFoo`) must be appended at the end of `_callback_tuple` in `network_command.cpp`.
5. Body: validate everything (`_settings_game.corporate.enabled`, `Company::IsValidID(_current_company)`,
   ranges, ownership) and return `CommandCost(STR_ERROR_…)`; change state only under
   `if (flags.Test(DoCommandFlag::Execute))`. Money: see "move money". GUI: `Command<CMD_FOO>::Post(STR_ERROR_…, args…)`.

## Recipe: add a string

Inside the `##### MAGNATE BEGIN` / `##### MAGNATE END` block at the end of `src/lang/english.txt`,
prefix `STR_CORPORATE_` or a system prefix. Copy parameter syntax from a neighbouring upstream string.
Any change regenerates `table/strings.h` and rebuilds nearly everything.

## Recipe: post a newspaper item

* `AddNewsItem(GetEncodedString(STR_FOO), NewsType::Economy, NewsStyle::Normal, {});` (`news_func.h`,
  `strings_func.h`, `table/strings.h`). Post only from the game loop or command execution; news is
  local display, but its trigger must be game state.
* Text format as upstream's recession news: `{BIG_FONT}{BLACK}Headline!{}{}One plain sentence`. The
  whole text is in the large font (`_nested_normal_news_widgets`: at least 400 px wide, 8 lines), so
  keep the sentence under ~120 characters. Parameters: `GetEncodedString(STR_FOO, value, …)`.
* Pick an existing `NewsType` (the player's news settings filter by type); do not add one lightly:
  `NewsType` indexes `_news_type_data` in `news_gui.cpp` and the player's news settings.
* `AddNewsItem()` returns at once in `GM_MENU` (title screen), and `_game_mode` is `GM_MENU` in unit
  tests, so code that posts news can be unit-tested without a news window.

## Recipe: add a unit test

`src/tests/corporate_<name>.cpp` (Catch2: `#include "../3rdparty/catch2/catch.hpp"`, `stdafx.h` first,
`safeguards.h` last), `TEST_CASE("…", "[corporate]")`, add it to `src/tests/CMakeLists.txt` with
`# MAGNATE:`. Run `./build/openttd_test.exe "[corporate]"`. The test binary links all game code: pools
work, so `new Company()` + `CorporateOnCompanyCreated()` gives a real company (see `corporate_ledger.cpp`);
`delete` it at the end (fires the removed hook).

## Climate (economic climate, `climate_func.h`)

The business cycle Recovery → Expansion → Boom → Recession → Depression → Recovery. Each phase lasts
a random number of months within its range (`_climate_phase_balance` in `climate_balance.h`; a cycle
is 6–14 years, ~10 on average), drawn with the game RNG when it begins. A new game starts at the
beginning of a Recovery. Every month each index steps towards the target of the current phase, so
nothing jumps at a phase boundary.

| Query | Unit (all `BasisPoints`) | Range | Notes |
|-------|--------------------------|-------|-------|
| `IsBusinessCycleSimulated()` | | | `corporate.enabled && corporate.business_cycle` |
| `GetClimatePhase()` | `ClimatePhase` | | |
| `GetMonthsInClimatePhase()` | months | | 0 during the first month of a phase. The phase length is deliberately not exposed |
| `GetBaseInterestRate()` | per year, 525 = 5.25 % | 2–10 % | Multiples of 25 bp; moves ±25 bp or holds each month, so it lags: highest late in a boom |
| `GetMarketPriceEarningsMultiple()` | P/E, 110'000 = 11× | 5×–18× | Fair price = `ApplyBasisPoints(annual_earnings, multiple, …)`. Targets 11/13/16/8/6× |
| `GetDemandFactor()` | 10'000 = 100 % | 80–120 % | Averages ~99.5 % over a cycle |

* Values change only on the first economy day of a month, in the climate's `economy_month` (after all
  upstream monthly timers and after the ledger). A subsystem listed after the climate sees the new
  month's values in its own `economy_month`.
* Off (either setting): every query returns `CLIMATE_NEUTRAL_STATE` — Expansion, 5 %, 12×, exactly 100 %
  — and the climate does not advance. `corporate.business_cycle` is `NewgameOnly`: it cannot flip during a game.
* Upstream's recession: while simulated, `HandleEconomyFluctuations()` returns at once and the climate sets
  `_economy.fluct` every month, so `EconomyIsInRecession()` is true exactly in a Depression **if** upstream's
  "Recessions" setting (`difficulty.economy`, default off) is on. Recession does not count (see
  `CLIMATE_SLUMP_PHASE`). Upstream's recession halves town, industry and HQ cargo and stops new industries.
  The climate's news replaces upstream's "World Recession!" / "Recession Over!" items.
* Savegames without `CPCL` (stock, M0): an upstream recession becomes a Depression ending when upstream's
  would have; otherwise a mid-length Expansion. No random numbers are used on load.
* Phase news: `NewsType::Economy`; the Depression text says whether production is halved.
* Debug level 1: the climate of a new game, after load, every phase change, and one line per year.
* M4 (leading indicators, crises) can hook into `AdvanceClimate()` in `climate.cpp`; the pure step is
  `AdvanceClimateMonth()` in `climate_calc.cpp`.

## Traps

* **Asserts are compiled out** in the dev build (configure prints `Option Use assert - OFF`). Never rely
  on `assert` for validation; tests cannot observe it.
* `Money` (`OverflowSafeInt64`) saturates. `Money * int64_t` silently narrows the factor to `int`
  (`operator*=` takes `int`): use `MulDivSaturating`. `Money::base()` is not `constexpr` (use
  `static_cast<int64_t>(m)`). `Money > int64_t` is ambiguous: compare with `Money{x}`.
* `ExpensesType` must not be extended: `company_sl.cpp` saves `yearly_expenses` as a fixed `3 * 13` array.
  Only the `*_REVENUE` types (income) and `*_RUN`, `PROPERTY`, `LOAN_INTEREST` (expenses) reach
  `cur_economy` (`SubtractMoneyFromAnyCompany`); `EXPENSES_OTHER` does not, hence the ledger's routing.
* `SubtractMoneyFromCompany()` acts on `_current_company`; use an `AutoRestoreBackup` (the gateway does).
* Line endings: `core.autocrlf=true`, so upstream files are CRLF in the working tree (LF in the index);
  the fork's own docs and `dev/` scripts are LF. The Edit tool keeps a file's endings; shell appends to
  `english.txt` must write `\r\n`. New LF files are fine (git normalises).
* strgen: a line starting with exactly `##` + non-`#` is a pragma (`##name`, `##plural`, …); `#` and
  `###…` lines are comments. Hence the five-`#` markers.
* **`-d corporate=N` cannot be captured on Windows**: `-d` calls `CreateConsole()`, which opens a new
  console window and rebinds stderr to it (so `SMOKE_ARGS=-d…` output is lost too). To capture debug
  output, put `debug_level corporate=N` in `scripts/autoexec.scr` under the *working directory*, run
  from there without `-d`, and redirect stderr (see "Verification").
* Debug levels used: 0 = data damage, 1 = lifecycle (company founded/removed/merged, after load) and
  the climate (phase changes, one line per year), 2 = loaded ledger summary per company, 4 = every
  ledger flow, 5 = periodic dispatch, 6 = per subsystem.
* With `-c <cfg>` the personal directory is the config file's directory (the smoke run relies on it).
* Rebuild triggers (full or near-full): `english.txt`, `settings_type.h` and anything it includes
  (`corporate_settings_type.h`), `command_type.h`, `timer_game_common.h`, `debug.h`, `company_type.h`,
  any CMake compile definition (e.g. `PERSONAL_DIR`).

## Verification commands

```sh
cmd.exe //c "dev\\build.cmd openttd openttd_test" > build.log 2>&1; grep -n "error\|warning C" build.log
./build/openttd_test.exe "[corporate]"
cmd.exe //c "dev\\smoke.cmd 5"                       # wipes build/smoke; copy saves out first
# Load a savegame headless and see what the corporate layer made of it (W = any scratch directory):
mkdir -p $W/scripts && printf 'debug_level corporate=2\r\n' > $W/scripts/autoexec.scr
cp build/smoke/openttd.cfg $W/ && cd $W && /path/to/build/openttd.exe -vnull:ticks=100 -snull -mnull \
  -g some.sav -x -c $W/openttd.cfg 2> load.log; grep corporate load.log
# Judge the business cycle: 30 headless years (27010 ticks per year; takes seconds on an 8x8 map),
# one climate line per year and per phase change. economy = true enables upstream's "Recessions".
mkdir -p $W/scripts && printf 'debug_level corporate=1\r\n' > $W/scripts/autoexec.scr
printf '[difficulty]\r\neconomy = true\r\n[game_creation]\r\nmap_x = 8\r\nmap_y = 8\r\n' > $W/openttd.cfg
cd $W && /path/to/build/openttd.exe -vnull:ticks=810300 -snull -mnull -g -G 4242 -x -c $W/openttd.cfg 2> climate.log; grep Climate climate.log
```

A stock save prints `corporate save version 0` and `opened empty ledgers for N companies`; a fork
save prints its version and the per-company ledger summary. M0 verified both, including a non-zero
ledger surviving save → load → save (with a temporary booking hack, since M0 has no money flows yet).
`regression/regression/test.sav` (upstream's regression game) is a stock save at hand. With the
climate, a stock or M0 save prints `no climate data in the savegame`, and a reloaded M1 save prints
the climate it was saved with (`Climate after load: …`).
