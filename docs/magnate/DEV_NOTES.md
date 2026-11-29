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
| `src/corporate/stock_*.h`, `stock*.cpp` | Stock exchange (see "Stock exchange") |
| `src/corporate/finance_director*.h/.cpp` | Finance directors of the AI companies (see "Finance director") |
| `src/corporate/corporate_gui*.h/.cpp`, `*_gui.cpp` | Windows of the corporate layer and the Corporate menu (see "GUI recipes") |
| `src/widgets/stock_widget.h`, `climate_widget.h` | Widget enums of the fork's windows |
| `src/saveload/corporate_sl.cpp` | Chunks `CPHD` (header), `CPLG` (ledger), `CPCL` (climate), `CPSM` (stock market), `CPSF` (retired founders), `CPFD` (finance directors) |
| `src/table/settings/corporate_settings.ini` | Setting descriptions |

## Upstream touchpoints (`git grep -n "MAGNATE:"`)

| Where | What | Why there |
|-------|------|-----------|
| `misc.cpp` `InitializeGame()` after `InitializeEconomy()` | `CorporateOnInitializeGame()` | Runs before every new game (genworld), before every savegame load (`SaveOrLoad` calls it before reading chunks) and for the title game. `PoolBase::Clean` there does **not** run `~Company` hooks. |
| `company_cmd.cpp` `DoStartupNewCompany()` after `GeneratePresidentName()` | `CorporateOnCompanyCreated()` | Only path that founds a live company (CCA_NEW, CCA_NEW_AI, first company after load). Before `AI::StartNew`. |
| `company_cmd.cpp` `Company::~Company()` after `CleaningPool()` | `CorporateOnCompanyRemoved()` | Single choke point of all deletions: CCA_DELETE (manual, autoclean, bankruptcy — `CompanyCheckBankrupt` posts CCA_DELETE), merger (`delete c` in `DoAcquireCompany`), scenario-editor "reset landscape". Runs *after* `ChangeOwnershipOfCompanyItems(c, INVALID_OWNER)`, which sets the company's money to a huge placeholder: never read money there. |
| `economy.cpp` `DoAcquireCompany()` before `ChangeOwnershipOfCompanyItems()` | `CorporateOnCompanyMerged()` | Both companies intact, `_current_company` = acquirer. Reached from `CmdBuyCompany` (bankruptcy sale, hostile takeover). The removed hook follows via `delete c`. |
| `saveload/afterload.cpp` `AfterLoadGame()` after `AfterLoadStoryBook()` | `CorporateOnAfterLoad()` | All chunks loaded and upstream fix-ups done; before scripts start and before the "create a first company" fallback (which fires the created hook). |
| `saveload/afterload.cpp` `AfterLoadGame()` before the "create a first company" fallback | `if (CorporateKeepsLocalPlayerSpectator()) return true;` | A single player whose company was taken over (and who saved as a spectator) gets no new company on load. |
| `openttd.cpp` `OnStartGame()` | `dedicated_server \|\| CorporateKeepsLocalPlayerSpectator() ? COMPANY_SPECTATOR : …` | …and stays a spectator instead of taking the first playable company (which would be a free slot: `SetLocalCompany()` asserts). |
| `genworld.cpp` `_GenerateWorld()` after `StartupDisasters()` | `CorporateOnNewGame()` (+ include) | Every generated world (new game, scenario editor, title screen); never for savegames. The RNG was seeded from the generation seed at the start of `_GenerateWorld()`, so draws are reproducible; being after the map, they do not change the world a seed gives. `StartupEconomy()` would be too early (before the map). |
| `economy.cpp` `HandleEconomyFluctuations()` first line | `if (CorporateOwnsEconomyFluctuations()) return;` | While the business cycle runs, upstream neither starts nor ends recessions nor posts its recession news; the climate sets `_economy.fluct` instead. |
| `economy.cpp` `CalculateCompanyValue()` | `value += CorporateGetShareholdingsValue(c->index);` | Shares a company holds count at market value in upstream's company value, hence in the bankruptcy sale price and the value history. Stored prices: no recursion through cross-holdings. |
| `economy.cpp` `DoAcquireCompany()` | `static` removed | The stock exchange's merger reuses upstream's acquisition (news, script events, transfer of vehicles, stations, tiles, town ratings, `delete c`). Declared in `stock.cpp`. |
| `economy.cpp` `CmdBuyCompany()` | `if (hostile_takeover && CorporateBlocksHostileTakeover()) return …;` | With the exchange open, upstream's hostile takeover (buy an AI outright) is refused: control is bought through shares. Bankruptcy sales still work. |
| `command_type.h` before `CMD_END` | `CMD_STOCK_CAPITAL`, `CMD_STOCK_TRADE`, `CMD_STOCK_CONTROL` | The three commands of the exchange. |
| `command.cpp`, `network/network_command.cpp` | `#include "corporate/stock_cmd.h"` | Both build tables over every `Commands` value from `CommandTraits`. |
| `console_cmds.cpp` `IConsoleStdLibRegister()` end (+ include) | `CorporateRegisterConsoleCommands()` | Developer console command `stock`. |
| `openttd.cpp` `StateGameLoop()` after `cur_company.Restore()` (+ include) | `CorporateOnStateGameLoopEnd()` | A merger of the local player's company inside the game loop (a finance director, a scheduled console script) makes the player a spectator; the game loop then restores the current company it started with, the absorbed one, and `assert(IsLocalCompany())` would fail. The hook sets the current company to the local company again, as upstream's network command queue does after commands. |
| `settingentry_gui.cpp` `GetSettingsTree()` | `AddCorporateSettingsPage()` | Page between "Environment" and "Competitors". |
| `window_type.h` before `WC_INVALID` | `WC_STOCK_EXCHANGE`, `WC_COMPANY_SHARES`, `WC_STOCK_ORDER`, `WC_ECONOMIC_CLIMATE`, `WC_FOUNDERS_LEAGUE` | Window classes of the fork's windows (full rebuild). |
| `widgets/toolbar_widget.h` after `WID_TN_SWITCH_BAR` | `WID_TN_CORPORATE` | The Corporate button. After the switch bar, so upstream's widget numbers (which index two proc tables and the consecutive tooltip strings) do not move. |
| `toolbar_gui.h` before `MTHK_SIGN_LIST` | `MTHK_CORPORATE` | Hotkey Ctrl+E (`hotkeys.cfg` name `corporate`); the values are not saved. |
| `toolbar_gui.cpp` (12 lines) | include; a lambda each in `_toolbar_button_procs` and `_menu_clicked_procs` (+ `nullptr` for the switch bar); the sprite (`SPR_IMG_BUY_LAND`); the tooltip; `arrange_all`; the graphs menu of split toolbars (`AppendCorporateToolbarMenu`) and its click (`HandleCorporateToolbarMenu`); disabled while the corporate layer is off; the hotkey (case + definition) | See "GUI recipes". The scenario editor's toolbar is untouched: it has no companies. |
| `widgets/CMakeLists.txt` | `stock_widget.h`, `climate_widget.h` | |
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
* One timer per (trigger, priority) is asserted (`TimerManager::Validate`), and timers with equal
  priority are ordered by object address (ASLR: differs between clients, i.e. a desync). **Never
  add another `IntervalTimer<TimerGameEconomy>` with `Priority::CORPORATE`**; use the subsystem
  callbacks, whose order the subsystem table fixes.
* On the first day of a quarter all `economy_month` callbacks run before all `economy_quarter`
  callbacks: the finance directors (month) review before the dividends are paid and before the
  quarterly revaluation (quarter). On those days the stored valuations are a month old, by design:
  nobody trades on quarterly results before the market has reacted to them. Upstream has closed the
  quarter's accounts (`cur_economy` → `old_economy[0]`) before either, so a fork flow booked on that
  day counts for the new quarter: per-quarter fork state that must line up with upstream's quarters
  (the exchange's profit adjustments) is shifted at the start of the fork's `economy_month` on quarter
  months, not in `economy_quarter`.
* Periodic callbacks are skipped while `_settings_game.corporate.enabled` is false (it is
  `NewgameOnly`, so it cannot flip during a game). Lifecycle callbacks always run.

## Recipe: add a subsystem (or hook)

1. State in `src/corporate/<sys>_base.h`: `extern CompanyStateTable<FooState> _foo_states;` (+ globals).
2. In `<sys>.cpp`: `extern const CorporateSubsystem _foo_subsystem{ .name = "foo", .reset = …, .new_game = …, .company_created = …, .company_removed = …, .after_load = …, .economy_day = … };`
   Designated initialisers must follow member order; unused callbacks stay nullptr.
3. Declare it in `<sys>_base.h`; add `&_foo_subsystem,` to `_corporate_subsystems[]` in
   `corporate_hooks.cpp` after every subsystem it depends on. Removal runs in reverse order.
   Table today: ledger, climate, stock, finance director.
4. `after_load` must cope with its chunk being absent (stock or older fork save): call
   `table.Reconcile([](CompanyID c) { return Company::IsValidID(c); })` and fill globals with defaults.
   It must change nothing for a complete savegame of the current version: a client joining a
   network game loads the server's save, and any recomputation there (e.g. valuations from the
   current game state) would leave it with other values than the server has in memory, a desync.
   That includes upstream state the fork maintains (the climate keeps the saved `_economy.fluct`:
   re-deriving it diverged when upstream's "Recessions" setting had changed since the month began).
   Initialise only what the savegame lacked (the stock exchange values only the companies it creates).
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

## Recipe: add a command (exercised by the stock exchange, `corporate/stock_cmd.*`)

1. `src/corporate/<sys>_cmd.h`: `CommandCost CmdFoo(DoCommandFlags flags, FooAction action, …);` and
   `DEF_CMD_TRAIT(CMD_FOO, CmdFoo, CommandFlags{}, CommandType::MoneyManagement)` (see `misc_cmd.h`).
   Multiplex actions with an `enum class` parameter — `Commands` is a `uint8_t`. Parameters may be
   enums, integers, `Money`, `CompanyID` and strong types such as `ShareCount` (anything with
   `.base()` is serialised). Validate enum values: a client can send any number.
2. `src/command_type.h`: `CMD_FOO, ///< MAGNATE: …` directly before `CMD_END` (full rebuild).
3. Include `corporate/<sys>_cmd.h` (tagged) in **both** `src/command.cpp` and
   `src/network/network_command.cpp`: both build tables over every `Commands` value from
   `CommandTraits`. Nothing else enumerates commands (the admin port reads names from the table).
4. A GUI callback (`CcFoo`) must be appended at the end of `_callback_tuple` in `network_command.cpp`.
5. Body: validate everything (`_settings_game.corporate.enabled`, `Company::IsValidID(_current_company)`,
   ranges, ownership) and return `CommandCost(STR_ERROR_…)`; change state only under
   `if (flags.Test(DoCommandFlag::Execute))`. Money: see "move money". GUI: `Command<CMD_FOO>::Post(STR_ERROR_…, args…)`.
6. Test run and execution must return **the same** `CommandCost` (cost and failure):
   `InternalExecuteProcessResult` asserts it (a message box in the dev build, see Traps).
   The pattern that guarantees it: one query function computes the quote (validation and terms)
   from game state; the command calls it in both runs and executes the same request under
   `Execute`; the GUI calls the same query. Money moved through the ledger means returning
   `CommandCost(EXPENSES_OTHER)` (zero) from both runs.
7. Unit-test a command by calling `CmdFoo(DoCommandFlags{}, …)` and then
   `CmdFoo(DoCommandFlags{DoCommandFlag::Execute}, …)` under an `AutoRestoreBackup` of
   `_current_company` (see `src/tests/corporate_stock_shell.cpp`).
8. Game-loop code (the finance director) runs a command with `Command<CMD_FOO>::Do(DoCommandFlags{DoCommandFlag::Execute}, …)`
   under a backup of `_current_company` (`ExecuteDirectorAction()` in `finance_director.cpp`), as
   upstream's autoreplace (`CallVehicleTicks()`) and towns do: every client runs it in the same tick,
   nothing goes over the network. Players' actions are `Post`ed. `Do()` runs the test run first.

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
* Longer explanations (advice, onboarding): `{BIG_FONT}{BLACK}Headline!{}{}{NORMAL_FONT}{BLACK}Text…`.
  The news window grows to fit the text; the body in the normal font holds about five lines of 80
  characters. Advice for one player: `NewsType::Advice`, posted only when the company is
  `_local_company`, never changing game state (see `stock_news.cpp`). Check the layout with
  `PostStockNewsSample()` and the screenshot tour ("GUI recipes").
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

## Stock exchange (`stock_func.h`, `stock_cmd.h`)

| File | Role |
|------|------|
| `stock_type.h` | `SharePrice` (millionths of a pound), action enums, `StockRefusal`, `StockQuote`, `StockRange`, `StockSettlement`, `CompanyFundamentals`, `Valuation`, `RetiredFounder` |
| `stock_balance.h` | Every tunable, checked at compile time |
| `stock_calc.h/.cpp` | Pure formulas: valuation, price step, trade execution, issue terms, dividend record, stakes |
| `stock_market.h/.cpp` | **The model**: `StockMarket` with the share registry, prices, fortunes, retired founders; Quote/Execute of every action; periodic steps; removal of companies. No game access |
| `stock.cpp` + `stock_base.h` | **The shell**: gathers inputs, applies settlements through the ledger, lifecycle and timers, news, debug output |
| `stock_cmd.h/.cpp` | `CMD_STOCK_CAPITAL`, `CMD_STOCK_TRADE`, `CMD_STOCK_CONTROL` |
| `stock_func.h` + `stock_query.cpp` | Queries for the GUI, the finance director and other systems |
| `stock_news.cpp` | **The newspaper**: the whole news policy and the advice to the local company (local display; see "News policy") |
| `stock_console.cpp` | Developer console command `stock` (single player) |

**Model.** Every company is a `StockIssuer`: founded unlisted with 10,000 founder shares; after an
IPO the public float and other companies hold shares too. Invariant (checked by
`FindInconsistency()` after every action, at debug level 0 when broken): founder + public + all
holdings = total, nothing negative, no company holds itself, unlisted ⇒ founder only. Each action is
a pair: `Quote…(request) const` validates and prices it, `Execute…(request)` applies exactly that
quote and returns a `StockSettlement`: every cash flow (company, founder, public, fees; they sum to
zero) and every threshold crossing. The model applies its own part (shares, prices, fortunes); the
shell books the company flows through the ledger, values the companies involved again and posts the
news. A request (`StockCapitalRequest`, `StockTradeRequest`, `StockMergerRequest`) carries all game
inputs: the company's `CompanyFundamentals` (vehicle sale value, cash, loan, eight quarters of
profit), the cash it may spend (`GetAvailableMoney`: infinite money counts) and the climate's
multiple. `src/tests/corporate_stock_market.cpp` drives the model with a small test economy.

**Valuation** (`ValueCompany`): book value = vehicles at sale value (not upstream's 1.5×) + cash −
loan + shareholdings at the issuers' stored *fair values*; fair equity = book value + 60 % ×
max(trailing earnings, 0) × multiple; per share at least one penny. A **private** (unlisted)
company is worth the same less `STOCK_PRIVATE_COMPANY_DISCOUNT` (5 %) of the earnings value
(`GetPrivateEquityValue()`; per share `GetPrivateValuePerShare()`, may be zero): the book value counts
in full, so a dividend out of a private company or an injection into it leaves the founder's net
worth unchanged, and a listing gains the founder at most the discount while its IPO discount and fee
dilute: listing is a trade-off, not a jump of the score. The multiple is the climate's
P/E adjusted by the profit trend (±20 %), the dividend record (+1 % per streak quarter up to +8 %,
−15 % for two quarters after a cut, four after a miss), and `ValuationInputs::credit_adjustment` /
`reputation_adjustment` (0 until M2/M5). Earnings are upstream's quarterly profit corrected by
`StockIssuer::profit_adjustments`: minus the exchange's own operating flows (dividends received,
fees), plus the profits of companies absorbed in a merger. Valuations run monthly (one vehicle walk
for all companies), quarterly after the dividends, and for every company an action touched; capital
actions and mergers price off a valuation computed from the game state at that moment.

**Prices.** Market price = base price + order pressure. Daily (O(companies)): the base closes 5 % of
the gap to fair value plus noise (±0.5 % in an expansion … ±2 % in a depression; one `Random()` per
listed company); pressure fades by 20 %. A trade moves the price by 50 % × shares / (float incl. the
trade) and executes at the midpoint; pressure stays within −50 %/+100 % of the base. Quarterly
results close 25 % of the gap at once. History: daily closes of 60 days and monthly closes of 240
months (`GetStockPriceHistory`).

**Rules and why they deviate from the plan.**
* IPO: 8 complete quarters of accounts, positive book value, 5–40 % of the post-issue total, fair
  value −10 %, 3 % fee; the IPO uses up the year's issue allowance. Follow-on: up to 20 % of the
  shares at the start of the economy year (IPO included), discount 5 % + 25 % × size, 3 % fee.
* Buyback at the market with impact but **never below fair value**; issues and buybacks must be
  **12 months apart** (plan: no such rule) — otherwise issue-then-buyback after a dip is a pump.
* Founder injection: listed → new founder shares at **max(market, fair value)** (plan: market) so
  dumping the price first gains nothing; unlisted → cash only (the founder owns it all already).
* Trades: 1 % broker fee, 5 % of total shares per trader per issuer per **month** (buys and sells
  count; a company's buybacks count against its own monthly volume). The plan had it per day, but a
  game day lasts about two real seconds, so a raider went from nothing to control within a minute.
  Per month, control from nothing takes eleven months and the 5/10/25/50 % disclosures arrive
  months apart. The volumes renew in the stock exchange's `economy_month`, before the finance
  directors trade.
* Dividends: paid at the quarter in company order; founder → fortune, public → out, companies →
  `DividendsReceived`; unaffordable → missed (record penalty). A token dividend (< 1 % yield)
  builds no streak.
* Merger: holder of > 50 % pays every other share at **max(market, fair value) + 15 %** (plan:
  market + 15 %); the founder's payout goes into the fortune. The target's holdings pass to the
  acquirer (shares of the acquirer itself are cancelled), its cash (even negative) and its loan
  move to the acquirer, then upstream's `DoAcquireCompany()` absorbs it. Upstream's hostile
  takeover is blocked while the exchange is open; a bankruptcy sale writes the shares off and gives
  the target's holdings to the buyer. A deleted company's holdings return to the public float.
* Merger of the local player's company (`ExecuteStockMerger()`): upstream's acquisition would switch
  a single player into another company (`ChangeOwnershipOfCompanyItems()`, "cheated to AI
  company"), so the shell makes the player a spectator first; in a network game upstream itself
  moves the company's clients to the spectators (`NetworkClientsToSpectators()`, also on the
  affected client). Either way the player's founder retires with the payout, a news item tells the
  player who bought them out and for how much, and `CorporateOnStateGameLoopEnd()` re-synchronises
  the current company when this happened inside the game loop. A single-player save made while the
  retired player watches records it (`CPHD` field `local_player_retired`,
  `IsLocalPlayerRetiredSpectator()`; never in network games, and nothing in the simulation reads it),
  so loading it keeps the player a spectator instead of founding a new company for them
  (`CorporateKeepsLocalPlayerSpectator()`, two tagged hooks). The console command `corporate found`
  gives such a spectator a new company in the first free slot, as loading did before.
* Fair value = book + 60 % × earnings value (plan: 40 % book + 60 % earnings value): with only 40 %
  of book value, cash counts 40 pence in the pound, so paying a dividend *raised* the founder's net
  worth and an issue followed by a buyback made money from the public.
* Score: `GetFounderNetWorth` = fortune + founder shares × market price (the private value per share
  while unlisted, `StockIssuer::GetScorePrice()`). Before the review a private company counted at
  book value, so a profitable founder's net worth jumped by the whole earnings value on the day of
  the listing and every player would list at once. The exchange list, the shares window
  ("Value per share (private)", "Value (private)"), the league, the dividend yield of a private
  company and the directors' listing rule all use the private value. A company that ends leaves a `RetiredFounder` (names, colour, net
  worth = fortune incl. any payout, calendar year, `FounderExit`); 64 are kept, the poorest drops.

**Commands** (validated by the same quote the queries return; test run = execution):

| Command | Parameters | Actions |
|---------|------------|---------|
| `CMD_STOCK_CAPITAL` | `StockCapitalAction action, int64_t amount` | `Ipo`, `Issue`, `Buyback` (amount = shares), `InjectFortune` (money), `SetDividend` (`SharePrice` units per share) |
| `CMD_STOCK_TRADE` | `StockTradeAction action, CompanyID issuer, ShareCount shares` | `Buy`, `Sell` against the public float |
| `CMD_STOCK_CONTROL` | `StockControlAction action, CompanyID target` | `Merge`; tender offers belong here (a new action, plus parameters) |

Errors: `GetStockRefusalMessage(refusal)`; short cash gives upstream's "not enough cash, requires …".

**Queries** (`stock_func.h`): `IsStockExchangeEnabled()`, `GetStockQuote()` (price, previous close,
day change, fair value, book value per share, market cap, P/E, dividend and yield, record),
`GetStockShareholders()`, `GetStockPortfolio()`, `GetStockStakeLevel()`, `GetStockPriceHistory()`,
`QuoteStockCapitalAction()` / `QuoteStockTrade()` / `QuoteStockMerger()` (refusal reason or exact
terms), `GetStockCapitalActionRange()` / `GetStockTradeRange()` (the amounts accepted now, including
what the cash pays for), `GetFounderFortune()`, `GetFounderNetWorth()`, `GetStockHoldingsMarketValue()`,
`GetRetiredFounders()`, `GetRetiredFounderName()`, `GetRetiredCompanyName()`. Capital and merger
quotes walk the vehicles: call them on demand, not every frame.

Added for the windows (M1-D), all pure on the model and unit-tested:
* `StockRange::refusal`: an empty range says **why** (the refusal of the smallest candidate amount),
  so a disabled button can explain itself without probing amounts.
* `PreviewStockCapitalAction()` / `PreviewStockTrade()` / `PreviewStockMerger()` → `StockOrderPreview`:
  the quote plus what the action leaves behind (shares outstanding and founder's share afterwards,
  the trader's stake and level, the fortune afterwards, the founder's dividend income and the yield,
  a merger's founder payout and the cash and loan the acquirer takes over, the threshold crossings).
  The model executes the action **on a copy of itself** (`StockMarket::Preview…()`), so a preview
  is exactly what the execution does (`corporate_stock_market.cpp` checks every field).
* `GetStockQuote()` also gives `earnings_per_share` and `earnings_multiple` (the valuation's multiple).
* `GetStockStakeShare()` (a holding as a share, rounded down like every stake), `GetStockStakeThreshold()`,
  `GetFounderStakeValue()` (net worth = fortune + this), `GetStockPriceHistoryCapacity()`.
* `GetStockRefusalReason()`: the refusal as a sentence with the exchange's own limits filled in
  ("A listing needs 2 full years of accounts.") for windows and tooltips; `GetStockRefusalMessage()`
  stays the command's error.
* `GetStockPriceString()` and `GetSharePriceIn/FromLocalHundredths()`: share prices in the player's
  currency with two decimals (`{CURRENCY_LONG}` has none); used by the windows and the news.

**News policy** (`stock_news.cpp`, the only place that decides what is said). Public items
(`NewsType::Economy`): every listing; stakes by the level the newspaper last *reported*
(`GetAnnouncedStakeLevel()`): growing past a threshold is reported at once, shrinking only below 80 %
of the reported threshold (`STOCK_NEWS_STAKE_HYSTERESIS`), so a wobble makes one item; control is
exact both ways. Which changes are news (`IsStakeNewsworthy()`): from 25 % (`STOCK_NEWS_MIN_THIRD_PARTY_LEVEL`)
every change; below that only a growing stake that concerns the local company (its own stakes and
every stake in it). Advice (`NewsType::Advice`, local company only, plan §2): the first time a
rival reaches a level in it (what the rival can do there, and the defences; later crossings of that
level get the short item), a contender or controller falling back, the first month it may list
(what a listing gives and costs), a dividend missed for lack of cash, its takeover. Memory of what
was reported is local display state, not saved: after a load it is seeded with the savegame's
stakes, so loading announces nothing. Every change of a reported level is logged at debug level 1
(`Stock news: … : newspaper | advice to the local company | not news`), so a headless game shows what
any company would have been told. A 25-year game with four AI directors (`dev/smoke.cmd 25 4242`):
65 threshold crossings (each was an item before) are 57 changes of a reported level (hysteresis),
which give 1 public item; had one of the companies been the local one, rivals' stakes in it would
have made 4 to 14 items in 25 years (the full advice only the first time per level), mostly
opportunists buying 5 % and selling out again.

`PostStockNewsSample()` posts each kind of item with sample values, for layout checks (the tour).

**Off** (`corporate.stock_exchange`, new-game only, default on): every action is refused with
`ExchangeDisabled`, prices stand still, valuations still run monthly so the net worth is the
private value. **Saves**: `CPSM` (one entry per company: registry, prices, valuation, dividend record,
allowances, monthly volumes, profit adjustments, fortune, histories), `CPSF` (retired founders);
`CSV_STOCK_EXCHANGE`. Savegames without them (stock, M0, M1-A) start every company unlisted with
founder shares only, valued from the game state; a complete save loads unchanged. M1-B saves kept
the volume of the current day as `traded_today`; it is skipped on load (`CSV_FINANCE_DIRECTOR`), so
such a save starts its month with the whole volume.

**How to test.** `./build/openttd_test.exe "[corporate]"`: `corporate_stock_calc.cpp` (formulas),
`corporate_stock_market.cpp` (scenarios on the model, with exact conservation of money and the
round-trip and manipulation tests), `corporate_stock_shell.cpp` (commands with real companies, the
ledger, upstream's company value). In a real game: fetch WrightAI (see Traps) into
`build/stock_scenario/ai`, then `sh dev/stock_scenario.sh` (prints `STOCK SCENARIO OK`; ~1.5 min): eight
headless years with IPOs, monthly stake building, issues, an injection, dividends and a merger through
`DoAcquireCompany()`, then save → load → save must give an identical level-2 dump. Twelve extra AIs
fill every slot in the last month of the first four years, so the loaded game has no slot for a
human company and the local player plays company 1, which the merger takes over (the spectator
fix, with assertions on). The finance directors are off there (`[corporate] finance_director =
false` in its `openttd.cfg`). Logs and saves are in `build/stock_scenario/runs/`. By hand: `stock` in the console (`stock` alone prints the usage;
company ids as in the company list; `max` takes the largest amount allowed now). An M1-A save prints
`Stock: N companies without stock data start unlisted` at debug level 1.

## Finance director (`finance_director_func.h`)

Script AIs know nothing of the corporate layer; every AI company gets a built-in finance director
that acts on the exchange through the same commands a player posts.

| File | Role |
|------|------|
| `finance_director_type.h` | Personalities, aggression levels, `DirectorSnapshot` (what a director sees), `DirectorAction` (kind, amount, reason, the figure behind it), `DirectorMemory`, `DirectorState` |
| `finance_director_balance.h` | Every tunable: one row per personality (`_director_profiles`), one per aggression level (`_director_aggression_profiles`), the reserve, dividend, raid and defence constants |
| `finance_director_calc.h/.cpp` | **The rules.** `DecideDirectorActions(snapshot)` is a pure function; `DirectorReview` applies the rules in order, one method each, each with a comment saying why. Also the spare-cash and threat assessments, the cost estimates and the log text |
| `finance_director.cpp` + `_base.h` | **The shell.** Personalities at founding, the monthly review of every AI company, execution of the actions as commands, diagnostics, lifecycle |

**Decide → act.** Once a month (`economy_month`, after the stock exchange renewed the monthly
volumes and valued the companies) the shell builds a `DirectorSnapshot` for each AI company in
company order: its accounts (cash, loan, maximum loan, operating costs), its quote, shareholders,
fortune and the amounts the exchange accepts now (`GetStockCapitalActionRange()`), every other
company's quote, shareholders, the director's holding, what it may buy or sell
(`GetStockTradeRange()`) and, when it controls one, the merger quote; the climate, the setting, the
memory and one `Random()`. `DecideDirectorActions()` returns the actions and the new memory. The
shell quotes each action again, executes it with `Command<>::Do()` as the company (see the command
recipe, item 8) and logs it. Each director sees what the directors before it did this month. The
rules keep every action within the snapshot's ranges, so a refusal (logged as `refused (reason)`)
is a bug in the rules.

**Rules, in order** (`DirectorReview::Run()`): 1 liquidity (a dividend whose payout exceeds the spare
cash plus half the reserve is cut; investments are sold when the business needs cash), 2 defence
(by threat level: injection, buyback, dividend rise), 3 board meeting (quarterly, staggered by
company index: listing, follow-on issue, dividend policy), 4 buyback of cheap shares (at the board
meeting), 5 raid (toehold, stake towards control, merger), 6 investments (sell dear holdings, buy
the cheapest rival).

**Spare cash** = cash − loan − reserve, the reserve being half the maximum loan or two quarters of
operating costs, whichever is more. Borrowed money is never spare: script AIs sit on large loans
while they build. The review's budget starts at the spare cash less the next quarter's dividend;
every purchase, buyback and merger (net of the target's cash and loan) comes out of it. A company
is *short of capital* with negative spare cash and at least 75 % of its maximum loan used (it lists
or issues), and *needs cash* when short of capital or below its reserve (it sells investments).

**Personalities** (drawn at founding among those the fewest other AIs have, so three AIs are one of
each; older saves derive one from the founder's saved name, `president_name_2`, without the RNG):

| | Conservative | Opportunist | Raider |
|-|--------------|-------------|--------|
| Listing | when calm, after 6 months; 15 % | when shares are dear (≥ 13×); 30 % | at once; 40 % |
| Issues | for capital only; founder ≥ 60 % | also the yearly allowance in a dear market (≥ 15×); founder ≥ 45 % | for capital only; founder ≥ 55 % |
| Dividends | 50 % of earnings, kept through dips | 25 %, trimmed with earnings | 10 % |
| Buybacks | in defence | also when ≥ 5 % below fair value | in defence |
| Investing | dividend payers at or below fair value, < 5 %, sold at +15 % | ≥ 3 % below fair value, ≤ 15 %, sold at +4 % | ≥ 5 % below, ≤ 10 %, sold at +8 % |
| Raids | never | bargains (≥ 10 % below fair value) when aggressive | founder and other companies < 50 %: towards 51 %; < 60 %: a toehold of 25 % |
| Defence from | contest (≥ 10 % that could win): injection, buyback, dividend | serious (≥ 25 %): injection, buyback | disclosure: buyback; contest: injection |

**Listing pays or is needed.** A director short of capital lists, and a raider lists at once (both
for the capital). Otherwise it lists only when the listing pays the founder: the founder's stake at
the fair value after the IPO (with its net proceeds, over the larger number of shares) must be worth
at least `DIRECTOR_MIN_LISTING_GAIN` (1 %) more than at the private value now
(`DirectorReview::GetListingGain()`; the log shows the figure). The listing removes the private
discount on the earnings value and costs the IPO discount and fee on the new shares (a 15 % IPO
gains 0.5 % per 10 % of the value that is earnings value, less 1.9 %), so a conservative lists without
need only when at least ~60 % of its company's value is earnings value, an opportunist's 30 % IPO
pays only for a company that is almost all earnings value (a leveraged one; otherwise it lists for
capital), and a company that is mostly book value stays private whatever its patience.

**Aggression** (`corporate.ai_finance_aggression`): passive — nobody raids; normal — raiders raid AI
and human companies, trading at most 5 % above fair value, with up to 80 % of the spare cash;
aggressive — 15 % and 100 %, and opportunists raid bargains. `corporate.finance_director` switches
the directors off (they keep what they hold). The board meeting staggering: company `c` meets in
months where `(month + c) % 3 == 0`.

**Add a behaviour.** A new `DirectorReason` (and, for a new command, a `DirectorActionKind` with its
mapping in `QuoteDirectorAction()` / `ExecuteDirectorAction()`), a method of `DirectorReview` with a
comment saying why it acts, called from `Run()` at its place in the order; its tunables in
`finance_director_balance.h` (a profile column if personalities differ); spend only through
`Buy()`, `BuyBack()`, `SetDividend()` or the budget; keep amounts within the snapshot's ranges;
describe it in `DescribeWhy()`; test it in `corporate_finance_director.cpp` (the property test checks
every decision against the spare cash and the ranges). Data the rule needs goes into the snapshot,
gathered in `finance_director.cpp` from `*_func.h` queries only.

**Read the log** (debug level 1; `dev/smoke.cmd` writes `build/smoke/newgame.log`):

```
Director 3: personality Raider                          (at founding)
Director 3 (Raider): buys 480 of company 1 at 212.50 - raid: stake 31% after the purchase, spare cash 1.2M
Director 1 (Opportunist): sets the dividend to 1.24 (was 0.99) - earnings 285k allow 25% payout, spare cash 499k
Director 1957: company 3 (Raider, NoNoCAB): cash 2.1M, loan 0, reserve 150k, spare 1.9M, listed founder 60.00%, fortune 0, net worth 2.3M, holdings 1.7M, raid target 1
```

One line per executed action: what (with the exchange's price) and why (the rule and its figure:
gap to fair value, stake, payout ratio, spare cash). Once a year one line per company with the
director's view of it (`raid target 255` = none). The exchange's own lines (`Stock: …`) show the
executions, threshold crossings and mergers. `grep -a "Director [0-9]* (" newgame.log` lists the
actions; `grep -a "Director 19"` the yearly lines. Debug level 2 dumps the loaded director states.

**Saves**: `CPFD` (per company: personality, raid target, months eligible, months since the last
dividend cut and defence), `CSV_FINANCE_DIRECTOR`.

**Multiplayer.** The review runs in the game loop on every client from game state only (company
order, `is_ai`, the game RNG, the game settings) and executes with `Command<>::Do()`, so every
client executes the same commands in the same tick; nothing goes over the network and nothing
depends on the local company. Only the news of a takeover of the local company is worded for the
local player.

## GUI recipes (`corporate_gui.h`, `*_gui.cpp`)

| File | Role |
|------|------|
| `corporate_gui.h` | Entry points: `Show…Window()`, the Corporate menu, `StockOrder` |
| `corporate_gui_common.h/.cpp` | **Shared helpers**: number formats, tables of figures, colour icons, the price chart, the shareholder bar |
| `corporate_toolbar_gui.cpp` | The Corporate menu |
| `stock_exchange_gui.cpp` | Stock exchange: sortable list (`WC_STOCK_EXCHANGE`, number 0) |
| `company_shares_gui.cpp` | Shares of one company: figures, chart, shareholders, order buttons (`WC_COMPANY_SHARES`, number = company) |
| `stock_order_gui.cpp` | The order dialog (`WC_STOCK_ORDER`, number 0, child of a shares window) |
| `climate_gui.cpp` | Economy (`WC_ECONOMIC_CLIMATE`) |
| `founders_league_gui.cpp` | Founders' league, the score (`WC_FOUNDERS_LEAGUE`) |
| `corporate_gui_console.cpp` | Console command `corporate`: `open`, `close`, `view`, `found`, `rename`, `give`, `tour` (`corporate` alone prints the usage) |

**Window skeleton.** Copy `climate_gui.cpp` for a small window, `stock_exchange_gui.cpp` for a
sortable list, `company_shares_gui.cpp` for a window per company with buttons.
1. Widget enum `WID_XX_…` in `src/widgets/<sys>_widget.h` (a fork file; add it to
   `src/widgets/CMakeLists.txt` with `# MAGNATE:`), a `WC_…` before `WC_INVALID` in `window_type.h`
   (tagged; full rebuild), the `.cpp` in `src/corporate/CMakeLists.txt`.
2. `static constexpr std::initializer_list<NWidgetPart> _nested_…_widgets`: a caption row (CLOSEBOX,
   CAPTION with `STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS`, SHADEBOX, DEFSIZEBOX if resizable, STICKYBOX),
   panels, a RESIZEBOX. GREY for finance windows, BROWN for leagues, as upstream. Padding from
   `WidgetDimensions::unscaled` (`sparse` around content, `framerect` inside panels; `sparse_resize`
   has no bottom padding).
3. `static WindowDesc _…_desc(WDP_AUTO, "corporate_<name>", 0, 0, WC_…, WC_NONE, {}, widgets)`; the ini
   key keeps the player's window size. `ShowFooWindow()` = `AllocateWindowDescFront<FooWindow>(desc, number)`.
4. `struct FooWindow : Window`: the constructor queries, then `CreateNestedTree()`, sets selections
   (`NWidgetStacked::SetDisplayedPlane`), `FinishInitNested(number)` (or `InitNested()` when nothing
   needs the tree first). `UpdateWidgetSize()` measures the real data with `GetStringBoundingBox()`
   and `ScaleGUITrad()` (columns: the widest cell or a `GetParamMaxValue()` sample, whichever is
   wider). `DrawWidget()` draws cached data only. `GetWidgetString()` gives dynamic texts (captions
   with parameters, labels of buttons); upstream asks it for every widget with an index.
   `OnResize()` sets scrollbar capacities. `OnInvalidateData(data, gui_scope)` returns unless
   `gui_scope`, queries again and calls `SetDirty()`, or `ReInit()` when the layout must change
   (another number of rows, a value grown wider than its column).
5. Text: captions `{WHITE}…`, buttons and tooltips `{BLACK}…`; labels and values without colour codes,
   drawn in `TC_GOLD` (label) and `TC_WHITE` (value) on grey, as the company window; numbers
   right-aligned; every number with its unit; one decimal for multiples, two for percentages and
   share prices (`corporate_gui_common.h`). Tables of figures (`DrawCorporateFigures()`) step by
   `GetCorporateFigureLineHeight()`: the font's height plus `vsep_normal`, as upstream spaces lines of
   figures; a bare font height packs the descenders of one line onto the next.

**Conventions.**
* Read through `*_func.h` only; change state only by posting commands
  (`Command<CMD_STOCK_TRADE>::Post(STR_ERROR_STOCK_ACTION_FAILED, …)`). No rule or number is derived
  in a window: what is missing becomes a query (pure, tested) in the system's query layer.
* Query once per invalidation and keep the result; capital quotes, ranges and previews walk the
  vehicles. Never refresh from `OnGameTick()` or a timer.
* The local company can change (cheat, network, takeover): a window remembers the `viewer` it queried
  for and refreshes in `OnPaint()` when `_local_company` differs, as upstream's finances window does.
* A window per company has the `CompanyID` as window number and `owner` (caption in the company's
  colour); it closes itself in `OnInvalidateData()` once the company is gone (a merger's
  `ChangeWindowOwner()` moves `owner`, so `CloseCompanyWindows()` misses it).
* Dialogs: parent = the window they came from (they close with it); one at a time:
  `CloseWindowById(WC_…, 0); new …`.
* A disabled button explains itself in `OnTooltip()` (hover tooltips reach disabled widgets): the
  action, then "Not possible now: " + `GetStockRefusalReason()`.

**Invalidation** (the systems tell the windows; nothing polls):

| Who | When | Window classes |
|-----|------|----------------|
| `stock.cpp` `InvalidateStockWindows()` | each daily price step (exchange open), month, quarter, year; every executed action; a company created, merged or removed | `WC_STOCK_EXCHANGE`, `WC_COMPANY_SHARES`, `WC_STOCK_ORDER`, `WC_FOUNDERS_LEAGUE` |
| `climate.cpp` `AdvanceClimate()` | monthly | `WC_ECONOMIC_CLIMATE` (the exchange's climate strip follows with the stock month) |

A new system adds an `Invalidate…Windows()` to its shell, called where its state changes, and
`InvalidateWindowClassesData()` for each class of its windows.

**Add a Corporate menu entry**: a value in `CorporateMenuEntry` (negative, below -100: the entries
join upstream's graphs menu on split toolbars, whose values are -1…-9 and league IDs), a line in
`GetCorporateToolbarMenu()`, a case in `HandleCorporateToolbarMenu()`. Nothing in `toolbar_gui.cpp`
changes. How the button is wired: `WID_TN_CORPORATE` comes after `WID_TN_SWITCH_BAR` (upstream's
numbers index the proc tables and the consecutive `STR_TOOLBAR_TOOLTIP_…` strings), so its tooltip is
set explicitly; it is in `arrange_all` only (split layouts have exactly N buttons per row), and on a
split toolbar its menu is appended to the graphs menu, as upstream does with the league; it is
disabled while the corporate layer is off; Ctrl+E (`hotkeys.cfg`: `corporate`) opens the first entry.

**Charts.** Upstream's `BaseGraphWindow` lives inside `graph_gui.cpp` (no header), keeps 24 points
per dataset and labels company-statistics quarters; reusing it would mean moving some 650 lines of
upstream into a header. `DrawStockPriceChart()` (`corporate_gui_common.cpp`) draws in its style
instead: the same background and grid colours (`GREY_SCALE(2/3/5)`), small-font labels, the player's
`graph_line_thickness`, the company colour at `SHADE_LIGHTER`; a price axis on round steps in the
player's currency; month names (daily series) or years (monthly) on the time axis; a dashed
reference line (today's fair value); a young listing fills the right-hand part only. Reuse it for
any series of prices.

**Order dialog pattern** (`stock_order_gui.cpp`): (1) the range the exchange accepts now
(`GetStock…Range()`; empty → its refusal); (2) the amount: a default (the middle of the range, the
current dividend), typed (`QueryString`; money in the player's currency, divided by the rate as
upstream's "give money" does; prices with two decimals) or chosen with a slider over the range;
(3) every change and every invalidation quotes again with `Preview…()` and shows a table of terms
and consequences and a verdict: the refusal in red, a warning in orange (the founder giving up the
majority, a dividend today's cash does not cover), a note otherwise; an action refused before it is
priced shows its labels with "-"; (4) confirm is enabled only for an allowed quote, posts the command
with exactly that amount and closes the dialog. A new order: a `StockOrder` value, a row in
`_stock_order_texts` and `_stock_order_descriptions`, and a case in `GetRange()`, `Requote()`,
`BuildTerms()`, `BuildTermLabels()` and `PostOrder()`.

**Visual verification** (GUI code that was never rendered is wrong in ways the source does not show):

```sh
sh dev/stock_scenario.sh    # once: build/stock_scenario/runs/f.sav (needs WrightAI, see Traps)
sh dev/gui_scenario.sh      # ~30 s headless: build/gui_scenario/gui.sav, a listed human company with a
                            # rival on its register and a stake in it, a retired founder, a long name
sh dev/gui_screens.sh       # ~20 s, the real game, minimised: build/gui_screens/screenshot/magnate_NN_<step>.png
sh dev/gui_screens.sh build/gui_scenario/gui.sav build/gui_screens_200 200   # at 200 % interface scale
sh dev/gui_crash_test.sh    # ~15 s headless, assertions on: every window and dialog open for thousands
                            # of ticks as the human company, a spectator, another company, exchange off
```
`gui_screens.sh` loads the save with a start script `corporate tour`: a real-time timer (it runs
while the game is paused) shows each step of `BuildTour()` (`corporate_gui_console.cpp`) and takes a
screenshot with `MakeScreenshot(SC_VIEWPORT)` on the next interval, then quits. Add a step there for
a new window or dialog. Look at the PNGs with the Read tool; crop and enlarge with PIL to check
alignment. Why it is built this way: `MakeScreenshot()` is queued on the main thread, so several
windows opened in one console script all end up in one picture; the game window can stay minimised
(the game draws into its own buffer); each screenshot's "saved" message box is closed before the
next; news items slide in, so their steps wait longer (`TOUR_NEWS_WAITS`); upstream's finances window
opens by itself at a new year and is closed too. AI scripts rename their companies after a load, so
the long-name check renames the human company.

## Traps

* **Assertions are on** in the dev build (`-DOPTION_USE_ASSERTS=ON` in `dev/build.cmd`), but release
  builds may have them off: never rely on `assert` for validation. A failed assertion opens a
  message box, also in `openttd_test` and in headless runs, and **the process then waits for ever**:
  a test or a headless run that never finishes is most likely an assertion. Pools assert that
  `CanAllocateItem()` was asked before every `new` (`REQUIRE(Company::CanAllocateItem())` in tests).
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
* Debug levels used: 0 = data damage (also a broken invariant of the stock market, a director's
  command failing after its quote was accepted), 1 = lifecycle (company founded/removed/merged,
  after load, a director's personality), the climate (phase changes, one line per year), the stock
  exchange (every action, threshold crossing, missed dividend, one line per company per year) and
  the finance directors (every action with its reason, a refused action, one line per company per
  year), 2 = loaded ledger summary, full stock dump and director state per company, paid
  dividends, 4 = every ledger flow, 5 = periodic dispatch, 6 = per subsystem.
* With `-c <cfg>` the personal directory is the config file's directory (the smoke run relies on it).
* `ResizeWindow()` with a delta that is not a multiple of the window's resize step asserts: resize
  by whole `w->resize.step_height` rows, as dragging the resize box does.
* Scheduled console scripts (`schedule on-next-calendar-month`) run **inside the game loop**, where
  `_current_company` is not the local company: `SetLocalCompany()` asserts there (`corporate view`
  refuses; use it from the console or `scripts/game_start.scr`).
* A headless new game (`-vnull -g`) has no human company; loading a single-player save with a free
  slot gives the player a new, human one (the stock scenario's `e.sav` and `f.sav` have it in slot 1).
* Editing an upstream (CRLF) file with a script that reads it in text mode and writes `\n` turns the
  whole file into LF: write bytes, or use the Edit tool.
* Rebuild triggers (full or near-full): `english.txt`, `settings_type.h` and anything it includes
  (`corporate_settings_type.h`), `command_type.h`, `timer_game_common.h`, `debug.h`, `company_type.h`,
  any CMake compile definition (e.g. `PERSONAL_DIR`).
* Strong types (`ShareCount`, `SharePrice`, `BasisPoints`) delete unary minus and `*`, `/` with their
  base type: write `BasisPoints{-x.base()}`, `shares.base() * 2`.
* `printf`/`fprintf` are banned by `safeguards.h`; use `Debug(corporate, 0, …)` for temporary prints.
* **Unit tests cannot run code that formats company names** (`GetString(STR_COMPANY_NAME, …)`):
  without a language pack it does not return. Upstream's `DoAcquireCompany()` (its
  `CompanyNewsInformation`) does that, so a merger is verified headless, not in `openttd_test`. Fork
  code that formats names for news checks `_game_mode == GM_MENU` first (the test binary runs as the
  title screen).
* Headless console scripts: `scripts/game_start.scr` runs while a loaded game is still paused
  (`PauseMode::SaveLoad`), so MoneyManagement commands posted from it fail; `schedule
  on-next-calendar-month <file>` runs a script at the next month (one scheduled script at a time; a
  script may schedule itself). Console output (`IConsolePrint`) is invisible with `-vnull`; the
  console command `script <file>` logs it to a file.
* AIs for headless games: the default names of `dev/fetch_ais.py` (SimpleAI, AdmiralAI) import
  library versions the content service no longer offers and die at once. WrightAI has no
  dependencies and earns money (`python dev/fetch_ais.py --dest <dir>/ai WrightAI`; with `-c
  <dir>/openttd.cfg` the game finds `<dir>/ai`). It cannot continue after a savegame load (its own
  bug, "the index doesn't exist"), but its vehicles keep earning.
* Reproducible headless games: which AI an empty slot gets is drawn with `InteractiveRandom()`, so two
  games with the same seed differ unless `[ai_players]` names the AIs. Script AIs restart from
  scratch after a load, so a game continued from a save differs from one played through; without AI
  scripts available (a copy of the binary with only `lang/` and `baseset/`) every AI company runs
  upstream's idle dummy AI and a loaded game continues exactly (`dev/determinism_check.sh`).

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
# Judge the finance directors: 25 headless years with four AIs (about 3 minutes); the AIs come from
# build/ai (python dev/fetch_ais.py --dest build/ai CluelessPlus NoNoCAB WrightAI).
cmd.exe //c "dev\\smoke.cmd 25 4242"
grep -a "Director\|Stock: stake of\|merges\|misses\|refused" build/smoke/newgame.log
sh dev/stock_scenario.sh                               # STOCK SCENARIO OK; needs WrightAI in build/stock_scenario/ai
sh dev/determinism_check.sh [seed]                     # DETERMINISM CHECK OK (~5 min): same seed twice, and play-through
                                                       # versus save -> load in the middle, must end in identical states
sh dev/gui_scenario.sh && sh dev/gui_crash_test.sh     # GUI SCENARIO OK, GUI CRASH TEST OK
sh dev/gui_screens.sh                                  # GUI SCREENS OK; look at build/gui_screens/screenshot/*.png
grep -a "Stock news:" build/smoke/newgame.log          # what the newspaper made of every stake change
```

A stock save prints `corporate save version 0` and `opened empty ledgers for N companies`; a fork
save prints its version and the per-company ledger summary. M0 verified both, including a non-zero
ledger surviving save → load → save (with a temporary booking hack, since M0 has no money flows yet).
`regression/regression/test.sav` (upstream's regression game) is a stock save at hand. With the
climate, a stock or M0 save prints `no climate data in the savegame`, and a reloaded M1 save prints
the climate it was saved with (`Climate after load: …`).
