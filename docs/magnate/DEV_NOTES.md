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
| `src/corporate/bank_*`, `credit_*`, `bank.cpp`, `credit_market.*` | Banks, credit ratings and the balance sheet (see "Banking and credit") |
| `src/corporate/bond_*`, `company_loan_*`, `offer_*`, `lien_*`, `pledge_*`, `auction_*`, `debt_*` | Bonds, loans between companies, the offer protocol, liens, auctions and the debt market that ties them to the banks (see "Debt instruments") |
| `src/corporate/insolvency_*`, `insolvency.cpp`, `restructured_loan_*` | The insolvency ladder: arrears, restructuring, probation, liquidation; restructured loans (see "Insolvency") |
| `src/corporate/tender_*`, `tender.cpp` | Tender offers: the announced, financed, contestable bid for a listed company's shares (see "Tender offers") |
| `src/corporate/corporate_text.h/.cpp` | Plain-text numbers for logs and the console (`FormatLogPrice/Money/Percent/Multiple`) and `ParseDecimal()` (console and order dialog) |
| `src/corporate/corporate_gui*.h/.cpp`, `*_gui.cpp` | Windows of the corporate layer and the Corporate menu (see "GUI recipes") |
| `src/widgets/stock_widget.h`, `climate_widget.h` | Widget enums of the fork's windows |
| `src/saveload/corporate_sl.cpp` | Chunks `CPHD` (header), `CPLG` (ledger), `CPCL` (climate), `CPSM` (stock market), `CPSF` (retired founders), `CPFD` (finance directors), `CPBK` (banks and ratings), `CPDM` (debt market counters), `CPBO` (bonds), `CPCO` (loans between companies), `CPLO` (loan offers), `CPLI` (liens), `CPAU` (auctions), `CPRL` (restructured loans), `CPIN` (the insolvency court), `CPTB` (tender book counter), `CPTO` (tender offers), `CPTC` (failed bidders waiting) |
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
| `economy.cpp` `CalculateCompanyValue()` | `value += CorporateGetFinancialAssetsValue(c->index);` | Shares a company holds (at market value) and its loans to other companies (at what they are worth to it) count in upstream's company value, hence in the bankruptcy sale price and the value history. Stored prices and ratings: no recursion. (M2-B1 renamed it from `CorporateGetShareholdingsValue`.) |
| `economy.cpp` `CalculateCompanyValue()` | `if (including_loan) value -= CorporateGetDebtBesidesLoan(c->index);` | The company value counts every debt besides upstream's (Crown) loan: the other banks', bonds, loans from companies; the bankruptcy sale price (`including_loan` false) leaves every debt out, as upstream leaves its loan out. (Renamed from `CorporateGetBankDebt`.) |
| `economy.cpp` `CalculateHostileTakeoverValue()` | `value += CorporateGetDebtBesidesLoan(c->index);` | Upstream's buyer pays the loan off; the other creditors too. |
| `economy.cpp` `UpdateCompanyRatingAndValue()` | `_score_part[owner][SCORE_LOAN] -= CorporateGetDebtBesidesLoan(owner).base();` | The performance rating's loan part sees the total debt. |
| `economy.cpp` `CompaniesPayInterest()` | `if (CorporateOwnsLoanInterest()) yearly_fee = 0;` | While banking is on, the Crown Savings Bank (`bank.cpp`) charges the loan's and the overdraft's interest at its variable rate, daily accrued, as `EXPENSES_LOAN_INTEREST` (`BookCorporateLoanInterest()`); upstream's own charge is zeroed after it computed the overdraft part, so the station property fee on the next line stays. |
| `company_gui.cpp` `GetWidgetString()` (+ include) | `if (CorporateOwnsLoanInterest()) return CorporateGetLoanInterestRateText(...)` | The finance window's "Loan Interest" line shows this month's Crown rate ("2.25% (variable)") instead of the fixed setting. |
| `company_gui.cpp` finance window (3 lines), `widgets/company_widget.h` (`WID_CF_BALANCE_SHEET` last) | a "Balance sheet" button after "Infrastructure": the widget, its click (`CorporateShowBalanceSheet()`), disabled unless `CorporateHasBalanceSheet()` | The window's "Loan" is only the Crown's: the balance sheet (`balance_sheet_gui.cpp`) lists every debt. The button row is upstream's, shown for the local company only; other companies' balance sheets open from their banking windows. |
| `misc_cmd.cpp` `CmdIncreaseLoan()`, `CmdDecreaseLoan()` (+ include) | `CorporateOnLoanChanged(c->index, ±loan)` after `InvalidateCompanyWindows()` | Upstream's loan is the Crown Savings Bank's. A draw is borrowing and is reviewed as a draw at the other banks is (`ReviewCrownBorrowing()`: the grade can only fall; the finance window, the banking window's Crown order and scripts all post this command; until the M2 engineering review nothing reviewed it, so a company could repay before a quarterly review, be upgraded and borrow it all back). The company's banking windows query it again (`InvalidateCompanyCreditWindows()`), also while the game is paused. Draws the banks make themselves (`MoveCrownLoan()`) were reviewed with their settlement. |
| `economy.cpp` `DoAcquireCompany()` | `static` removed | The stock exchange's merger reuses upstream's acquisition (news, script events, transfer of vehicles, stations, tiles, town ratings, `delete c`). Declared in `stock.cpp`. |
| `economy.cpp` `CmdBuyCompany()` | `if (hostile_takeover && CorporateBlocksHostileTakeover()) return …;` | With the exchange open, upstream's hostile takeover (buy an AI outright) is refused: control is bought through shares. Bankruptcy sales still work. |
| `command_type.h` before `CMD_END` | `CMD_STOCK_CAPITAL`, `CMD_STOCK_TRADE`, `CMD_STOCK_CONTROL`, `CMD_BANK_FACILITY`, `CMD_BOND`, `CMD_COMPANY_LOAN`, `CMD_COLLATERAL`, `CMD_INSOLVENCY`, `CMD_TENDER_OFFER` | The three commands of the exchange; the banks' one; the debt instruments' three; the court's one; tender offers' one. |
| `command.cpp`, `network/network_command.cpp` | `#include "corporate/stock_cmd.h"`, `#include "corporate/bank_cmd.h"`, `#include "corporate/debt_cmd.h"`, `#include "corporate/insolvency_cmd.h"`, `#include "corporate/tender_cmd.h"` | Both build tables over every `Commands` value from `CommandTraits`. |
| `company_cmd.cpp` `GetAvailableMoney()` and `CheckCompanyHasMoney()` | `... - CorporateGetReservedMoney(company)` | Cash held in escrow for a tender offer stays in the bidder's accounts (its balance sheet and valuation count it) but nothing may spend it: upstream's building and vehicles, scripts, and every corporate action (which all read `GetAvailableMoney()`). Zero while the corporate layer is off. |
| `console_cmds.cpp` `IConsoleStdLibRegister()` end (+ include) | `CorporateRegisterConsoleCommands()` | Developer console commands `stock`, `bank`, `debt`, `insolvency` and `corporate`. |
| `economy.cpp` `CompanyCheckBankrupt()` first line | `if (CorporateOwnsBankruptcy()) return;` | While banking is on the insolvency ladder decides what happens to a company that cannot pay (see "Insolvency"); upstream's countdown, sale offer and deletion never run. With banking off upstream's bankruptcy is untouched. |
| `economy.cpp` `ChangeOwnershipOfCompanyItems()` first line | `if (new_owner == INVALID_OWNER) CorporateOnCompanyDissolving(old_owner);` | Every deletion passes here with the company still whole (cash, shares, debts) before upstream clears its money: the court pays out the estate of a company it liquidates (`company_dissolving`), and the safety net settles any other removed company's claims. |
| `economy.cpp` `CmdBuyCompany()` | `if (StringID refusal = CorporateGetCompanyPurchaseRefusal(_current_company); …) return CommandCost(refusal);` | A buyer in arrears or under a court order (proceedings, probation) may not buy a company, a bankrupt one included. |
| `company_cmd.cpp` `CmdGiveMoney()`, after upstream's own check of the loan | `if (StringID refusal = CorporateGetGiveMoneyRefusal(_current_company, amount.GetCost()); …) return CommandCost(refusal);` | Upstream gives only cash beyond its loan; the fork extends that to every debt (banks, bonds, loans from companies) and the escrow of tender offers, and a company in arrears or under a court order gives nothing away (its creditors' money). Before the M2 review only the last rule existed: borrowed money could be handed to a friend before a default, and a loan given back as a gift made the lender's receivable out of nothing. |
| `openttd.cpp` `StateGameLoop()` after `cur_company.Restore()` (+ include) | `CorporateOnStateGameLoopEnd()` | A merger of the local player's company inside the game loop (a finance director, a scheduled console script) makes the player a spectator; the game loop then restores the current company it started with, the absorbed one, and `assert(IsLocalCompany())` would fail. The hook sets the current company to the local company again, as upstream's network command queue does after commands. It also writes the daily digest of the corporate state at desync debug level ≥ 1 (see "Multiplayer check"). |
| `network/network_server.cpp` `NetworkServer_Tick()` | the sync packet is sent **before** the frame packet | Upstream sent the frame first. A client that polls faster than the two packets arrive (the headless client of `dev/multiplayer_check.sh`, whose null video driver never sleeps) played the checked frame before it learnt of the check, missed every check ("Missed frame for sync-test" at `net` level 1), never sent its first ack and was dropped after `max_join_time` ("processing map took too long"). Only the order changed; a GUI client, which reads the network once per tick, gets both packets before it plays the frame either way. `dev/multiplayer_check.sh` is the regression check: without the change its client never joins. |
| `settingentry_gui.cpp` `GetSettingsTree()` | `AddCorporateSettingsPage()` | Page between "Environment" and "Competitors". |
| `window_type.h` before `WC_INVALID` | `WC_STOCK_EXCHANGE`, `WC_COMPANY_SHARES`, `WC_CORPORATE_ORDER` (M2-D1: was `WC_STOCK_ORDER`), `WC_ECONOMIC_CLIMATE`, `WC_FOUNDERS_LEAGUE`, `WC_BANKING`, `WC_BALANCE_SHEET`, `WC_TAKEOVERS`, `WC_COMPANY_LOANS`, `WC_AUCTIONS` (M2-D2) | Window classes of the fork's windows (full rebuild). |
| `news_gui.cpp` `NewsWindow::OnClick()` default case (+ include) | `if (OpenCorporateNewsLink(this->ni->data.get())) break;` | A corporate news item opens the window it is about (`corporate_news.h`): its `NewsItem::data` is a `CorporateNewsLink`, the only other subclass of `NewsAllocatedData` than upstream's `CompanyNewsInformation`. |
| `news_gui.cpp` `NewsItem::GetStatusText()` | `if (dynamic_cast<const CompanyNewsInformation *>(this->data.get()) != nullptr)` instead of `data != nullptr` | Upstream assumed any news data is a `CompanyNewsInformation`; the status bar's ticker read a `CorporateNewsLink` as one and crashed at random (when the ticker happened to show the item: wall-clock timing). |
| `widgets/toolbar_widget.h` after `WID_TN_SWITCH_BAR` | `WID_TN_CORPORATE` | The Corporate button. After the switch bar, so upstream's widget numbers (which index two proc tables and the consecutive tooltip strings) do not move. |
| `toolbar_gui.h` before `MTHK_SIGN_LIST` | `MTHK_CORPORATE` | Hotkey Ctrl+E (`hotkeys.cfg` name `corporate`); the values are not saved. |
| `toolbar_gui.cpp` (12 lines) | include; a lambda each in `_toolbar_button_procs` and `_menu_clicked_procs` (+ `nullptr` for the switch bar); the sprite (`SPR_IMG_BUY_LAND`); the tooltip; `arrange_all`; the graphs menu of split toolbars (`AppendCorporateToolbarMenu`) and its click (`HandleCorporateToolbarMenu`); disabled while the corporate layer is off; the hotkey (case + definition) | See "GUI recipes". The scenario editor's toolbar is untouched: it has no companies. |
| `widgets/CMakeLists.txt` | `stock_widget.h`, `climate_widget.h`, `banking_widget.h`, `corporate_widget.h`, `deal_widget.h` | Widget enums of fork windows are also scanned into the script API's `ScriptWindow`: their prefixes must not clash with upstream's (`WID_BS_` is upstream's build station; the balance sheet uses `WID_BSH_`). |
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
* A scheduled console script (`schedule on-next-calendar-month`) runs in the calendar MONTH timer,
  which fires before every economy timer of the same tick (`StateGameLoop()`): an order it posts on
  the first of a month is in place before that day's economy work (the bank scenario relies on it).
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
* **One vehicle walk per period** (M2 engineering review): `DispatchPeriodic()` opens a
  `StockVehicleValueScope` around all subsystems' callbacks; inside it `GatherCompanyFundamentals(…, Now)`
  takes every company's vehicle value from one walk instead of walking all vehicles per query (the finance
  directors made 20-40 walks per AI company and month, a raider planning a tender offer hundreds). Nothing
  moves, buys, sells or depreciates vehicles during the economy timers except the companies the work merges,
  sells or removes, and the lifecycle hooks drop the values (`InvalidateStockVehicleValues()`). From debug
  level 1 (every scripted check) the scope compares its values with a walk at its end and logs a difference as
  an "inconsistent market", which the scripts fail on. Debug level 3 logs how long each period's work took
  (`Economy month took … us`). Commands of players and scripts and the windows walk
  afresh. A new kind of vehicle change inside the periodic work must call `InvalidateStockVehicleValues()`.

## Recipe: add a subsystem (or hook)

1. State in `src/corporate/<sys>_base.h`: `extern CompanyStateTable<FooState> _foo_states;` (+ globals).
2. In `<sys>.cpp`: `extern const CorporateSubsystem _foo_subsystem{ .name = "foo", .reset = …, .new_game = …, .company_created = …, .company_removed = …, .after_load = …, .economy_day = … };`
   Designated initialisers must follow member order; unused callbacks stay nullptr.
3. Declare it in `<sys>_base.h`; add `&_foo_subsystem,` to `_corporate_subsystems[]` in
   `corporate_hooks.cpp` after every subsystem it depends on. Removal runs in reverse order.
   Table today: ledger, climate, stock, bank, debt, insolvency, tender, finance director.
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
7. Give it a `.dump` callback that writes every piece of its game state as text lines (all values
   that must be equal on every client). The multiplayer check hashes the dumps of all subsystems
   every day; state missing from the dump can desync unseen.
8. A new upstream event: add `CorporateOnX()` to `corporate_hooks.h/.cpp`, a callback member to
   `CorporateSubsystem`, and call it from upstream on one line ending in `// MAGNATE: why`. Include
   `corporate/corporate_hooks.h` on its own tagged line.

## Recipe: move money (ledger)

* Only `BookCorporateCashFlow(company, category, amount)` or `TransferCorporateCash(payer, cat, payee, cat, amount)`
  (`ledger_func.h`). Positive amount = company receives. Never touch `Company::money` directly.
* Interest on bank debt: `BookCorporateLoanInterest(company, interest)` books it as upstream's
  `EXPENSES_LOAN_INTEREST` (the finance window's "Loan Interest" row; upstream adds it to the quarter's
  expenses itself, so the ledger adds no earnings delta) and records `BankInterest`. The principal of
  the Union and Meridian loans is `BankLoans` (Capital, shown as "Other" in the finance window, as an
  IPO's proceeds are); the Crown principal is upstream's loan and moves through `CmdIncreaseLoan()` /
  `CmdDecreaseLoan()`.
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
   under a backup of `_current_company` (`ExecuteDirectorAction()` in `finance_director_act.cpp`), as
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
| `GetCreditAppetite()` | 10'000 = 100 % | 50–125 % | How freely banks lend (scales the Union and Meridian limits). Targets 115/110/85/75/70 %; lags (1/6 of the gap a month, at most 5 %), so it is still falling late in a boom and still low early in a recovery. Averages per phase: 105/110/92/78/72 % |

* Values change only on the first economy day of a month, in the climate's `economy_month` (after all
  upstream monthly timers and after the ledger). A subsystem listed after the climate sees the new
  month's values in its own `economy_month`.
* Off (either setting): every query returns `CLIMATE_NEUTRAL_STATE` — Expansion, 5 %, 12×, exactly 100 %
  demand and credit appetite — and the climate does not advance. `corporate.business_cycle` is `NewgameOnly`: it cannot flip during a game.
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
  `AdvanceClimateMonth()` in `climate_calc.cpp`. A credit crunch overrides the credit appetite's
  target there (or clamps `GetCreditAppetite()`); the banks read nothing else of the climate but the
  base rate.
* The appetite was added with `CSV_BANKING`: an older savegame starts it at its phase's target. Each
  month draws five random numbers now (one more than M1), so a seed gives another game than in M1.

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
total debt (`CompanyFundamentals::debt` = `GetCompanyTotalDebt()`: every bank's loan, M2) +
shareholdings at the issuers' stored *fair values* — the balance sheet's net assets; fair equity = book value + 60 % ×
max(trailing earnings, 0) × multiple; per share at least one penny. A **private** (unlisted)
company is worth the same less `STOCK_PRIVATE_COMPANY_DISCOUNT` (5 %) of the earnings value
(`GetPrivateEquityValue()`; per share `GetPrivateValuePerShare()`, may be zero): the book value counts
in full, so a dividend out of a private company or an injection into it leaves the founder's net
worth unchanged, and a listing gains the founder at most the discount while its IPO discount and fee
dilute: listing is a trade-off, not a jump of the score. The multiple is the climate's
P/E adjusted by the profit trend (±20 %), the dividend record, the credit rating
(`ValuationInputs::credit_adjustment` = `CompanyFundamentals::credit_adjustment`, from
`GetCompanyCreditValuationAdjustment()`: AAA +5 % … BBB 0 … CCC −12 % … D −35 %) and
`reputation_adjustment` (0 until M5). The **dividend record** bonus is 8 % × min(streak, 12) / 12 ×
min(average payout ratio, 50 %) / 50 % (`GetDividendRecordAdjustment()`): three years of paying out
half the earnings earn it in full; a token dividend (payout ≈ 0) earns ≈ 0. A cut or a miss ends the
record (bonus gone) and is market news (below); there is no separate penalty any more, whose
predictable expiry was a sure gain. Earnings are upstream's quarterly profit corrected by
`StockIssuer::profit_adjustments`: minus the exchange's own operating flows (dividends received,
fees), plus the profits of companies absorbed in a merger. Valuations run monthly (one vehicle walk
for all companies), quarterly after the dividends, and for every company an action touched; capital
actions and mergers price off a valuation computed from the game state at that moment.

**Prices** (M1-F; the one definition is `StockIssuer::GetSettledPrice()`). *Settled price* = fair
value × (1 + sentiment); that is the quoted price, the close, the score price and what every
valuation of holdings uses. Order pressure is no part of it: a trade's **price impact** (50 % ×
shares / (float incl. the trade), executed at the midpoint) is the trader's own
(`StockIssuer::pressure[trader]`, within −50 %/+100 %), moves only that trader's next trade in the
same shares and is reset with the monthly volumes. So nobody can lift a score by buying (a buyback,
a friendly purchase), and a large sale leaves no dip for others to buy.
*Market sentiment* (`MarketSentiment`, per company, saved): **mood** + **news**, together within
±25 %. The mood moves daily by noise (±0.2 % in an expansion … ±0.5 % in a depression; one
`Random()` per listed company) and fades by 0.6 % a month, within ±20 %: nearly a random walk, so a
share below fair value is not a bargain for being below fair value. The news part (±10 %) fades by
3 % a month and comes from readable events (`SentimentNewsKind`): a dividend raised (+yield added,
≤ 3 %, only if the earnings cover it) or cut (−1 % − yield removed, ≤ 5 %), missed (−5 %); earnings
against the trend (latest quarter versus the least-squares line through the quarters before it, up to seven,
extrapolated one quarter on, `GetEarningsSurprise()`; beyond ±5 %: ×10 %, ≤ 2.5 %): steady growth or decline
is no news, only a change of pace is;
a disclosed stake whose holder could win control (±1 % per threshold, so in and out nets nothing);
a merger (−3 % for the acquirer). The last three items (24 months) are kept to explain it.
`GetExpectedSentiment(s, 12)` (the *outlook*) is where it goes in a year if nothing new happens.
History: daily closes of 60 days and monthly closes of 240 months (`GetStockPriceHistory`).

*Why so slow.* Any reversion of the price towards fair value that is faster than the fees makes
"buy below fair, sell at fair" a sure gain. `corporate_stock_market.cpp` plays it over 200 seeded
ten-year runs (buy every month while below fair, sell everything at fair): it loses 3.9 % of what
it spent after fees, and 151 of the 200 runs lose. The best remaining edge is deep discounts: buying
once ≥ 10 % below fair and holding until fair gains +1.6 % after fees over ten years (money tied up
for years, less than the lowest base rate pays in one); the fastest readable
recovery, the worst news (−10 %) fading 3 % a month, gains about 3.4 % in a year, ≈ +1.4 % after a
round trip's 2 % fees, and the mood's noise makes it a gamble, not a sure thing.

*Market feel* (M1-F soaks: `dev/smoke.cmd 45` with seeds 4242, 1234 and 777, four AIs each, 495
listed company-years; yearly `Stock YYYY:` lines). Price against fair value: mean |gap| 8–10 %,
a third of the samples within 5 %, 56–72 % within 10 %, the ±25 % bound reached rarely. Prices sit
above fair value on average (+2 % to +8.5 %): the news part is mostly good news in a growing
economy (+4.4 % on average in seed 4242; 11 of 164 samples negative), because a growing company
beats its trailing mean of earnings quarter after quarter and directors raise dividends as
earnings grow. Mispricings beyond 5 % last 5–7 years on average and up to 23–38 years (one
company's mood stayed +10 … +19 % for decades: the mood is nearly a random walk, by design).
Directors trade 0.6–1.2 times per listed company-year (buys on outlook and dividend, sells mostly
"overvalued", some for cash); none missed a dividend, ten cut one because the earnings no longer
covered it; raiders built stakes but no game saw a merger in 45 years; no refused director action,
no broken invariant.

*The trend extrapolated* (M2 review). The bias above came from measuring the surprise against the
trailing mean, which lags a growing company by two and a half quarters. Against the least-squares
line extrapolated one quarter on, steady growth meets its trend (3 % a quarter is 0.5 % short of it,
inside the 5 % that is no news). `corporate_stock_market.cpp`, "steady growth is no news", plays 200
seeded ten-year runs of a company whose profit grows by +3 %, 0 % or −2 % a quarter with ±10 % noise
(no dividend, the mood held still so the news part is what is measured): the mean gap of price to fair
value was +5.96 %, +0.07 % and −3.71 % against the trailing mean, and is +0.53 %, +0.19 % and +0.41 %
now (the test bounds it at 0.75 %); with the mood moving, the same seeds give −0.19 %, −0.54 % and
−0.32 % (the mood is a random walk; these seeds' averages about −0.7 %). The extrapolation is noisier
than the mean of four (its weights reach back seven quarters), so more quarters are news, both ways.
Dividend raises remain good news as earnings grow: they still lift a payer a little. In the M2 review's
45-year soaks (seeds 4242, 1234, 777; `Stock YYYY:` lines of 1,116 listed company-years) the news part
averages +1.28 %, +0.31 % and +0.53 % and the price sits +0.50 %, +1.04 % and −1.59 % from fair value
(31–39 % of the samples carry bad news); the M2-C1 baseline soaks of the same seeds showed +3.47 %, +2.92 %
and +3.93 % of news and +6.74 %, +3.25 % and +6.58 % of gap (16–22 % bad news).

**Rules and why they deviate from the plan.**
* IPO: 8 complete quarters of accounts, positive book value, 5–40 % of the post-issue total, fair
  value −10 %, 3 % fee; the IPO uses up the year's issue allowance. The new listing **opens at the
  fair value after the IPO** (its proceeds included; sentiment neutral, no impact): the public that
  subscribed gains the discount, a rival buying afterwards pays the market value. Follow-on: up to
  20 % of the shares at the start of the economy year (IPO included), discount 5 % + 25 % × size off
  min(fair value, settled price) (`GetIssueReferencePrice()`: a cool market prices the issue lower,
  a warm one does not lift it above fair), 3 % fee; the settled price afterwards is the new fair
  value × the unchanged sentiment, so nothing rebounds.
* Buyback at the settled price plus the company's own impact but **never below fair value**; issues
  and buybacks must be **12 months apart** (plan: no such rule) — otherwise issue-then-buyback after
  a dip is a pump. A buyback does not move the score: the founder's shares count at the settled
  price, which the buyback leaves as it was (fewer shares, less cash, the same fair value per share
  up to the fee).
* Founder injection: listed → new founder shares at **max(market, fair value)** (plan: market) so
  dumping the price first gains nothing; unlisted → cash only (the founder owns it all already).
* Trades: 1 % broker fee, 5 % of total shares per trader per issuer per **month** (buys and sells
  count; a company's buybacks count against its own monthly volume). The plan had it per day, but a
  game day lasts about two real seconds, so a raider went from nothing to control within a minute.
  Per month, control from nothing takes eleven months and the 5/10/25/50 % disclosures arrive
  months apart. The volumes renew in the stock exchange's `economy_month`, before the finance
  directors trade.
* Dividends: paid at the quarter in company order; founder → fortune, public → out, companies →
  `DividendsReceived`; unaffordable → missed (record ends, −5 % sentiment). A company **in arrears**
  with a bank pays none: the quarter misses a declared dividend (`DividendResult::in_arrears`, its own
  advice) and a dividend above zero is refused (`StockRefusal::InArrears`; the dividend range is 0–0). **Only out of profits**:
  `StockIssuer::retained_earnings` = operating profit retained each quarter (upstream's quarterly
  profit with the exchange's profit adjustments, `RetainQuarterProfit()` at the start of the
  quarter month) − dividends paid; share issues, injections and loans never enter it. Setting a
  dividend whose quarter's payout exceeds the retained earnings is refused
  (`DividendNotCovered`, "the retained profits pay at most …"); at the quarter a dividend the
  retained earnings no longer cover is missed like an unaffordable one (the advice says which). The
  order dialog shows the retained profits, the largest dividend they pay, and whether the cash
  covers it. Borrowing to pay out is thus impossible: the loan adds cash, not retained earnings.
  Costs the ledger books as capital but that are real losses are charged to the retained earnings when
  they are paid (`ChargeStockRetainedEarnings()`, M2 engineering review): bond underwriting fees and
  redemption premiums (`BondFees`, in `ApplyDebtSettlement()`), a tender offer's advisers' fees and a
  failed bid's cost (the tender book's own flows, in `ApplyTenderSettlement()`). Before, they never
  reduced what could be paid out. A company in arrears with any creditor merges nothing
  (`StockRefusal::MergerInArrears`): the buy-out would spend its creditors' money.
  Old saves estimate the retained earnings as the recorded operating profit (`old_economy`, up to
  24 quarters) − the dividends paid since listing (`EstimateRetainedEarnings()`): the best a save
  without the figure allows, never more than the company earned.
* Tender offers (M2-C1, see "Tender offers"): while one is open for a company nobody trades its shares,
  it issues none and it cannot be merged (`StockRefusal::TenderOpen`); its settled price moves towards the
  best offer (`StockIssuer::bid_price`/`bid_weight`, `GetBidSupportedPrice()`), but the founder's score
  and lenders count the **undisturbed** price (`GetUndisturbedPrice()`). A merger of a target whose
  shares the acquirer pledged to banks ends those liens and repays the banks what the merged company's
  limits do not cover (`StockMergerRequest::pledge_repayment`, `GetMergerPledgeTerms()`); before, it was
  refused while any were pledged.
* Merger: holder of > 50 % pays every other share at **max(market, fair value) + 15 %** (plan:
  market + 15 %); the founder's payout goes into the fortune. The target's holdings pass to the
  acquirer (shares of the acquirer itself are cancelled), its cash (even negative) and its loan
  move to the acquirer, then upstream's `DoAcquireCompany()` absorbs it. **The merger is one
  transaction** (M2 review, plan §12): the target's own cash less its escrow
  (`StockMergerRequest::target_cash`) pays the buy-out and the banks' repayment first, the acquirer's
  available cash the rest (`StockMarket::GetMergerTargetCashUsed()`, `GetMergerCashNeeded()`); an overdrawn
  target's overdraft counts against the acquirer's cash too, so the merged company is not left spending
  what it does not have. The shell moves that cash to the acquirer before the pledges are settled and the
  shareholders paid (`ExecuteStockMerger()`), so the acquirer's cash never dips below zero on the way (an
  overdraft beyond the Crown's headroom would be arrears); `AbsorbCompany()` moves the rest (the escrow,
  or the overdraft). Control is still required, so nobody drains a company it does not control. The
  preview says who pays what (`StockOrderPreview::target_cash_used`, `acquirer_cash_needed`, also for a
  merger refused for lack of cash), and so do the order dialog and the director's rule. Upstream's hostile
  takeover is blocked while the exchange is open; a bankruptcy sale writes the shares off and gives
  the target's holdings to the buyer. A deleted company's holdings return to the public float.
  Upstream's vehicle limits refuse a merger whatever the cash: since M2-C2 `QuoteStockMerger()` and
  `PreviewStockMerger()` say `VehicleLimit` before `NotEnoughCash`, so nobody (a director drawing on a bank)
  raises cash for a merger that cannot be (the soaks showed a raider borrowing and repaying every month).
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
* Score: `GetFounderNetWorth` = fortune + founder shares × settled price (the private value per
  share while unlisted), both from `StockIssuer::GetSettledPrice()`, the only function that prices a
  score: the league, the footer, the retired founders' payouts and the directors all read it through
  the queries. Order pressure never enters it (M1-F; before, a buyback or a friend's purchase lifted
  the score for weeks). Before the M1-D review a private company counted at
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
| `CMD_STOCK_CONTROL` | `StockControlAction action, CompanyID target` | `Merge` (tender offers have a command of their own, `CMD_TENDER_OFFER`: see "Tender offers") |

Errors: `GetStockRefusalMessage(refusal)`; short cash gives upstream's "not enough cash, requires …".

**Queries** (`stock_func.h`): `IsStockExchangeEnabled()`, `GetStockQuote()` (price, previous close,
day change, fair value, book value per share, market cap, P/E, dividend and yield, record),
`GetStockShareholders()`, `GetStockPortfolio()`, `GetStockStakeLevel()`, `GetStockPriceHistory()`,
`QuoteStockCapitalAction()` / `QuoteStockTrade()` / `QuoteStockMerger()` (refusal reason or exact
terms), `GetStockCapitalActionRange()` / `GetStockTradeRange()` (the amounts accepted now, including
what the cash pays for), `GetFounderFortune()`, `GetFounderNetWorth()`, `GetStockHoldingsMarketValue()`,
`GetRetiredFounders()`, `GetRetiredFounderName()`, `GetRetiredCompanyName()`.

Capital and merger queries take a `StockQueryBasis`: `Now` gathers the company's fundamentals from
the game (a vehicle walk) and is what commands and the finance directors use; `LastValuation` uses
the vehicle values of the last valuation (monthly, or the last action) with today's cash and loan,
which is what the windows use (no vehicle walk per repaint or per keystroke; the command re-quotes
with `Now`, so a stale preview can at worst be refused, never executed on other terms).
`StockCapitalQuotes` gathers once and serves several previews and ranges (the directors' review).
Added in M1-F: `GetStockSentimentNews()`, `GetStockDividendCoverage()` (retained earnings, the
largest dividend they and the cash pay), `GetStockStakeCost()` (a stake bought a monthly volume at a
time), `StockQuoteInfo` fields `sentiment`, `sentiment_news`, `sentiment_level`, `outlook`,
`dividend_record_bonus`, `retained_earnings`; `StockOrderPreview::settled_price_after`.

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
such a save starts its month with the whole volume. `CSV_MARKET_SENTIMENT` (M1-F) adds the sentiment
(mood, news, the value a month ago, the recent news), the traders' price impacts (`pressure`), the
record's payout ratio and the retained earnings, and drops `base_price`, `order_pressure` and
`dividend_penalty_quarters` (skipped on load). An older save starts with a neutral sentiment (its
price gap came from the removed daily convergence, not from an opinion of the market), no impacts,
the estimated retained earnings (above) and the record's payout ratio from the dividend declared
now against the last valuation's earnings (`MigrateStockData()`); loaded values are clamped to the
bounds.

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

## Banking and credit (`bank_func.h`, `credit_func.h`, `bank_cmd.h`)

| File | Role |
|------|------|
| `credit_type.h` | Grades AAA…D, the five score components, `Lender`, `DebtKind`/`DebtPosition`, `CompanyAccounts` (the game's figures), `CompanyBalanceSheet`, `CreditAssessment`, `CreditRecord` (the saved rating) |
| `credit_balance.h` | Component weights and scales, grade thresholds, hysteresis, arrears grade and grace, spreads, valuation adjustments, newcomer seasoning |
| `credit_calc.h/.cpp` | **Pure**: balance sheet totals (debt, net debt, net assets = book value, asset value, earnings before interest, interest cost), `AssessCredit()`, `ReviewCreditGrade()`, `CapCreditGradeForArrears()`, the levers (`GetCashForCreditUpgrade()`, `GetRepaymentForCreditUpgrade()`) |
| `bank_type.h` | `BankAction`, `BankRefusal`, `BankFacility`, `CompanyCredit` (one company's state), `CreditContext`, `BankRequest`/`BankQuote`/`BankPreview`, `BankCashFlow`/`CreditEvent`/`BankSettlement`, the query structs `BankRate`, `BankLimit`, `BankCovenantStatus`, `BankFacilityTerms` |
| `bank_balance.h` | **One `LenderProfile` per bank** (the banks differ only here), the Crown margin (`CROWN_REFERENCE_BASE_RATE`) |
| `bank_calc.h/.cpp` | **Pure**: rate build-up, appetite and grade factors, ceilings, a month's interest from the daily balances, covenant status |
| `credit_market.h/.cpp` | **The model** `CreditMarket`: every company's facilities, interest record and rating; balance sheet assembly; Quote/Execute/Preview of draws and repayments; daily accrual; the monthly and quarterly work; mergers and write-offs; `FindInconsistency()`. No game access |
| `bank.cpp` + `bank_base.h` | **The shell**: gathers `CompanyAccounts` (on the stock exchange's gather of the fundamentals), the `CreditContext`; applies settlements (interest via `BookCorporateLoanInterest()`, Union/Meridian principal via the ledger, Crown principal via upstream's loan commands); lifecycle, timers, the log |
| `bank_cmd.h/.cpp` | `CMD_BANK_FACILITY` |
| `bank_query.cpp`, `credit_query.cpp` | Queries of `bank_func.h`, `credit_func.h` |
| `bank_news.cpp` | The newspaper of credit (see "News policy of credit" below); `PostCreditNewsSample()` for the screenshot tour |
| `bank_console.cpp` | Developer console command `bank` |

**Model.** Every company has one facility at each of the three banks. A facility holds the
principal (`drawn`, unpaid interest included), the overdue part (`arrears` ⊆ `drawn`), a committed
`line` with its `review_months`, a principal `due` within `due_months` (the excess over a cut line,
or a called loan), `called`, the daily accrual `balance_days` and this month's `rate`. The Crown
Savings Bank's principal is upstream's `Company::current_loan` (the model keeps only its accrual and
rate). The rating (`CreditRecord`) and the interest paid per quarter (`interest_paid`, aligned with
upstream's quarters) complete `CompanyCredit`. Draws and repayments are quote/execute pairs as on
the exchange; `Execute()` applies the quote and reviews the rating (a draw with
`CreditReviewKind::Borrowing`, which can only lower the grade, so repaying before a review and
borrowing again after it gains nothing). The monthly work (first day of a month, after the climate
moved; since M2-B1 split into `ServiceMonth()` and `CloseMonth()`, which the debt market runs around
the bonds' and the company loans' service, see "Debt instruments"; `RunMonth()` runs both): charge the month's interest = the average daily balance × a twelfth of the
month's rate, rounded up (a bank that charges into an overdraft — the Crown — takes it all, the
others what the available cash covers; the rest is added to the principal and overdue), collect
what is due (deadlines, then arrears) from the available cash, update the arrears (review on start,
cure, default), set the new month's rates (`Reprice()`: base + margin + the spread of the current
grade), review the lines whose year is up. The quarterly work (`RunQuarter()`, after the dividends):
review every rating, then every bank's covenants. A merger of the stock exchange moves every facility
to the acquirer (`TransferDebts()` from `AbsorbCompany()`, next to `current_loan`); a bankruptcy
sale and a deletion write off what the insolvency court's settlement left unpaid (`WriteOff()`).

**Balance sheet = stock fundamentals + breakdown.** One gather: the stock exchange's
`GatherCompanyFundamentals()` (vehicles at sale value, cash, eight quarters of profit) is the base
of `CompanyAccounts`; the bank shell adds the shareholdings at fair value, the retained earnings,
the running costs and upstream's loan and limit; the model adds every bank's debt with its rate
and arrears and the interest record. The stock exchange's `CompanyFundamentals::debt` is the total
debt (`GetCompanyTotalDebt()`), so its book value is exactly the balance sheet's net assets (a shell
test compares them). Earnings are the exchange's corrected profits (`GetStockCorrectedProfits()`:
without its own flows, with absorbed companies) — so cross-dividends between colluding companies
lift neither the rating nor the asset value — plus the interest of the same quarters for the
earnings before interest. Bonds and loans between companies are further `DebtPosition`s (a
`DebtKind` each, `CompanyAccounts::other_debts`), loans to other companies an asset
(`receivables`), and collateral pledged to a bank raises that bank's ceiling (`collateral`); the
debt market fills them in (`DebtMarket::FillAccounts()`, called by `GatherCompanyAccounts()`).
`GetTotalDebt()`, the rating, the limits and the arrears read them.

**Rating.** Score 0–1000 = Σ components, each its weight × where its measure lies between "worst"
and "best" (linear): leverage 350 (net debt / asset value: full ≤ 5 %, none ≥ 60 %; asset value =
vehicles + shareholdings + 4 years of earnings before interest; cash is set against the debt),
interest cover 250 (EBIT / this month's interest cost a year: none ≤ 1×, full ≥ 8×), profit trend
150 (EBIT year on year: none ≤ −30 %, full ≥ +20 %; losses earn nothing), liquidity 100 (months of
running costs that cash and the banks' remaining lending cover: full ≥ 6), track record 150
(quarters of accounts, full after 20; scaled by months since arrears / 36, nothing while in
arrears). "Nothing to measure" (no debt, no interest, no running costs) scores in full. Until 8
quarters of accounts every component but the track record is blended with a newcomer's fraction
(60/60/50/50 %) in proportion to the quarters known, so every new company starts at 485 (BB) and
moves smoothly to its real grade. Grades: AAA ≥ 850, AA ≥ 750, A ≥ 650, BBB ≥ 550, BB ≥ 450,
B ≥ 350, CCC ≥ 250, CC ≥ 150, C below; **D only for a default**. Reviews (quarterly; and on every
credit event: draw, repayment, arrears start/cure/default, a call) move the grade only when the
score leaves the band by more than 20 points (hysteresis); a draw can only lower it. In arrears the
grade is C at best, D once the arrears are 3 months old. The query (`GetCreditRating()`) returns the
last review's components (they add up to its score), today's assessment with each measure's state
and seasoning, the scores at which the next review upgrades or downgrades, the cash and the
repayment that would earn the better grade now, the spread, the valuation adjustment, the arrears.
`GetCreditComponentLeverString()` says in words what moves each component.

*Borrowing never raises the score* (proved in `corporate_bank_market.cpp`, "a draw never raises the
rating", over random companies): leverage counts net debt (borrowed cash offsets its debt),
liquidity counts cash plus what the banks would still lend (`GetBorrowingCapacity()`: the Crown
headroom plus the most the other banks lend together, filled in order of their ceilings — a draw
lowers it by at least the amount), and the interest cover can only fall.

**Banks** (`_lender_profiles`; plan §5.3, numbers §11):

| | Crown Savings Bank | Union Commercial Bank | Meridian Capital |
|-|--------------------|----------------------|------------------|
| Limit | upstream's maximum loan, its own loan | total debt ≤ 40 % of asset value × appetite × grade factor; its own loan ≤ its committed line | total debt ≤ 60 % of asset value × appetite (×1.5 sensitivity) × grade factor |
| Against pledged shares (M2-B1) | takes no pledges | ceiling + min(half the shares' value, 10 % of asset value × factors): up to 50 %; seizes 3 months into a default | ceiling + min(60 % of the shares' value, 20 % of asset value × factors): up to 80 % (the plan's figure); seizes at the default; the secured part does not count against the leverage covenant |
| Lends from | anyone, also in arrears | BB (75 %), BBB 90 %, A+ 100 % | CCC (75 %), B 90 %, BB+ 100 % |
| Rate | base + (interest setting − 5.25 %), at least 0.5 % | base + 2 % + spread | base + 5 % + spread |
| Line | — | opened by the first draw at the offer; reviewed every 12 months to the offer then; an excess is due in 6 months | none (offer only) |
| Covenants | — | — | grade ≥ CCC, leverage ≤ 70 %; a breach calls the loan: all due in 3 months |
| Shortfall | charged into the overdraft (as upstream; never arrears) | arrears | arrears |

Spreads AAA 0 … CCC +8 % … D +15 %. The ceilings are on the **total** debt, so the banks cannot be
stacked beyond the highest (Crown aside); cash is not in the asset value, so borrowed cash does not
raise what may be borrowed. A Meridian draw after which the company's own review would break the
grade covenant is refused (`BreachesCovenant`); a Crown or Union draw is not, but its preview says
`loan_called`. A full repayment to Union or Meridian settles the interest accrued so far (so a loan
repaid in full leaves nothing to fall into arrears); the Crown charges monthly, as upstream.

**Crown = upstream's loan.** Same commands (`CmdIncreaseLoan`/`CmdDecreaseLoan`, scripts, the
finance window's buttons) and the banks' command; same limit; the model's quote applies upstream's
rules (steps of `LOAN_INTERVAL`, maximum loan; a shell test compares every amount with upstream's
command). Interest: `CompaniesPayInterest()` charges none while banking is on (tagged hook); the
bank accrues the loan **and the overdraft** daily and charges them monthly at Crown's rate as
`EXPENSES_LOAN_INTEREST`: the finance window shows all bank interest in its "Loan Interest" row and
its rate line shows the Crown rate ("x.xx% (variable)"); upstream counts it in the quarter's
expenses once, the ledger records it (`BankInterest`) without a second earnings delta. The "Loan"
line of the finance window stays upstream's loan (the Crown's). The margin: the base rate averages
about 5.1 % over a cycle, so Crown = base − 3.25 % with the default 2 % setting (floor 0.5 %), which
averages 2.07 % (2.9 % / 3.9 % for 3 % / 4 %; test "Crown rate averages upstream's"); it runs from
0.5 % in a slump to 5.75 % late in a boom.

**Arrears (first rung of the insolvency ladder).** Missed interest, an excess unpaid at its
deadline, a called loan unpaid at the end of its notice: the shortfall is overdue (`arrears`), the
record notes `arrears_since` and counts `arrears_months`; the grade falls to C (D after 3 months);
the company borrows nothing but the Crown loan and pays no dividends; the newspaper reports it.
Every month the banks collect overdue amounts from the available cash; any repayment pays them
first. Cured when nothing is overdue: news, rating review, the track record restarts from zero.
*With upstream's bankruptcy*: unchanged. `CompanyCheckBankrupt()` counts months in which
`money − current_loan < −max_loan` (the Crown loan only); the fork banks never push cash below zero
(they collect only available cash), so arrears alone never start upstream's countdown, and a
company in arrears with positive cash is never bankrupt; the Crown interest (charged into the
overdraft, as upstream) can. Upstream's sale at month 7 is priced without any debt
(`CalculateCompanyValue(c, false)`); the buyer inherits no bank debt (written off with
`WriteOff()`, logged), nor does a deletion's. **Since M2-B2 this applies only with banking off**:
with banking on `CompanyCheckBankrupt()` returns at once and the insolvency ladder decides (see
"Insolvency"); an overdraft beyond the Crown's headroom is then arrears to the Crown. Since M2-B1 the one record of arrears covers every creditor (banks,
bondholders, lending companies): `CreditRecord::in_arrears` is the state at its last update, and
`IsCompanyInArrears()` / `GetCompanyArrears()` add the instruments' arrears.

**Commands.** `CMD_BANK_FACILITY(BankAction action, Lender lender, Money amount)`: `Draw` or
`Repay` at any bank; the quote (`QuoteBankAction()`, same in both runs) validates everything;
returns zero cost (money moves through the ledger; the Crown principal through upstream's command,
whose rules the quote applied). Errors: `GetBankRefusalMessage()`; the steps, the maximum loan, the
cash and the limit carry their amount.

**Queries.** `bank_func.h`: `IsBankingEnabled()`, `GetCompanyTotalDebt()`, `GetCompanyBankDebt()`
(non-Crown), `GetCompanyArrears()`, `IsCompanyInArrears()`, `GetCompanyMonthlyInterest()`,
`GetBankRateCharged()`, `GetBankFacilityTerms()` (eligibility and why not, `BankLimit` — asset value,
advance, appetite and grade factors, ceiling, other debt, line, limit —, drawn, available, arrears,
`BankRate` now — base, margin, spread, floor —, the rate charged this month, the monthly interest,
`BankCovenantStatus` with headroom in grades and in net debt, review and due months and dates,
called), `QuoteBankAction()`, `PreviewBankAction()` (after: drawn, total debt, available, monthly
interest of every facility, grade and score of the review, arrears, a call it provokes, and since M2-D2
every bank's covenants with their headroom, `covenants_after`),
`GetBankActionRange()` (whole steps; empty with the reason), `GetBankRefusalReason()` (a sentence with
the bank's own rules), `GetLenderNameString()`. `credit_func.h`: `GetCompanyBalanceSheet()`,
`GetBalanceSheetSummary()`, `GetCreditRating()`, `GetCompanyCreditGrade()`,
`GetCompanyCreditValuationAdjustment()`, `GetCreditComponentNameString()`,
`GetCreditComponentLeverString()`. Valuing queries take a `StockQueryBasis` as the exchange's do.
Added for the banking windows (M2-D1): `GetCompanyBorrowingCapacity()` (what the banks would still lend
together: the liquidity's figure), `GetLenderCharacter()` (a bank's character with its own rules filled
in), `GetLenderMinimumGrade()`, `GetCreditComponentMeasureString()` (a component's measure in its unit:
a share, a multiple, a change, months, years, or "not needed"/"too young"); `StockDividendCoverage::
distributable` (what one quarter's dividend may pay out of the retained earnings).

**News policy of credit** (one place per system: `bank_news.cpp`, `debt_news.cpp`,
`insolvency_news.cpp`; M2-D1). What concerns the local company is advice with the deadline and the
options, *instead of* the public item; other companies' affairs are public news only where a rival would
care (a company in trouble is an opportunity). Banks: arrears (rivals: news; own: the court's deadline,
`AdviseInsolvencyArrears()`), arrears paid (rivals: news; own: advice), a loan called (rivals: news; own:
advice with the amount, the date and the ways out), a line cut and a rating change (own advice only); a
default is no news of its own while the ladder runs (the court opens proceedings the same day and that
is the item); draws, repayments, interest, reviews that keep a line, further missed payments: nothing.
Bonds: a bond of the local company that falls due in 12 or 3 months (`BOND_MATURITY_WARNING_MONTHS`)
while its cash does not cover it: advice (`AdviseDebtMaturities()`, after the month's debt service);
issues, coupons, redemptions, repayments: nothing (a missed coupon is arrears). The court: rivals read
proceedings opened, a settlement (a filing has no item of its own: it is settled at once), a
liquidation, auctions, a sale, a winding-up; the local company reads the advice of each step instead,
and once when it falls into distress without arrears (`AdviseInsolvencyDistress()`, monthly; said again
only after it was out of distress; local display state). Everything stays display: triggers are game
state and dates.

**News of deals between companies** (M2-D2; `tender_news.cpp`, `debt_news.cpp`, `insolvency_news.cpp`,
`bank_news.cpp`). Every item of the corporate layer now **opens the window it is about when clicked**
(`AddCorporateNewsItem()`, `corporate_news.h`): tender items the target's shares window; loan offers, requests,
answers and lapses the loans window with the offer selected; auctions, seizures, a liquidation's sale and its
auctions the auctions window (a selected lot); arrears, calls, line cuts, ratings, bond maturities and the
court's steps the company's banking window. Tenders: the newspaper reports a launch, a rival offer, a raise, a
success, a failure and a withdrawal to everyone **but the parties**; the target's owner gets advice at a launch,
a rival offer and a raise (the stakes, the close, the defences), and the result (lost: the bidder's stake;
safe: what was tendered); a bidder that a rival outbids is advised at once (raise or withdraw, what withdrawing
costs), and at the close what it won (the stake, the merger it may now make) or what failing or being outbid
cost and how long it waits; holders as before (at a launch or rival offer, and a month before the close).
Loans: an offer or a request addressed to the local company is advice with all its terms and its lapse date
(click: the loans window with it selected and evaluated), again **a fortnight before it lapses**
(`RemindLoanOffersLapsing()`, daily, `COMPANY_LOAN_REMINDER_DAYS`); the proposer hears that its proposal was
accepted, declined or lapsed; a lender that its borrower missed a payment (and when it may seize); a pledgor
that its shares were seized (or kept); a lender that it kept a defaulter's shares. Auctions: opened, won by a
rival, sold to the public are public news; the local company's win is advice. Dates in all of them use
`GetCorporateDateString()` (wallclock: "in 3 minutes").

**Debt is debt everywhere** — every consumer of upstream's loan was found by `git grep current_loan`:
upstream's company value, hostile takeover price and performance rating (tagged hooks), the stock
exchange's book value, fair value and merger preview (`CompanyFundamentals::debt`), the finance
directors' spare cash, short-of-capital test and merger cost (`GetCompanyTotalDebt()`), the rating.
Left on upstream's loan on purpose: the bankruptcy check (see above; off while banking is on), the finance window's "Loan"
line and buttons, the script API (`ScriptCompany::GetLoanAmount()`: the Crown loan, which scripts
manage), the admin port, the console's `companies`.

**Off** (`corporate.banking`, new-game only, default on; or the corporate layer off): upstream's loan
works as in stock OpenTTD (its own interest), every bank action is refused (`BankingDisabled`), the
rating is the neutral BBB (no valuation adjustment), the debt is upstream's loan, no periodic work.

**Saves**: `CPBK` (per company: facilities by bank, overdraft accrual, interest record, grade, score,
components, reviewed, months since arrears, arrears months and start; `in_arrears` since
`CSV_DEBT_INSTRUMENTS`, an older save takes it from the banks' arrears), `CSV_BANKING` (also the
climate's appetite). A stock or older fork savegame keeps its loan as the Crown loan, has no other
facilities, estimates the interest record from upstream's last two years of `EXPENSES_LOAN_INTEREST`,
and is rated from the game state (deterministic, from saved state only); a complete savegame loads
unchanged.

**Diagnostics** (debug level 1): `Credit: company N first rated BB, score 485`; one line per credit
event, `Bank: company N <bank>: draws|repays|line opened|line reviewed|line cut|loan called|payment
missed <amount>; owes … at …, line … (review in … months), … due in … months, called, … overdue,
total debt …, arrears …`, `Bank: company N: arrears|default|arrears cured …`, `Credit: company N
rated BB (was BBB), score …`, `Bank: company N takes over the bank debt of company M`; once a year
`Credit YYYY: company N <grade> score S (leverage p/350 (x%), interest cover …, profit trend …,
liquidity …, track record …); debt crown … at …, union …, meridian …, total …; interest paid last 4
quarters …; arrears …`. Level 2: every quarterly review, the loaded state (`Bank loaded: …`).
`grep -a "Credit 19\|Credit 20" newgame.log` gives the yearly lines.

**Finance directors** (v2, M2-C2; see "Finance director"). They see the total debt (spare cash, short
of capital, merger cost) and the arrears (a company in arrears cures them before anything else). They
draw on the Union and Meridian (`CMD_BANK_FACILITY`) for the business when the script AI has spent its
cash and its Crown loan, for deals, and to meet a debt that falls due; they repay the dearest bank when
cash piles up, pay down to their cycle's target, and pay Meridian down before its covenants break. What
they read: `GetBankFacilityTerms()` (available, rate, dues, covenant headroom), `PreviewBankAction()`
(the grade afterwards, a call it would provoke), `GetCompanyBalanceSheet()` (asset value, EBIT, vehicles,
the year's interest), `GetCompanyCreditGrade()`. Script AIs keep using the Crown loan through upstream's
commands; the directors draw on it only to cure arrears.

*Soaks* (M2-A: 45 years, seeds 4242, 1234 and 777, an 8×8 map, four named AIs — WrightAI,
CluelessPlus, NoNoCAB, CluelessPlus —, banking on and off; `Credit YYYY` lines). Every new company
starts BB; in the first decade the grades spread from B to AAA as the AIs build (1950s: 81 AAA, 6
AA, 3 A, 4 BBB, 9 BB, 5 B company-years over the three seeds); once seasoned, a script AI carries
at most the Crown loan against earnings many times larger and is AAA (scores 890–1000, the profit
trend moving them with the cycle within the grade); the exceptions are failing or newly founded
AIs (B, CCC, CC: an AI in a freed slot that never earns sits at CC with its Crown loan). No AI uses
Union or Meridian (the directors do not borrow yet), so none was ever in arrears: the spread of
grades and the rungs of the ladder come with companies that lever up — players now, director v2
next. The Crown rate in January of each year averaged 1.85 %, 2.27 % and 2.22 % (target 2 %): 0.5 %
in a recovery, ~1.9 % in an expansion, ~4.2 % in a boom, ~3.3 % in a recession (the base rate lags)
and ~1.1 % in a depression. Script AIs repay and re-borrow the Crown loan as before (between 0 and
the maximum). Nobody went bankrupt with banking on (0/0/0; off: 0/1/0); the founders' final net
worths are of the same order either way (the games diverge from the first month: the climate draws
one more random number).

**How to test.** `./build/openttd_test.exe "[corporate]"`: `corporate_credit.cpp` (the rating's pure
formulas: totals, boundaries of every component, grades, explainability over random inputs,
monotonicity, young companies, hysteresis and stability on noise, levers, the share valuation),
`corporate_bank_market.cpp` (the model with a test economy: the Crown as upstream's loan, rate
build-up, limits, interest on the daily balance and its settlement at payoff, review and line cut
with the excess overdue, covenant breach and call into default and cure, missed interest, a draw
never raising the rating, overflow, mergers, the Crown rate over 10,000 years of cycles, and a
prudent and an over-leveraged company through a cycle; every month checks the interest charged
against the test's own record of the daily balances: paid + capitalised = expected, exactly),
`corporate_bank_shell.cpp` (the command against upstream's loan commands, interest as upstream's
loan interest counted once, total debt in every consumer, the rating's effect on the multiple,
arrears stopping dividends, banking off), `corporate_climate.cpp` (the appetite). In a real game:
`sh dev/bank_scenario.sh` (BANK SCENARIO OK; needs WrightAI in `build/bank_scenario/ai`; about 10
seconds): three years of AIs, then company 2 borrows all Union and Meridian lend and its cash is
given away each month — missed interest, arrears, C, Meridian's call, default (D), the Union review
cutting the line a year later —, company 3 borrows from and repays the Crown through the banks'
command, then (infinite money standing in for a rich founder) company 2 repays everything and is
cured; save → load → save gives an identical dump. By hand: `bank` in the console (`bank info`,
`bank draw <company> crown|union|meridian <amount>|max`, `bank repay … <amount>|all|overdue`).

## Debt instruments (`debt_func.h`, `debt_cmd.h`)

Bonds, loans between companies, the offer protocol, liens and auctions (M2-B1). Each concern has its
own model, all game-free; the **debt market** ties them to the banks' credit market, which keeps the
one balance sheet, the one rating and the one record of arrears.

| File | Role |
|------|------|
| `debt_type.h` | Shared vocabulary: `Creditor`, `DebtRef`, `AssetKind`/`AssetRef`, `DebtRefusal`, `DebtCashFlow` (parties company/bank/public/fees), `AssetTransfer`, `DebtEvent`, `DebtSettlement`, `DebtSeniority`, `DebtClaim` |
| `bond_type.h`, `bond_balance.h`, `bond_calc.*`, `bond_book.*` | Bonds: types, tunables, pure formulas (coupon build-up, accrual, premium, cap), the `BondBook` |
| `company_loan_type.h`, `company_loan_balance.h`, `company_loan_calc.*`, `company_loan_book.*` | Loans between companies: terms, `LoanProposal`, limits, recovery by grade, the `CompanyLoanBook` |
| `offer_type.h`, `offer_book.h` | **The offer protocol** (a template over the payload): make, answer, withdraw, lapse, void |
| `lien_type.h`, `lien_registry.*` | Liens: the registry (who pledged what to whom for which debt) |
| `pledge_asset.h`, `pledge_shares.*` | **The asset-class interface** and its implementation for shareholdings (over `StockMarket`) |
| `auction_type.h`, `auction_balance.h`, `auction_calc.*`, `auction_house.*` | **The auction facility**: reserve, ranking, outcome, split of the proceeds; the `AuctionHouse` protocol |
| `debt_market.*` | **The coordinator** `DebtMarket`: owns the five books; balance-sheet part (`FillAccounts()`), monthly service in seniority order, seizure, auctions' close, mergers and removals, `GetClaims()`; `DebtEnvironment` (what it reads of the game) |
| `debt.cpp` + `debt_base.h` | The shell: `GameDebtEnvironment`, `ApplyDebtSettlement()`, the subsystem `debt` (monthly debt service of every company, seizures, auctions; daily accrual and lapses), diagnostics, lifecycle |
| `debt_cmd.*` | `CMD_BOND`, `CMD_COMPANY_LOAN`, `CMD_COLLATERAL` |
| `debt_query.cpp` | Queries of `debt_func.h` |
| `debt_news.cpp`, `debt_console.cpp` | Newspaper (auctions; offers received) and the console command `debt` |

**How the credit market was kept small.** `credit_market.*` gained only what the arrears and the
limits need: `ServiceMonth()`/`CloseMonth()` (the split month), `RecordInterestPaid()` (coupons and
loan interest join the EBIT add-back), `Recover()` (collateral proceeds repay a facility),
`ReviewArrears()`, the collateral term in `GetLimit()` and the covenant, and the overall arrears flag
(`CreditRecord::in_arrears`, compared at every update, so the order of the creditors in a month does
not matter). Everything else is in the books and the coordinator.

**Monthly cycle** (subsystem `debt`, after `bank`; the bank subsystem no longer has a monthly
callback): for every company in company order `DebtMarket::RunMonth()`: the banks' service (interest,
dues) → the bonds (interest on overdue amounts, coupon and principal due today, overdue collected) →
the loans from companies (interest on the daily balance, principal at maturity, arrears) → the
record of arrears, rates and line reviews (`CloseMonth()`). Each pays from the available cash the one
before left: **collection order = seniority** (banks, bondholders, lending companies). Then
`SeizeDefaulted()`, then the auctions that close today. Daily: loans between companies accrue,
lapsed offers are removed.

**Bonds.** A listed company rated BB or better, not in arrears, sells a bond to the public: face ≥
£50,000, term 5/10/20 years, fixed coupon = base + spread of its grade + term premium (0.5/1/1.5 %),
2 % underwriting fee (capital flow `BondFees`: a one-off must not move the earnings a valuation
multiplies), total debt afterwards ≤ 50 % of the asset value, at most 6 outstanding. Coupons on the
first of the month six months apart (a short first period pays its share by days); the whole face at
maturity (a coupon date). Unpaid coupons/principal are overdue and cost coupon + 2 % a year. Early
redemption of a whole bond at face + max(1 %, 0.5 % per year or part left) + accrued + overdue. The
bondholders are the public. Issue = a borrowing review (grade can only fall).

**Loans between companies.** Principal ≥ £10,000, rate between the base rate and base + 20 %, term
6–120 months, optional security (shares of a third company the borrower holds free of pledges: never the
lender's own, M2 review, `CheckSecurity()`: they would be sold to pay the lender itself, and a sale of the
lender in liquidation would buy them out after its estate was paid) and
`keep_collateral`. Interest monthly on the average daily balance, rounded up; principal at maturity;
early repayment (overdue first; in full with the interest accrued this month). Interest paid is an
expense (`LoanInterestPaid`) and joins the interest record; interest **received** is a capital flow
(`LoanInterestReceived`), never earnings. A lender in arrears may not lend.

**The offer protocol** (`OfferBook<TPayload>`, reusable by treaties, tenders, settlements): `Make()`,
`CheckAnswer()` (addressee, not lapsed), `CheckWithdraw()` (proposer), `Take()`, `TakeLapsed(today)`,
`TakeInvolving(company)`; numbers never reused (saved counter); offers immutable (to change terms,
withdraw and make a new one); only open offers are kept. The system checks its own terms at
acceptance. Loans: an acceptance carries the terms the acceptor saw (`TermsChanged` otherwise) and is
refused when they no longer stand: lapsed (45 days: longer than any month, so a company that answers
at a monthly review always sees it; at 30 days most offers to AI companies lapsed before their
directors' next review in the multiplayer check), the borrower downgraded since a lender's offer,
the base rate above the rate, the security no longer free, the lender without the cash or in arrears.
To reuse: define the payload, keep an `OfferBook` of it, save its offers, call `TakeLapsed()` from the
day and `TakeInvolving()` on merger/removal.

**Liens.** `Lien {owner, creditor (bank or company), debt, asset, state, auction}`. Pledgeable today:
shares of another company (`AssetKind::Shares`). A new class (industries, M3) implements
`PledgeableAssetClass` (Exists, GetHolding, GetValue, GetQuantityWorth, MayHold), is registered in
`GetPledgeAssets()`, and the shell learns to move it in `ApplyDebtSettlement()`. Pledged shares (seized
ones included) cannot be sold (`StockRefusal::Pledged`; the trade range excludes them), pledged again
(`NotEnoughFreeAssets`) or cancelled by a merger of their issuer into the pledgor (the merger is
refused); `GetStockPortfolio()` and `GetHoldingPledgeStatus()` show them. Pledges to a bank
(`CollateralAction::Pledge`) raise its ceiling (table above); a release is refused while the loan needs
them (`CollateralNeeded`). A loan between companies pledges at acceptance and releases at repayment.

**Seizure.** A bank's lien: the company in default (arrears ≥ 3 months) with the bank's loan
overdue, plus the bank's patience (Meridian 0, Union 3 months). A company's lien: the loan in
arrears ≥ 3 months. A lender that chose `keep_collateral` takes shares worth what is owed at the
settled price (rounded up to whole shares), the debt falls by their value, the rest is released;
otherwise the asset is auctioned and the lien is `Seized` meanwhile.

**Auctions** (`AuctionHouse`; a general facility: asset, seller, claims in order, reserve, close).
Opened with the month's work, closed by the next month's (bids are taken until then). Reserve = the
asset's value at opening − 20 %: the lowest valid bid and the public's price without one. Sealed bids,
one per company, may be changed or withdrawn; the winner is the highest bid whose bidder may hold the
asset, is not in arrears and can pay at the close (ties: earlier, then lower company). The buyer pays,
2 % fee, the seller receives the rest and pays the claims in order up to what is owed then
(`DistributeAuctionProceeds()`), keeping the surplus. **Barred**: the seller (a defaulter buying back
below its debt), every creditor of the claims (a creditor's bid would cost it nothing up to the debt;
a company lender has `keep_collateral` instead), the issuer of the shares (a company never holds its
own shares; a buyback below fair value would lift its founder's score). **What an auction bypasses**:
the monthly trading cap (5 % per trader per month) and the broker fee: a lot is sold whole, but it is
announced (news) and open for a month, which gives the warning the cap gives. **What it does not**:
stake disclosure (crossings are reported as for a trade), the bar on own shares, full payment in cash,
the arrears rule. An auction may carry a bidder past 50 %; the merger then still needs its own command.

**One balance sheet.** Bonds and loans owed are debt positions (`GetCompanyTotalDebt()`,
`GetCompanyDebtBesidesLoan()` for upstream's company value, takeover price and performance rating);
loans to companies are an asset at what they are worth: owed × recovery of the borrower's grade (AAA–
BBB 100 %, BB 95 %, B 85 %, CCC 70 %, CC 55 %, C 40 %, D 25 %), or the collateral's forced-sale value if
more, never above face (`GetCompanyLoanReceivablesValue()`: book value, asset value, upstream's company
value through `CorporateGetFinancialAssetsValue()`). A lending company's share of a restructured loan counts
the same way (since the M2 review; before, the termed part of its claim vanished from its balance sheet at
the settlement and came back installment by installment). Coupons and loan interest are in the interest
record (EBIT adds them back) and the annual interest cost (interest cover).

**Money integrity** (tests in `corporate_debt_market.cpp` / `corporate_debt_shell.cpp`): loans in a
circle raise debt by more than assets and create no book value, earnings or score; interest paid in a
circle nets to zero cash and is no one's earnings (received interest is capital); a loan is worth to its
lender what the borrower can pay: the recovery of its grade, but never more than its asset value covers of
its net debt (`GetCompanyLoanRecovery()`, from the leverage of its last review: stored figures only, so no
recursion through loans in a circle; M2 engineering review: a newcomer rated BB by assumption counted at
95 % whatever it owed); a loan moves no
retained earnings (capital flows), so it cannot feed dividends into a fortune; the rate floor (base
rate) stops gifts of interest out of a controlled lender, the cap (base + 20 %) usury; a company in
arrears neither lends nor bids; the same shares cannot be pledged twice; a merger of the issuer pays
the pledged shares' buyout to the secured lender (`SettleBoughtOutPledges()`), and the pledgor cannot
merge the issuer away; the defaulter, its creditors and the issuer cannot bid; stale acceptances are
refused (above).

**Mergers and removals.** The exchange's merger moves everything to the acquirer
(`TransferCompanyDebts()` → `TransferDebtInstruments()`): bonds, loans made and taken (a loan between
the two ends), liens given and held (one on the acquirer's own shares lapses), seats in auctions;
offers are void. A company that ceases to exist (`RemoveCompany(company, successor)`; deletion: no
successor; bankruptcy sale: the buyer): while banking is on the insolvency court has already settled
its claims (see "Insolvency": a sale pays the creditors from the price, a deletion dissolves the
estate: collateral seized and sold, claims paid by seniority), so `RemoveCompany()` is the safety net
for what is left: each lending company takes its collateral (worth what is owed), bank liens lapse
with the banks' written-off debts, liens on its own shares lapse, bonds and loans owed are written
off; the loans it made pass to the buyer (sale) or **to the public** (deletion; `SellReceivables()`:
the public pays their value, keeps collecting, and the borrowers keep owing — a lender's end forgives
nothing).

**For the insolvency ladder (M2-B2).** `GetCompanyDebtClaims(company)` (`DebtMarket::GetClaims()`)
lists every claim in collection order with creditor, `DebtRef`, seniority (Senior: banks, bonds;
Junior: loans from companies; the secured part ranks by its liens), principal, overdue, rate, next
payment (date, amount), maturity, liens and collateral value, and `in_default`. The auction facility
sells any asset with an ordered list of claims (a liquidation passes all claims in seniority order);
`DebtMarket::Recover()` pays a bank or a company claim from proceeds; `CreditMarket::ReviewArrears()`
updates the record after. M2-B2 built on it: see "Insolvency" (`EndClaim()`, `SeizeAllLiens()`,
`SellReceivables()`, the restructured loans' book).

**Commands.**

| Command | Parameters | Actions |
|---------|------------|---------|
| `CMD_BOND` | `BondAction action, uint32_t subject, Money amount` | `Issue` (subject = term in years, amount = face), `Redeem` (subject = bond) |
| `CMD_COMPANY_LOAN` | `CompanyLoanAction action, CompanyID counterparty, uint32_t subject, Money principal, BasisPoints rate, uint16_t term_months, CompanyID security_issuer, ShareCount security_shares, bool keep_collateral` | `Offer` (counterparty = borrower), `Request` (counterparty = lender), `Accept` (subject = offer, the terms as seen), `Decline`, `Withdraw` (subject = offer), `Repay` (subject = loan, principal = amount) |
| `CMD_COLLATERAL` | `CollateralAction action, uint32_t subject, Lender lender, CompanyID issuer, ShareCount shares, Money amount` | `Pledge` (to a bank), `Release` (subject = lien), `Bid` (subject = auction, amount), `WithdrawBid` |

Errors: `GetDebtRefusalMessage()`; reasons as sentences `GetDebtRefusalReason()`.

**Queries** (`debt_func.h`): `AreCompanyLoansEnabled()`; `GetBondTermsOnOffer()` (per term: refusal,
coupon build-up, min/max face, fee, first coupon, maturity), `GetCompanyBonds()` (next coupon and its
amount, the redemption quote), `QuoteBondAction()`, `PreviewBondAction()` (total debt, annual
interest, grade and score after, a call); `GetLoanOffers()` (made and received, with
`accept_refusal`), `GetCompanyLoans()` (as lender and borrower: interest, value to the lender, liens,
collateral, in default), `QuoteCompanyLoanAction()`, `PreviewCompanyLoanAction()`; `GetCompanyLiens()`,
`GetLiensOnDebt()`, `GetHoldingPledgeStatus()`, `QuoteCollateralAction()`, `PreviewCollateralAction()`
(value, lending value, the bank's limit and availability after); `GetAuctions(viewer)` (lot, value now,
stake, reserve, close, number of bids, own bid, whether the viewer may bid the reserve);
`GetDebtMaturityLadder()` (overdue, revolving, by year: banks/bonds/loans and, since M2-D1, the
installments of a restructured loan, spread by `GetRestructuredPrincipalByYear()`; `GetTotal()` per year);
`GetCompanyDebtClaims()`. Added for the deal windows (M2-D2, `company_loan_query.cpp`, `auction_query.cpp`):
`GetCompanyLoanTermsOnOffer()` (what a loan may be now: principal from the smallest to the lender's cash, an
outsider's request seeing that cash coarsely; the rate band; `COMPANY_LOAN_USUAL_TERMS` and
`COMPANY_LOAN_USUAL_MARGINS`, the dialog's choices; the borrower's free holdings the viewer may see, in full
and in half; the lapse date), `EvaluateCompanyLoan()` (interest a month and over the term, the borrower's
cheapest bank for as much, the security's value and stake, what the collateral brings on a default — pure
`GetCompanyLoanCollateralRecovery()`, `GetCompanyLoanInterestOverTerm()` — the recovery at the borrower's
grade and what is at risk), `GetCompanyLoanRepaymentRange()`, `PreviewAuctionBid()` (reserve, value, premium,
cash after, stake and threshold before and after) and `GetAuctionResults(viewer)`. **The record of recent
auctions** (`AuctionHouse::results`, the last `AUCTION_RESULTS_KEPT` = 16, saved in `CPAR`, dumped as `Debt
loaded: auction result`): `DebtMarket::CloseAuction()` records every close (won, sold to the public,
cancelled) with its bids, no longer sealed; a merger moves the record to the acquirer, a removal makes the
company "a former company" (its number may be reused).
For other systems: `GetPledgedShares()`, `GetCompanyLoanReceivablesValue()`,
`GetCompanyInstrumentDebt()`/`Arrears()`, `AddDebtInstrumentsToAccounts()`,
`TransferDebtInstruments()`, `SettleBoughtOutPledges()`, `GetMergerPledgeTerms()` and
`SettleMergerPledges()` (a merger of a target whose shares the acquirer pledged, see "Tender offers").

**Off.** `corporate.banking` off: every action refused (`BankingDisabled`), lists empty, nothing
periodic. `corporate.company_loans` (default on, changeable in game): off refuses offers, requests and
acceptances (`CompanyLoansDisabled`); existing loans run to maturity, repayments and declines work.

**Saves**: `CPDM` (the five counters), `CPBO`, `CPCO`, `CPLO`, `CPLI`, `CPAU` (claims and bids as
struct lists), `CSV_DEBT_INSTRUMENTS`. Older savegames have none of them (empty books, counters at 1).
`after_load` ends instruments of companies that do not exist (a damaged save) and checks the
invariants; a complete savegame loads unchanged.

**Diagnostics** (debug level 1): one line per event, `Debt: company N <issues bond|pays coupon of
bond|repays bond at maturity|redeems bond|misses a payment of|pays overdue amounts of|offers a loan
as offer|asks for a loan as request|accepts offer|borrows loan|declines offer|withdraws offer|offer
lapsed:|offer void:|pays interest of loan|repays loan|repays in full loan|debt written off:|loan
forgiven:|pledges as lien|lien released:|collateral seized under lien|lender keeps collateral of
loan|auction opened:|bids in auction|withdraws its bid in auction|auction won:|auction sold to the
public:|auction cancelled:|lien lapsed:|proceeds paid from> #id[, company M][, bank]: amount[, N
shares of company I]; total debt …, arrears …`; share transfers `Stock: N shares of company I pass
from company A to company B outside the market`; yearly `Debt YYYY: company N: bonds …, owes companies
…, lent … worth …, … liens, … open offers, arrears …`. Level 2: the loaded state (`Debt loaded: …`),
which the round-trip checks and the multiplayer digest compare.

**Finance directors** (v2, M2-C2; see "Finance director"). They sell bonds (`GetBondTermsOnOffer()`,
`PreviewBondAction()`) for the business or to term out bank debt while rates suit, keep the maturities apart
and refinance one within two years of maturity (`GetCompanyBonds()`, `GetDebtMaturityLadder()`); offer
loans to rivals, ask for them, and answer every offer and request addressed to them on its merits
(`GetLoanOffers()` with `accept_refusal`, `GetCompanyLoans()`, `QuoteCompanyLoanAction()`); pledge free
investments for a bank limit the business needs and release pledges nothing needs (`GetCompanyLiens()`,
`PreviewCollateralAction()`); bid for auction lots below value, or for a raid's stake above it
(`GetAuctions()`). They never sell pledged shares (the trade range excludes them).

**How to test.** `./build/openttd_test.exe "[corporate]"`: `corporate_bond.cpp` (coupon build-up,
accrual over leap years and month ends, premium, fee, cap, refusals, issue → coupons → maturity,
missed maturity, redemption, conservation), `corporate_company_loan.cpp`, `corporate_offer.cpp` (the
protocol with a payload of its own), `corporate_auction.cpp`, `corporate_debt_market.cpp` (scenarios
with the banks and the stock model, every exploit, conservation of money every step),
`corporate_debt_shell.cpp` (commands with real companies, upstream's company value, pledged shares on
the exchange, the switches). In a real game: `sh dev/debt_scenario.sh` (DEBT SCENARIO OK; WrightAI in
`build/debt_scenario/ai`; about 30 s): five AIs, then a listing and two bonds with a coupon and an early
redemption, a secured loan kept on default, an offer that lapses, a declined request, a pledge to
Meridian through default and seizure to a contested auction, a pledge to Union, and save → load → save
identity. By hand: `debt` in the console.

## Insolvency (`insolvency_func.h`, `insolvency_cmd.h`)

The insolvency ladder (M2-B2) replaces upstream's bankruptcy while banking is on: arrears → default →
restructuring (or liquidation) → probation → recovery. The court is a game-free model like the
others; it settles by asking the banks, the debt market and the exchange for their own operations
and returns one `InsolvencySettlement` that the shell applies.

| File | Role |
|------|------|
| `insolvency_type.h`, `insolvency_balance.h` | Stages, rungs, actions, refusals, the court record, plan inputs/outputs, the settlement; tunables |
| `insolvency_calc.*` | Pure formulas: the waterfall (`PayInPriority()`), `PlanRestructuring()` (absolute priority), term-loan capacity and installments, distress, probation ceiling, claw-back, Crown working line, cash reserve, settlement day, the decade rule, the going-concern price |
| `restructured_loan_type.h`, `restructured_loan_calc.*`, `restructured_loan_book.*` | **Restructured loans**: one loan, many creditors (`RestructuredShare` with seniority), holiday, equal installments paid pro rata, early repayment, a creditor's share sold or ended; served by the debt market after bonds and before company loans |
| `insolvency_court.*` | `InsolvencyCourt`: records, `CheckFiling()`, `Forecast()`, `OpenRestructuring()`, `Settle()`, `ReviewProbation()`, `OpenLiquidation()`, `StartAuctions()`, `SellCompany()`, `Dissolve()`; `InsolvencyEnvironment` (what it reads of the game) |
| `insolvency.cpp` + `insolvency_base.h` | The shell: `GameInsolvencyEnvironment`, `ApplyInsolvencySettlement()` (Crown orders, cash flows, then the debt and stock settlements), upstream's sale and deletion, the subsystem `insolvency` (after `debt`) |
| `insolvency_cmd.*` | `CMD_INSOLVENCY` |
| `insolvency_query.cpp` | Queries of `insolvency_func.h` |
| `insolvency_news.cpp`, `insolvency_console.cpp` | Public news and the company's own advice; the console command `insolvency` |

**The ladder and its timing** (monthly, after every company's debt service, in company order):

| Rung | Enters | Lasts | Then |
|------|--------|-------|------|
| Arrears | a missed payment to any creditor, or an overdraft beyond what the Crown would still lend (`GetCrownOverdraftArrears()`: max(0, −cash − (max loan − loan))) | 3 months (`CREDIT_DEFAULT_GRACE_MONTHS`); advice every month, scripts get `ScriptEventCompanyInTrouble` a month before | paid: solvent; else the default |
| Restructuring proceedings | the default, if the company may restructure (none in the last 120 months) | to the first of a month ≥ 28 days on (`GetSettlementDate()`) | the settlement → probation |
| Filing (`InsolvencyAction::File`) | the company itself, when in distress: in arrears, or more due within 3 months than its cash and Crown headroom | **settled at once**, on exactly the terms `PreviewRestructuring()` showed (`Settle(…, &forecast)`) | probation |
| Probation | the settlement | 36 months | restrictions end, the Crown lends as before |
| Liquidation: sale | a default on probation, or one within a decade of the last restructuring | 2 months | sold (upstream's `CMD_BUY_COMPANY`), else auctions |
| Liquidation: auctions | the sale's end | 1 month | the company is deleted (CCA_DELETE, `CRR_BANKRUPT`) and its estate paid out |

**The settlement** (`PlanRestructuring()`, every claim at once, absolute priority). First the court
funds the overdraft (it becomes a senior Crown claim with the Crown loan, which is cancelled through a
`CrownLoanOrder`), seizes every lien and closes the company's auctions with the bids they have. Then:
(1) cash above a month's costs pays senior claims (banks, bonds, the Crown; the secured part of a
company loan ranks by its lien) before junior ones, pro rata within a rank; (2) up to 50 % of what is
left, and no more than half the EBIT can serve, becomes one restructured loan, seniors first (12 months of
interest only, then 24–96 equal installments, base + 1 % fixed; until the M2 review the holiday was free of
interest, a year of the creditors' money handed to the old shareholders and earnings that looked better
than the business); (3) the rest is cancelled for new shares worth
the equity the cancellation creates, less what the old shareholders keep — their equity if it was
positive, else the 10 % floor of the shares. The shares are priced on the company **as it will be**
(M2 engineering review, `GetRestructuringRevaluation()`): the equity after is the equity before, plus the debt
cancelled, plus what the earnings value gains when the claims' interest ends (`RestructuringInputs::annual_interest`,
the interest in the trailing earnings), the restructured loan's own interest starts, and the multiple of the
probation's first grade (CCC) replaces the default's (`multiple_before`/`multiple_after`, from the exchange's own
`StockMarket::Value()`). Priced on the company before, the old shareholders' part was worth several times what
the plan meant once the market saw the result. A filing keeps these inputs too, so it settles as previewed; the
distress panel and the filing dialog show the shareholders' equity before → after; (4) what the shares cannot pay for is written off, junior
claims first. A company that could pay therefore gives up control, not its creditors' money. Shares
for bank and bond claims go to the public float; a lending company receives a holding. With the
exchange closed nothing converts: only the shortfall that would leave the equity negative is written
off and the rest is termed out. Worked example (`dev/insolvency_scenario.sh`, company 2): owed 270k
(Union 172k, Meridian 98k), no cash above its reserve, equity 158k → 135k termed (79 installments of
about 2,413 from the 13th month, 6.3 %), 135k converted into 8,554 new shares (equity after 293k, so
the founder goes from 100 % to 54 %), nothing written off. An insolvent company (debt scenario): owed
522k → 58k termed, 139k converted, 325k written off, the founder keeps the 10 % floor.

**Unlisted companies.** A private company whose creditors receive shares is listed by the court
(`StockMarket::IssueToCreditors()`), so that the creditors' shares can be sold; a lending rival can
take control through the conversion (tested). A company without the exchange cannot convert (above).

**The Crown.** Proceedings freeze the maximum loan at the loan; the settlement cancels the loan (its
claim is settled with the others) and sets a working line of three months' costs (rounded up to the
loan step) for the probation; its end restores the maximum loan the company had
(`InsolvencyRecord::max_loan_before`).

**Probation** (`CourtRestriction::Probation` on the credit record; `GetCompanyCourtRestriction()`):
no dividends, buybacks, mergers or purchases of companies, no borrowing but the Crown's working line
(`BankRefusal::CourtOrder`, `DebtRefusal::CourtOrder`, `StockRefusal::CourtOrder`), no money given
away; the rating is capped at CCC, B after a clean year, BB after two. During proceedings the shares
do not trade (`TradingSuspended`) and nothing can be borrowed or repaid.

**Liquidation.** The court takes back the founder's dividends of the last four quarters (up to the
negative equity, into the estate), freezes the Crown, and offers the whole company through upstream's
sale of a bankrupt company at `GetGoingConcernPrice()` (vehicles, holdings at market, loans to others
at their value, earnings value; less the auction discount). A buyer's price pays the secured creditors
first, then the rest by seniority, then the shareholders (`SellCompany()`, from the
`company_acquiring` callback). Unsold: its free holdings and seized collateral are auctioned for a
month, then the company is deleted; `company_dissolving` (`Dissolve()`) closes the auctions, sells
what is left to the public at the reserve, passes its loans to others to the public, and pays the
estate out by seniority and the residual to the shareholders. A single player becomes a spectator
when the liquidation opens (as after a takeover); clients of a network game when the company goes.

**Upstream's bankruptcy.** `CompanyCheckBankrupt()` returns at once while banking is on: no
countdown, no sale offer from upstream's own logic, no deletion. What stays: upstream's sale machinery
(`bankrupt_value`, `bankrupt_asked`, the offers to AIs and humans, `CMD_BUY_COMPANY`), its deletion
(`CCA_DELETE`), `months_of_bankruptcy` (set to 1 in liquidation, for the admin port and the exchange's
retirement as bankrupt), `ScriptEventCompanyInTrouble`. With banking off nothing of the ladder runs.

**Removal paths** (every one settled):

| Path | What happens to the company's claims and receivables |
|------|---------------------------------------------------------|
| Liquidation sale (`CMD_BUY_COMPANY` on a company in liquidation) | the price pays creditors by seniority, the rest the shareholders; the buyer takes the business free of debts |
| Upstream's purchase outside the exchange (exchange closed) | as a sale, at exactly what the buyer paid (`GetCompanyPurchasePrice()`: the sale price when the company asked the buyer, upstream's takeover price otherwise; before the M2 review the court paid out the sale price of a company in liquidation that a buyer it never asked had taken over at the takeover price, creating or destroying the difference) |
| The exchange's merger | everything transfers to the acquirer (restructured loans too); a probation does not |
| Deletion (end of a liquidation, inactivity autoclean, a server's `reset_company`) | `Dissolve()`: liens seized, auctions closed, holdings sold, estate paid by seniority |
| A lender disappears | its loans and restructured-loan shares pass to the public at their value (`SellReceivables()`); the borrowers keep owing |
| A defaulter's seized shares pay a dividend | it goes to the creditor under the lien (`PayDividendsOnSeizedShares()`), not to the defaulter |

**A default is material and genuine (M2-C1).** (1) *Assets first*: in the month a company's arrears
would turn into a default (its default, or a relapse on probation), before the month's debt service, its
shareholdings free of pledges are sold to the public (`SellHoldingsBeforeDefault()`: an orderly sale at the
market with the broker fee and the seller's price impact, not limited by the monthly volume, issuer by
issuer, just enough to cover what falls due within the distress horizon beyond its cash); pledged shares
are its creditors' security and are seized by them; shares of a company in play or before the court are not
sold. (2) *Trivial sums are collected*: in that month, when everything overdue to banks, bondholders and
companies is at most `GetMaterialArrearsThreshold()` (the larger of £1,000 and 1 % of a quarter's recurring
costs: `CREDIT_MATERIAL_ARREARS_FLOOR`, `CREDIT_MATERIAL_ARREARS_COSTS`), it is paid in full even into an
overdraft (`DebtMarket::CollectTrivialArrears()`, the Crown advances it), and arrears that are still
trivial (an overdraft a few pounds beyond the Crown's headroom) never reach the default
(`CreditMarket::UpdateArrears(…, material, …)` holds the count one month short). In the months before,
arrears are arrears whatever their size (no dividends, grade C). The case that prompted it — a company on
probation liquidated over £174 while it held £259,000 of shares — now sells a few shares, or has the
£174 advanced. (3) *The stay*: once proceedings open (restructuring or liquidation:
`CourtRestriction::Proceedings`) no creditor charges, collects or accrues anything on its own:
`DebtMarket::RunMonth()` does no service for the company, `CreditMarket::AccrueDay()` accrues no bank
interest or overdraft, `DebtMarket::AccrueDay()` none on loans from companies; bond coupons falling due
are not paid. The claims stand as they were at the opening — no interest accrues during the stay — so
the settlement is the one the court showed at the opening; it differs only by the cash the business itself
earned or spent meanwhile (test "the stay: …").

**Abuses closed** (tests "abuse: …"): a solvent company that defaults loses control, not its debts;
a friendly junior creditor gets nothing while seniors lose; dividends banked within four quarters are
clawed back; once per decade; nobody can put another company into the court (only the company files,
and only in distress); a company on probation cannot merge or buy; a buyer in arrears cannot buy a
company; nobody can give money away in arrears, nor ever more than its cash holds beyond all its debts
and its escrow (M2 review: upstream's give-money command only kept back the Crown loan, so borrowed money
could go to a friend before a default, and a loan given back as a gift was a receivable made of nothing,
`GetGiveMoneyRefusal()`); a filing ends the tender offers for the filer too, as a default does
(`VoidTenderOffersBeforeCourt()`: before the M2 review offers for a company that filed stayed open across
its settlement and bought diluted shares at the old price). A savegame from before the ladder that is in
the middle of upstream's bankruptcy has its sale offer ended on load (`AfterLoadInsolvency()`, older saves
only): the ladder decides. **Best remaining:** dividends banked more than four
quarters before the default, funded by debt the banks were willing to lend (the rating and covenants
limit it), and the 10 % floor an insolvent founder keeps.

**Commands.**

| Command | Parameters | Actions |
|---------|------------|---------|
| `CMD_INSOLVENCY` | `InsolvencyAction action, uint32_t subject, Money amount` | `File` (subject, amount unused), `RepayRestructured` (subject = restructured loan, amount) |

**Queries** (`insolvency_func.h`): `IsInsolvencyLadderActive()`; `GetInsolvencyStatus()` (rung,
stage, arrears, deadline and months to it, what comes next, whether and when a restructuring is
possible, why filing is refused, what falls due soon, every restriction and until when, sale price,
claw-back, restructured debt); `PreviewRestructuring()` (per claim with the creditor named: swept,
termed, converted, shares, written off; founder stake before/after; every holder's stake after; the
new loan and its schedule; the claw-back and collateral expected; the settlement day);
`GetCompaniesForSale(viewer)`; `GetCompanySaleTerms()` (M2-D2: the price, what the business is worth now
part by part — `GoingConcernValue` from `InsolvencyCourt::GetGoingConcernValue()`, which `GetSalePrice()` now
uses —, the price the court would ask now, the vehicles, the cash and debts left with the estate);
`GetRestructuredLoans()`; `QuoteInsolvencyAction()`;
`GetInsolvencyRefusalMessage/Reason/Name()`, `GetInsolvencyRungName()`. Added for the banking windows
(M2-D1): `InsolvencyStatus::in_distress` (the court's own test, `InsolvencyCourt::IsInDistress()`, which
`CheckFiling()` uses too), `next_grade_ceiling` and `grade_ceiling_rises` (the probation's ceiling with a
clean record: `GetProbationCleanMonths()`, `GetProbationCeilingMonthsToRise()`, pure and tested);
`GetRestructuredRepaymentRange()` and `PreviewRestructuredRepayment()` (owed and next installment
afterwards, from an execution on copies). For other systems:
`RecordFounderDividend()`, `GetCompanyPurchaseRefusal()`,
`GetGiveMoneyRefusal()`, `AdviseInsolvencyArrears()`.

**News and advice.** Public, for the other players: before the court, restructured (who took what; a
filing's item), in liquidation, assets auctioned, sold, wound up. The company's own advice, instead of
those items, says at each step what happens next and when (the default, the settlement, the probation's
end), the terms after a settlement, the claw-back, and once when it falls into distress (M2-D1, see
"News policy of credit").

**Finance directors** (v2, M2-C2; see "Finance director"). In arrears they draw what the Crown still lends,
sell holdings and inject the founder's fortune, and repay the overdue amounts; when all of that cannot pay
they file a month before the default (`DecideDirectorCourtAction()`), two months before when
`PreviewRestructuring()` leaves the founder in control. On probation they repay the restructured loan early
(`GetRestructuredLoans()`, `CMD_INSOLVENCY`); a company in proceedings is not reviewed. They buy a company
in liquidation they have been offered (`GetCompaniesForSale()`) when its business earns its price back in
six years and they can pay (upstream's `CMD_BUY_COMPANY`, whose price the game loop books itself), and lend
only to rivals that are solvent (`GetInsolvencyStatus()`).
*For the GUI task*: a company window panel from `GetInsolvencyStatus()`, a "File for restructuring"
button with `PreviewRestructuring()` as its confirmation, a list of companies for sale. *Built in M2-D1*:
the banking window's Distress tab with its File and Repay buttons; the companies for sale are the next GUI task's.

**Saves**: `CPIN` (court records), `CPRL` (restructured loans), the credit record's `court` and
`grade_ceiling` in `CPBK`, `next_restructured` in `CPDM`; `CSV_INSOLVENCY`. Older savegames: every
company in no proceedings, never restructured.

**Diagnostics** (level 1): `Insolvency: company N <files for restructuring|restructuring proceedings
opened|restructuring settled|probation ended|liquidation opened|assets at auction|sold as a whole to
company M|wound up|dividends taken back from the founder>: amount, paid, lost, residual, founder before -> after,
date`; `Insolvency: company N: the maximum loan is now …`; `Debt: company N restructured loan made|pays
restructured loan|repays early restructured loan|claim settled by the court:|loan sold to the
public:`; yearly `Insolvency YYYY: company N: stage …`. Level 2: `Insolvency loaded: …` (round trips,
the multiplayer digest, the determinism check).

**How to test.** `./build/openttd_test.exe "[corporate]"`: `corporate_insolvency_calc.cpp` (waterfall,
plans for solvent/insolvent/worthless companies and without an exchange, random conservation and
absolute priority, monotonicity, the court's rules, the schedule, the director's rule),
`corporate_insolvency_court.cpp` (every claim type at once, filing = preview, a private company,
probation, relapse into a contested liquidation, a sale, the abuses, removal paths, a merger, a loan's
service), `corporate_insolvency_shell.cpp` (with real companies: overdraft arrears, filing, purchases,
deletion, banking off). In a real game: `sh dev/insolvency_scenario.sh` (INSOLVENCY SCENARIO OK; about
two minutes, in segments of four weeks so that no month escapes a save → load → save round trip): a filing, recovery and the end of probation; a forced restructuring, relapse and a sale as
a going concern; a forced restructuring, relapse, a contested auction and dissolution; save → load →
save identity at every stage. Since M2-C1 the third company first sells part of its holding before its
default (and, before the change, was liquidated over a few hundred pounds while holding shares worth
far more — the case that prompted the materiality rules); on probation it pledges the rest and spends
everything, so the interest on its restructured loan (due from the first month since the M2 review: the
holiday spares the principal only) and on the Crown's working line goes unpaid; the arrears soon become
material, so it relapses into liquidation, which auctions the pledged holding (`dev/gui_crash_test.sh` takes
the save of the segment before its winding-up). The materiality and the stay: `corporate_insolvency_court.cpp` ("trivial arrears
…", "the stay: …"), the sale before a default: `corporate_tender_shell.cpp`. By hand: `insolvency` and
`corporate drain <company>` in the console.

## Tender offers (`tender_func.h`, `tender_cmd.h`)

The announced, financed, contestable bid for the shares of a listed company a bidder does not own
(M2-C1): the instrument that puts control of a company whose founder let the stake slip below half in
play, on a timescale a human can follow and answer.

| File | Role |
|------|------|
| `tender_type.h` | `TenderAction`, `TenderRefusal`, `TenderEventKind`, `TenderOffer` (terms, escrow, financing, what each company tendered), `TenderCooldown`, `TenderRequest`/`TenderQuote`, `TenderSettlement`, the acceptance inputs and estimate |
| `tender_balance.h` | Every tunable, checked at compile time |
| `tender_calc.*` | **Pure**: minimum price, consideration, fee and failure cost, minimum shares, the condition, the public's acceptance and its estimate, the noise, pro-rata allocation, the outcome of a close and its chance, the fill ratio, the market's weight, the financing kept |
| `tender_book.*` | **The model** `TenderBook` over `TenderModels` (stock exchange, banks, debt market): quote/execute of every action, the common closing day, the close, the ends of offers, the market's reaction (`UpdateBidSupport()`), invariants |
| `tender.cpp` + `tender_base.h` | The shell: `ApplyTenderSettlement()` (debt market's shell, ledger, exchange's shell), the subsystem `tender` (after `insolvency`, before the directors), diagnostics, lifecycle |
| `tender_cmd.*` | `CMD_TENDER_OFFER` |
| `tender_query.cpp` | Queries of `tender_func.h` |
| `tender_news.cpp`, `tender_console.cpp` | The newspaper and advice; the console command `tender` |

**Why a book of its own, not the offer protocol.** An `OfferBook` offer is bilateral (one addressee
answers), immutable (terms change by withdrawing and making a new one) and lapses unanswered. A tender
offer is public (every holder and the public answer, each for itself), is raised in place (the holders'
tenders stand), competes with other offers for the same target under one closing day, and closes with a
resolution. Bending the protocol to that would have special-cased all of it; it stays what loans (and
later treaties) need.

**Life of an offer.**

| Step | Rule |
|------|------|
| Launch | A holder of at least 25 % (`StakeLevel::Tender`) — or anyone, once the target is in play — offers a price at least 10 % above the target's market price without any offer (`TENDER_MIN_PREMIUM`) for 5 %+ of the shares (or all there are), up to every share the public and the other holders own; the founder's never tender. At most the price at which the whole float is expected to tender
(`TenderBook::GetMaximumPrice()`, `TenderQuote::max_price`: the full-acceptance price of the public's reservation price,
about 30 % above the higher of market and fair value), or the minimum step over a rival if that is higher:
more buys no shares, it only gives money away (`PriceTooHigh`; M2 review: a staged offer between friends, or by a
bidder about to default, paid any premium to a friend's holding). The console's price `max` names it, and the
directors bid no higher. Optional condition: the bidder must end with more than X % (50 % = control, as a merger needs; 0 = none); it must be reachable. Bidder: not in arrears, no court order, at most 2 open offers, one per target, not waiting after a failed bid. Target: listed, not before the court. 1 % advisers' fee on the consideration, paid at once. |
| Financing | The whole consideration (price x shares sought) is held in **escrow** from the launch: it stays in the bidder's cash and balance sheet, but `GetAvailableMoney()` (upstream's, tagged hook) and `CheckCompanyHasMoney()` subtract it, so nothing — building, vehicles, scripts, dividends, trades, creditors' collection — can spend it. A bank that lends against shares (Union, Meridian) may finance part of it: at the launch it lends against the shares the offer will buy, counted at the market price at its advance, up to what it lends (`CompanyAccounts::committed_collateral`, which `DebtMarket::FillAccounts()` adds to `collateral`); the draw is an ordinary draw of its facility, drawn into the escrow. A bid is never a free bluff (fee, interest, failure cost, the money tied up) and its bank cannot strand it: the money is there, whatever a review or a call does meanwhile. |
| Open | Closes on the first of the month three months after the launch (`TENDER_OFFER_MONTHS`). Every offer for a target closes on the same day. Nobody trades the target's shares (`StockRefusal::TenderOpen`; holders tender or wait), the target issues no shares and cannot be merged. Holders tender (`Tender`: their free shares, replacing an earlier tender) or take back (`Untender`) until the close; pledged shares cannot be tendered, and only what is still free at the close counts. |
| Contest | A rival offer must beat the best price by 3 % (`TENDER_MIN_STEP`); a raise improves the price (by the step over its own and every rival's), the shares sought or the condition and worsens none; at most 3 raises per offer. A rival offer or a raise keeps every offer for the target open to the first of the month two months on (`TENDER_ANSWER_MONTHS`, so a director's monthly review always sees it), never beyond the first of the month six months after the first launch (`TENDER_CONTEST_MAX_MONTHS`). Finite steps, finite raises, one offer per bidder and target, a last day: the war ends. An offer cannot be withdrawn — except by a bidder a rival has outbid. |
| Close | Offers by price (best first; equal: earlier). One random number per target for the public's deviation (`DrawAcceptanceNoise()`, uniform within ±10 % of the float). The first offer whose condition the tendered shares meet buys them at its price — the public's tender and the free shares holders tendered to it — pro rata when over-subscribed (`AllocateProRata()`), outside the monthly cap and without the broker fee (`StockMarket::ExecuteTenderPurchase()`, ledger `TenderOffers`, a capital flow); threshold crossings are announced; with more than half the bidder may merge as today. An offer that fails buys nothing and the public's shares are weighed against the next offer at its own price — so an offer with a condition nobody can meet blocks nobody. Once one succeeded, the rest are outbid. Every offer that bought nothing (condition, outbid, withdrawn) costs 1 % of its consideration (`TENDER_FAILURE_COST`) and its bidder waits 12 months before bidding for the same target (`TENDER_COOLDOWN_MONTHS`). The financing of what was not bought is repaid from the escrow; the bank keeps lending in proportion to the shares bought (`GetAcquisitionDebtKept()`), which are pledged to it (`DebtMarket::PledgeAcquired()`). |
| Void | Target or bidder merged, removed or before the court: the offers end without cost or wait. Offers for a company that goes before the court repay their financing; a bidder before the court repays nothing (its creditors are stayed) — its escrow joins the estate. A filing ends the filer's offers first (`VoidTenderBidsOf()`). |

**The public's acceptance** (`EstimatePublicAcceptance()`). The public weighs the offer against its
*reservation price*: the higher of the market price without the offer and the fair value, times its
loyalty — the dividend record's bonus (100 %) plus half the rating's valuation adjustment, within ±10 %.
At exactly the reservation price 20 % of the float tenders; each 1 % of premium adds 2.5 %, up to 95 %.
The close adds the bounded noise. Examples: market and fair value £10, no record, rated BBB, offer £12 →
premium 20 %, 70 % expected (60–80 %); a reliable payer rated AAA (loyalty +10 %), same offer → reservation
£11, premium 9.1 %, 42.7 % (32.7–52.7 %). The price enters only through the premium, so a better price
never attracts fewer shares, for any given random number (`corporate_tender_calc.cpp` checks it over 2,000
random targets and price ladders). The range is what a bidder's bankers know (`GetTenderAcceptanceEstimate()`).

**The market's reaction** (`GetBidSupportWeight()`, `GetBidSupportedPrice()`). While an offer is open the
settled price moves from the undisturbed price (fair value x sentiment) towards the best offer's price by
90 % x the chance it succeeds x the share of a tendered share it buys (an over-subscribed offer buys part
of each holding); the chance is exact over the noise (`GetTenderSuccessChance()`, by bisection). Updated
daily and after every action (`StockIssuer::bid_price`, `bid_weight`, saved in `CPSM`); the close or the
offer's end puts the price back where it was. An offer that cannot succeed without holders' tenders moves
nothing until they tender. The founder's score counts the founder's shares at the **undisturbed** price
(`StockIssuer::GetUndisturbedPrice()`; the founder never tenders), and lenders value pledged shares at it
(`ShareAssets::GetValue()`); the quoted price, trades (none while open), buybacks and injections use the
supported one.

**Defences during an offer.** Founder capital injection: allowed, at max(supported price, fair value) — it
dilutes the bidder (its condition gets harder) but costs the score what the bid lifted. Buyback: allowed,
5 % a month, at the supported price, never below fair value; the 12-month issue/buyback gap still applies.
Dividend rise: allowed out of retained profits; it reaches the public's loyalty through the record, quarter
by quarter — never instant. Issue: refused (it would frustrate the offer). A friendly holder keeps its shares
(directors with 25 %+ never tender) or a white knight bids higher — with real money. `GetTenderDefenceCosts()`
prices each now.

**Leveraged buy-out and merger.** A bidder may pledge the target's shares it already holds, draw against
them, and finance the offer against the shares it buys; those end up pledged too. When it then merges the
target, those shares cease to exist (`DebtMarket::GetMergerPledgeTerms()`): each bank's lien ends, and the
bank is repaid whatever its loan exceeds its limit for the merged company — both businesses' assets,
earnings and debts (`CombineMergerAccounts()`, the target's facilities and instruments moved, the cancelled
shares gone). The merger's quote asks the acquirer for that repayment on top of the buy-out
(`StockMergerRequest::pledge_repayment`); `SettleMergerPledges()` ends the liens and repays before the buy-out.
A lending company's lien on those shares, or a seized one, still stops the merger (repay first). No bank is
ever left with a loan above what it would lend the merged company.

**Abuses closed** (tests "Tender book - abuse: ..."): an offer priced above what the whole float tenders at (a gift; refused); a bid to pump a holding (the founder's score and the
bidder's own valuation ignore the bid, nobody may sell into it, the bidder cannot withdraw, the price falls
back, it pays fee and failure cost); two friends bidding against each other (no score moves, both pay and
wait); a bidder in arrears, on probation or before the court; tendering pledged shares (refused, and only
free shares count at the close); a token bid to skip the monthly cap (10 % premium, 5 % of the shares,
fees, three months, public); a merger that leaves the acquisition lender unsecured (above); a perpetual
white knight (it must beat the best offer by 3 %, cannot withdraw while best, buys at its price what is
tendered, and a blocking condition blocks nobody). **Best remaining:** a friendly holder with a blocking
stake that never tenders — a legitimate defence that ties up the friend's capital — and a contest timed to
end on the last day of the contest window.

**Commands.**

| Command | Parameters | Actions |
|---------|------------|---------|
| `CMD_TENDER_OFFER` | `TenderAction action, uint32_t offer, CompanyID target, SharePrice price, ShareCount shares, BasisPoints condition, Lender lender, Money borrow` | `Launch` (target, price, shares sought, condition, bank and amount), `Raise` (offer, new price, shares, condition, more financing from the same bank), `Withdraw` (offer; only outbid), `Tender` (offer, shares in all), `Untender` (offer) |

Errors: `GetTenderRefusalMessage()`; reasons as sentences `GetTenderRefusalReason(refusal, bank_refusal, lender)`.

**Queries** (`tender_func.h`): `GetTenderOffers(viewer)` (every open offer: terms, escrow and financing,
market and fair price, premiums, best or not, raises left, the bidder's stake now and if filled, the
public's expected acceptance and range, companies' tenders, chance of success, the viewer's holding, free
shares and tender, months left), `QuoteTenderAction()`, `PreviewTenderAction()` (the quote with its
financing breakdown — consideration, escrow added, fee, borrowed, the bank's limit, collateral counted,
cash needed and available, closing day, failure cost — plus the acceptance, chance of success, stakes,
the quoted price afterwards, the most each bank would lend, cash after), `GetTenderAcceptanceEstimate()`,
`GetTenderDefenceCosts()`, `GetTenderHolderView()`, `GetTenderCooldownEnd()`. Added for the deal windows
(M2-D2): `GetTenderBidRange()` (for a launch or a raise: the market price and fair value, the lowest price —
the premium or the step over the best rival; a raise keeps its own price —, the price above which the public
tenders no more, pure `GetTenderFullAcceptancePrice()`; the shares there are, the fewest and the step, those
that give control, pure `GetTenderSharesForCondition()`; the stake now and the most a condition can ask),
`GetTenderCooldowns()`, `GetTenderResults()`; `TenderOfferInfo::failure_cost`; `TenderPreview` premiums over
market and fair value, and for a tender the proceeds if filled, the fill ratio and the expected proceeds.
**The record of recent takeovers** (`TenderBook::results`, the last `TENDER_RESULTS_KEPT` = 12, saved in `CPTR`,
dumped as `Tender loaded: result`): the shell records every end of an offer (succeeded, failed on its
condition, outbid, withdrawn, void) from the settlement's events (`RecordResults()`); a removed company
becomes "a former company". For other systems:
`IsCompanyInTender()`, `GetTenderEscrow()`, `GetTenderCommittedCollateral()`, `VoidTenderBidsOf()`.

**News and advice** (`tender_news.cpp`). Public: launched (price, premium, shares, condition, the close),
a rival offer, a raise, the result in numbers (shares bought, price, total, the bidder's stake; or what was
tendered against what the condition needed), a withdrawal. Advice: to the target's owner at a launch or a
rival offer (stakes, the deadline, the defences and their cost); to a holder (it can tender, what it holds
free, until when, that trading is suspended); a month before the close to a holder that has not tendered.

**Finance directors** (v2, M2-C2; see "Finance director"). They tender every free share to an offer that
pays 5 % over what the shares are worth (the higher of market and fair value) unless they contend themselves
(25 %+, a raid on the target, an offer of their own) (`DecideDirectorTender()`). A raider (an opportunist
for bargains when aggressive) launches an offer for control of a company in which it holds a quarter, or
one in play (a contest), at the lowest price `PreviewTenderAction()` gives its chance, below what control
is worth to it, financed from its own money or by the cheapest bank against the shares; outbid it raises
(`GetTenderOffers()`: best, raises left, chance) while that is worth it, else withdraws; after a failed
offer it waits (`GetTenderCooldownEnd()`). A board fights an offer for its company that could give the
bidder control with injection and buyback (priced as the exchange prices them during an offer), unless the
offer pays the board's welcome premium over fair value. No white knight yet.
*For the GUI task:* a "Tender offers" list (from `GetTenderOffers()`), a launch/raise dialog in the order
dialog pattern (price slider from the minimum, shares, condition, bank and amount; `PreviewTenderAction()`
as terms and verdict, `GetTenderRefusalReason()`), tender/take back buttons with `GetTenderHolderView()`, a
target's panel with `GetTenderDefenceCosts()`, the bid line on the price chart.

**Off.** Tender offers are part of the stock exchange (`corporate.stock_exchange`); they have no switch of
their own: the merger, which a tender only prepares, has none either, and a server that wants no takeovers
switches the exchange off. With banking off an offer is paid in cash (`FinancingRefused` for a bank).

**Saves**: `CPTB` (next offer number), `CPTO` (offers with what each company tendered), `CPTC` (failed
bidders waiting), `CPSM` fields `bid_price`, `bid_weight`; `CSV_TENDER_OFFERS`. Older savegames have no
offers, nobody waits, no price is supported. A complete savegame loads unchanged.

**Diagnostics** (debug level 1): `Tender: company N launches offer|launches a rival offer|raises offer #id
for company M: S shares at P, condition more than C, escrow E, closes D`, `... tenders to offer|takes back
its tender to offer ...`, `... offer succeeded:|offer failed on its condition: #id for company M at P: public
tendered, companies, bought for, stake before -> after, condition[, failure cost]`, `... offer outbid:|withdraws
offer|offer void: ...`; `Debt: company N merges company M: K pledged shares of it cease to exist, banks repaid R`.
Level 2: `Tender loaded: ...` (round trips, the digests).

**How to test.** `./build/openttd_test.exe "Tender*"`: `corporate_tender_calc.cpp` (acceptance: values,
loyalty, bounds, monotone in the price for any random number over random targets, the noise; pro rata
exact over random tenders; conditions, outcome, chance monotone, fill ratio, the market's weight and price;
price rules, costs, financing kept; the directors' rule), `corporate_tender_book.cpp` (a leveraged offer
end to end with exact conservation of money and shares across bidder, public, holders, bank and fees;
pro rata; a failed condition with cost and wait; a contest with a white knight, a blocking offer, raises,
withdrawal, the war's end; every defence and its cost; the bank that cannot strand; the leveraged buy-out
through a merger; a lending company's pledge stopping a merger; every abuse; voids),
`corporate_tender_shell.cpp` (the command against its test run with real companies, the escrow upstream
cannot spend, trading suspended, queries, the close through the subsystem; the sale of holdings before a
default). In a real game: `sh dev/tender_scenario.sh` (TENDER SCENARIO OK, WrightAI in
`build/tender_scenario/ai`, about 15 s): a leveraged offer that succeeds and ends in a merger (the pledge
ends, the bank repaid), one that fails on its condition (then refused while waiting), a contest won by the
player's white knight against an AI raider that raised (a director tenders to both), save → load → save
identity with offers open and after the merger. By hand: `tender` in the console.

## Finance director (`finance_director_func.h`)

Script AIs know nothing of the corporate layer; every AI company gets a built-in finance director
that acts on the exchange, the banks, the debt instruments, the court and the market for control
through the same commands a player posts. Director v2 (M2-C2) makes the AI companies live in the
credit economy: they borrow for the business and for deals, ride the cycle, lend to and prey on each
other, get into trouble and out of it, and win or lose control of companies.

| File | Role |
|------|------|
| `finance_director_type.h` | Personalities, aggression levels, `DirectorSnapshot` (what a director sees: `DirectorOwnCompany`, `DirectorCredit` — banks, bonds, loans, offers, liens, auctions, tender offers, companies for sale, the court —, `DirectorRival`), `DirectorAction` (kind, reason, amount, the figure behind it, bank, subject, loan terms, tender condition and financing), `DirectorMemory`, `DirectorMarkets` (every price and preview a rule asks for) |
| `finance_director_balance.h` | Every tunable: per personality `_director_profiles` (the exchange) and `_director_credit_profiles` (credit, lending, control), per aggression level `_director_aggression_profiles`, the constants of each module |
| `finance_director_calc.h/.cpp` | The assessments (spare cash, threat, debt ceiling), the review's budget and helpers (`DirectorReview`), and **`DecideDirectorActions()`: the modules in their priority order** |
| `finance_director_review.h` | `DirectorReview` and `DirectorBudget`, shared by the modules (internal to the decision code) |
| `finance_director_distress.cpp` | Module 1: arrears, filing, probation |
| `finance_director_equity.cpp` | Modules 2, 5, 7: liquidity (dividend cuts, sales for cash), defence, the board meeting |
| `finance_director_capital.cpp` | Modules 3, 6: obligations and covenants; capital for the business, idle cash, the cycle's target, bonds, pledges |
| `finance_director_lending.cpp` | Modules 4, 9: answers to loan offers and requests; offers to rivals, predatory loans, requests |
| `finance_director_takeover.cpp` | Modules 4, 8: answers to tender offers; mergers, tender offers, raids, auction lots for a raid, companies in liquidation |
| `finance_director_invest.cpp` | Module 10: the portfolio, auction lots as investments |
| `finance_director_log.h/.cpp` | **The wording**: `DescribeDirectorAction()`, the log line of an action and its reason |
| `finance_director_shell.h`, `finance_director_gather.cpp`, `finance_director_act.cpp` | The shell's parts: the snapshot from the systems' queries; `GameDirectorMarkets` (the queries behind `DirectorMarkets`), the check of an action against its system's quote, its execution as a command |
| `finance_director.cpp` + `_base.h` | **The shell.** Personalities at founding, the monthly review of every AI company, diagnostics, lifecycle |

**Decide → act.** Once a month (`economy_month`, after the stock exchange renewed the monthly
volumes and valued the companies, after the banks', the debt market's and the court's monthly work)
the shell builds a `DirectorSnapshot` for each AI company in company order (a company before the
court is not reviewed: the court decides). `DecideDirectorActions()` returns the actions and the new
memory. The shell checks each action against its system's quote (`GetDirectorActionRefusal()`),
executes it with `Command<>::Do()` as the company (see the command recipe, item 8) and logs it; a
merger, a purchase of a company and a filing end the execution. Each director sees what the directors
before it did this month. The rules keep every action within what the systems accept, so a refusal
(logged as `refused (reason)`) is a bug in the rules (or a stale estimate within the same review).

**One source of prices.** The rules compute no price, cost, proceeds or consequence themselves: every
amount comes from `DirectorMarkets` (`QuoteTrade()`, `PreviewCapital()`, `PreviewBank()`,
`PreviewBondIssue()`, `QuoteLoan()`, `PreviewPledge()`, `PreviewTender()`), which the shell answers
from the systems' own quotes and previews and the tests from a fake built on the same formulas
(`TestMarkets`, `src/tests/corporate_finance_director_fixture.h`). The snapshot carries what the queries
say: the banks' terms (`GetBankFacilityTerms()`: available, rate, dues, covenants' headroom), the bonds
on offer (`GetBondTermsOnOffer()`), the bonds outstanding with their maturities (`GetCompanyBonds()`), the loans, offers and liens, the auctions
(`GetAuctions()`), the tender offers (`GetTenderOffers()`: chance, best, raises left), the companies for
sale (`GetCompaniesForSale()`), the court (`GetInsolvencyStatus()`, `PreviewRestructuring()` when the
company may file), and per rival its grade, debt against asset value, the cheapest bank rate it could
draw at, arrears, rung, whether it is in play, whether the director must wait after a failed offer
for it, what it owes the director, and its largest holding it could pledge.

**The modules, in priority order** (`DIRECTOR_MODULES`; an earlier module spends first). In distress
(arrears, the court, probation) only the first five run — nothing discretionary happens before the
arrears are paid.

| # | Module | Rules |
|---|--------|-------|
| 1 | Distress | Arrears: file a month before the default when cash, shareholdings, the founder's fortune and the Crown's headroom cannot pay them (`DecideDirectorCourtAction()`); else draw what the Crown still lends to pay the banks, sell holdings (a raid's stake only when the default is a month away, or on probation), inject the founder's fortune, and repay the overdue amounts at once. On probation: repay the restructured loan early from cash beyond two reserves |
| 2 | Liquidity | A dividend the cash or the profits do not cover is cut; investments are sold when the business needs cash |
| 3 | Obligations | A called loan, the excess over a cut line, a bond or a loan from a company maturing within `DIRECTOR_DUE_HORIZON_MONTHS` (6): the cash is raised in time (another bank, investments) and the bank repaid; Meridian's covenants a grade or a quarter of the loan from breaking: refinanced at the Union or repaid before Meridian calls |
| 4 | Answers | Loan offers and requests addressed to the company (below); tender offers for its holdings (`DecideDirectorTender()`) |
| 5 | Defence | A threatening stake or tender offer, by personality: injection, buyback, dividend rise; an offer at the board's welcome premium over fair value is not fought |
| 6 | Capital structure | Capital for the business; idle cash repays the dearest debt; down to the cycle's target; bank debt termed out into a bond, a maturing bond refinanced; pledges released or made |
| 7 | Board meeting | Listing, issue, dividend policy (quarterly, staggered by company) |
| 8 | Takeovers | Merge what is controlled; raise or withdraw own offers; buy a company in liquidation; launch a tender offer, else raid through the market; auction lots for a raid |
| 9 | Lending | One offer or request a quarter: ask for what the business or a raid needs and no bank lends; offer idle cash to a rival; a raider's loan to a weak rival |
| 10 | Investments | Auction lots below value; the portfolio |

**The budget** (`DirectorBudget`): *own* money — the spare cash beyond every debt, the reserve and the
escrow, less the next dividend, standing bids and loans offered — pays for everything discretionary
(purchases, buybacks, mergers, bids, loans made, the own part of a tender offer, a company bought);
*liquid* cash — beyond the reserve and the escrow — pays everything (repayments too) and grows with
draws, bonds, loans taken, sales and issues; *credit* — the personality's debt ceiling of the asset value
(plus the aggressive setting's bonus) less the total debt and this review's borrowing — limits every
borrowing. A draw for a deal (`DrawForDeal()`) adds to the own money of that deal only; borrowing for the
business never does (its cash is the script AI's). Repayments never repay what the same review drew
(`GetRepayableBankDebt()`), and a bond that terms out bank debt counts only its fee against the ceiling.

**Capital for the business** (`GetBusinessNeed()`): when the script AI has spent its cash (below the
reserve) and its Crown loan (at least 90 % drawn), the business earns (earnings and EBIT above zero) and
earns on its vehicles (EBIT / their sale value) at least the Union's rate plus the personality's hurdle,
three months after the last tranche, a tranche of two reserves up to the cycle's debt target: a bond while
the base rate is at most the personality's (`bond_max_base_rate`) and the company may sell one (20 years
at ≤ 4 %, 10 at ≤ 6 %, else 5; never a maturity in the year of another bond), else the cheapest bank
that lends (Meridian only for a personality that takes dear money, and only if the business earns its rate
plus the hurdle), else a loan asked of the richest rival. When cash piles up (beyond two reserves, the
dues set aside and what a raid on borrowed money spends this month, `GetRaidSpend()`) the dearest debt is
repaid (Meridian, the Union, loans from companies); above the cycle's target the excess is repaid, with
investments sold for it if needed. A raid on borrowed money pays with the cash at hand before it draws (the
cash beyond the raid's own money is debt kept for the deal, carried on the purchase as `borrow`): otherwise
the director would repay the bank one month and draw the same money for the raid the next. Bank debt is termed out into a bond
while rates suit; a bond within two years of maturity is refinanced by a new one and redeemed (at rates up
to 2 % above the personality's: better now than at maturity in a squeeze), as is one whose coupon is 2 %
above today's with four years left.

**Lending.** A cash-rich director (spare cash ≥ four reserves) offers a rival that would take money
(`GetRivalCreditNeed()`, the borrower's rule seen from outside) — its Crown loan used and its cash below the
least reserve a director keeps (half the Crown maximum), or bank debt the loan undercuts by 0.5 % — a loan of
what it would take, 0.5 % below the rival's cheapest bank (never below the base rate plus the lender's
margin, so a lender with a wide margin finds no taker at a cheap bank), for three years,
within the lender's share of its spare cash and a tenth of its asset value per borrower: unsecured to a
rival rated at least its grade, against 150 % of the loan in shares of a third company the rival holds
(below 20 %; auctioned on a default) to one rated down to B. A raider offers a weak rival (B to CCC,
listed) with bank debt to refinance an unsecured loan of up to 30 % of its market value, a little below its
dear bank: a default converts the claim into its shares. A director proposes at most once a quarter and not
again within a year to the company that answered its last proposal (`DIRECTOR_LOAN_REPEAT_MONTHS`). A borrower accepts money it needs (the business, or arrears) that is
cheaper than its banks, or money that refinances dearer bank debt (repaid at once); it declines a loan
from a holder of 5 % or more that is 10 % of its market value (control risk) and one secured on a strategic
holding. A lender accepts a request of a sound borrower at its margin within its budget and exposure.

**Tender offers.** A personality that raids (raiders; opportunists for bargains when aggressive), while
the setting lets directors prey and no deal is being digested (12 months, and the debt besides the
Crown's back within the cycle's target), bids for a company in which it holds a quarter (or one in play,
then as a contest): for the shares that lift it to 55 %, on condition of more than half, at the lowest
price (bisection on `PreviewTender()`) at which the bankers give the offer the personality's chance
(65 % / 80 %), never above what control is worth to it (fair value plus its control premium: 30 % / 15 %)
nor above the exchange's ceiling (`TenderQuote::max_price`: more would buy no acceptance),
paid from its own money first, else financed by the cheapest bank that lends against the shares, and only
if the interest afterwards is at most a third of its EBIT. Outbid, it raises to the lowest price that wins
while that is below its worth, else it withdraws; a best offer short of its chance in the last month is
raised the same way. Controlled companies are merged when the buy-out and the debts fit (borrowing the gap
within the ceiling, for a personality that runs on debt); the target's own cash pays its part of the buy-out
(the merger is one transaction: `DirectorRival::merger_target_cash`, from `PreviewStockMerger()`), so a
cash-rich company is merged without a draw. A shareholder tenders its free shares to an offer
5 % over what they are worth unless it contends itself. A board fights an offer that may give its bidder
control (chance ≥ 30 %) by personality unless it pays the welcome premium over fair value (40 % / 20 % / 30 %).

**Personalities** (drawn at founding among those the fewest other AIs have, so three AIs are one of
each; older saves derive one from the founder's saved name, `president_name_2`, without the RNG):

| | Conservative | Opportunist | Raider |
|-|--------------|-------------|--------|
| Listing | when calm, after 6 months; 15 % | when shares are dear (≥ 13×); 30 % | at once; 40 % |
| Issues | for capital only; founder ≥ 60 % | also the yearly allowance in a dear market (≥ 15×); founder ≥ 45 % | for capital only; founder ≥ 55 % |
| Dividends (out of retained earnings) | 50 % of earnings, kept through dips | 25 %, trimmed with earnings | 10 % |
| Investing (expected return = yield + outlook) | dividend payers (≥ 2 % yield) returning ≥ 3 %, < 5 %, sold at +15 % over fair | returning ≥ 2.5 %, ≤ 15 %, sold at +8 % | returning ≥ 3.5 %, ≤ 10 %, sold at +10 % |
| Debt target (recovery / expansion / boom / recession / depression), ceiling | 15/15/10/10/10 %, 25 % | 40/35/10/20/30 %, 45 % | 50/45/25/30/45 %, 60 % |
| Business hurdle, dear money, bonds while base ≤ | 5 %, never Meridian, 6 % | 3 %, Meridian, 5 % | 0 %, Meridian, 8 % |
| Lending | 40 % of spare cash, BBB+ (B+ secured) | 25 %, BB+ (B+ secured) | predatory only: B to CCC |
| Raids | never | bargains (≥ 10 % below fair value) when aggressive | founder and other companies < 50 %: towards 51 %; < 60 %: a toehold of 25 %; borrows for it |
| Control premium, tender chance, welcome premium | —, —, 40 % | 15 %, 80 %, 20 % | 30 %, 65 %, 30 % |
| Defence from | contest (≥ 10 % that could win): injection, buyback, dividend | serious (≥ 25 %): injection, buyback | disclosure: buyback; contest: injection |
| Auction lots as investment | 85 % of value, below 5 % | 90 %, below 15 % | 92 %, below 10 %; a lot for a raid at value + 15 % |

**Aggression** (`corporate.ai_finance_aggression`): *passive* — no raids, tender offers, purchases of
companies, loans to win a rival or auction bids for a raid (`IsDirectorActionPredatory()`); borrowing,
lending, bonds and investing still happen; *normal* — raiders raid AI and human companies (trading at most
5 % above fair value, up to 80 % of the spare cash and their cycle's debt target); *aggressive* — 15 %
and 100 %, opportunists raid bargains, and every debt ceiling is 5 % higher. `corporate.finance_director`
switches the directors off (they keep what they hold). The board meeting staggering: company `c` meets in
months where `(month + c) % 3 == 0`.

**Add a rule.** Pick the module by concern (or add one to `DIRECTOR_MODULES` at its place in the
priority; say whether it runs in distress). A new `DirectorReason` (for a new command a
`DirectorActionKind`, its mapping in `GetDirectorActionRefusal()` / `ExecuteDirectorAction()` and in
`IsDirectorActionDiscretionary()` / `Borrowing()` / `Predatory()`); a function with a comment saying why
it acts; an action that spends what the action before it raises (a redemption paid by a new bond, a
repayment by a draw or an accepted loan) sets `DirectorAction::funded_by_previous`, so the review skips it
when that one was refused (M2 engineering review: the redemption then took the script AI's cash); its tunables in `finance_director_balance.h` (a profile column if personalities differ, checked by
`IsDirectorBalanceValid()`); spend only through the review's helpers (`Buy()`, `Sell()`, `BuyBack()`,
`SetDividend()`, `Draw()`, `DrawForDeal()`, `Repay()`, `RepayCompanyLoan()`) or by charging
`DirectorBudget` yourself; ask `DirectorMarkets` for every figure (data it needs goes into the snapshot,
gathered in `finance_director_gather.cpp` from `*_func.h` queries only; a missing query goes into the
owning system); describe it in `finance_director_log.cpp`; test it in
`corporate_finance_director_credit.cpp` (decision tests) — the property tests check every decision against
the budget, the ceiling, the distress rule and the setting.

**Read the log** (debug level 1; `dev/soak.sh` writes `build/soak/<run>/newgame.log`):

```
Director 3: personality Raider                          (at founding)
Director 1 (Opportunist): draws 168k from Union Commercial Bank - the business spent its cash (142k) and its Crown loan, earns 253k on its vehicles against a rate of 5.5%; debt 418k of asset value 1.5M
Director 4 (Opportunist): offers company 7 a loan of 152k at 9.8% for 36 months - idle cash lent to a sound rival that used its credit, cheaper than its bank; spare cash 626k
Director 0 (Raider): declines loan offer #20 of company 3: 235k at 14% for 36 months - the lender holds 25%: a default could hand it control
Director 4 (Raider): launches a tender offer for company 6: 4314 shares at 828.62, condition more than 50%, 1.8M borrowed from Meridian Capital - control in reach: the bankers give it 66%
Director 1985: company 0 (Raider, WrightAI): cash 1.6M, debt 1.4M, ..., raid target 7; rated AAA, debt 6.1% of asset value 22.7M (union 0, meridian 0, bonds 5 of 1.4M, owes companies 0, lent 0)
Director 1985: founders' net worth 548.2M (living 548.2M, retired 0)
```

One line per executed action: what (with the system's price) and why (the rule and its figure). Once a
year one line per company with the director's view of it and its credit (grade, debt against asset value,
each lender), and the founders' net worth in all. The systems' own lines (`Stock:`, `Bank:`, `Debt:`,
`Insolvency:`, `Tender:`) show the executions and what follows. `grep -a "Director [0-9]* (" newgame.log`
lists the actions. `python dev/soak_summary.py build/soak/<run> ...` counts what matters per run (bonds,
loans and defaults, auctions, arrears, restructurings, liquidations, tender offers, mergers, the grades,
debt by phase of the cycle, net worth by personality); `--pair new base new base ...` compares with a
baseline.

**Saves**: `CPFD` (per company: personality, raid target, months eligible, months since the last
dividend cut, defence, tranche for the business, bond, deal and loan offer, the company of the last loan
proposal, months each holding has been held), `CSV_FINANCE_DIRECTOR`. Fields missing from an older save load their defaults (`UINT8_MAX`: long
ago). A save from before `CSV_MARKET_SENTIMENT` has no holding periods: its holdings count as held long
ago, so the directors may sell them at once if a rule says so.

**Multiplayer.** The review runs in the game loop on every client from game state only (company
order, `is_ai`, the game RNG, the game settings) and executes with `Command<>::Do()`, so every
client executes the same commands in the same tick; nothing goes over the network and nothing
depends on the local company. A company bought in liquidation is paid with `SubtractMoneyFromCompany()`
after upstream's command, as the game loop books what autoreplace's commands return.

**Soaks (M2-C2).** Eight 45-year games (1951–1994) per build, `sh dev/soak.sh <run> <seed> 45 <ais> <map>
<aggression>`, against the same seeds with the M2-C1 director (`b_*`, the baseline; net worth = the
founders' net worth in the last year, living and retired):

| run | seed | AIs | map | aggression | bonds | loans | defaults | auctions | arrears | restructurings | liquidations | tenders (launched/won/contested) | mergers | last grades | net worth vs baseline |
|-----|------|-----|-----|------------|-------|-------|----------|----------|---------|----------------|--------------|----------------------------------|---------|-------------|-----------------------|
| A | 4242 | 8 | 512² | normal | 14 | 1 | 0 | 0 | 4 | 0 | 0 | 0/0/0 | 0 | AAA:7 BBB:1 | 640.8M / 530.3M (1.21×) |
| B | 1234 | 8 | 512² | normal | 2 | 6 | 0 | 0 | 2 | 0 | 0 | 3/1/0 | 1 | AAA:7 CC:1 | 592.6M / 625.1M (0.95×) |
| C | 777 | 8 | 512² | aggressive | 5 | 3 | 0 | 0 | 2 | 0 | 0 | 2/2/0 | 2 | AAA:8 | 460.4M / 568.7M (0.81×) |
| D | 31337 | 8 | 512² | aggressive | 5 | 8 | 0 | 0 | 0 | 0 | 0 | 0/0/0 | 1 | AAA:7 CC:1 | 491.8M / 617.9M (0.80×) |
| E | 2024 | 8 | 512² | passive | 0 | 0 | 0 | 0 | 2 | 0 | 0 | 0/0/0 | 0 | AAA:7 CC:1 | 588.6M / 513.7M (1.15×) |
| F | 1234 | 8 | 512² | passive | 0 | 0 | 0 | 0 | 2 | 0 | 0 | 0/0/0 | 0 | AAA:8 | 506.6M / 560.0M (0.90×) |
| G | 4242 | 4 | 256² | normal | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 1/1/0 | 1 | AAA:4 | 115.6M / 130.1M (0.89×) |
| H | 777 | 4 | 256² | aggressive | 2 | 2 | 0 | 0 | 0 | 0 | 0 | 0/0/0 | 2 | AAA:3 CC:1 | 235.7M / 233.9M (1.01×) |

What the soaks show. The script AIs earn far more cash than they can spend (most end with tens of
millions idle), so the credit economy stays calm: debt beyond the Crown is a few hundred thousand across
all companies and peaks in recessions and depressions (the business's tranches and the raids' borrowing
when prices are low), not in booms; grades are AAA most years, with a tail of B–CC companies (loss-making
script AIs, a raider after a deal). Raiders are the only heavy borrowers: they borrow to build stakes,
launch tender offers (six, four won, two failed on their condition) and merge (seven mergers), and a raider
that levered a raid into a recession was downgraded to C, had Meridian call its loan, fell into arrears
two dozen times and lost part of its stake to the pre-default sales before it recovered (a v4 batch; the
final batch, whose raids pay with cash first, has no such episode). Two restructurings settled in an
earlier batch; none in the final one. No auction, liquidation, loan default or contested offer occurred in
any batch: nothing was seized, and a contest is out of reach once the first bidder holds 45–50 % and the
founder holds the rest of a majority. Passive games borrow (bank draws) and offer loans but take no
company. Net worth against the baseline: 0.96× over all eight (normal 1.02×, passive 1.03×, aggressive
0.87×); the same seed moves ±10–20 % with any change in the directors, so the aggressive games' loss is the
one figure above the noise (a merged network runs under the acquirer's script AI).

Defects the soaks found and fixed (each with a test): repaying a bank and drawing the same money for a raid
in one review (the raid now pays with cash first, `GetRaidSpend()`); loan offers that the rival was bound
to decline, repeated every quarter (the lender now applies the borrower's rule, `GetRivalCreditNeed()`,
with the rate of the bank the rival owes, and does not ask the same company again within a year); a
merger the vehicle limits forbid, for which the director drew cash every month (the exchange now reports
the vehicle limit before the cash, `QuoteStockMerger()`); refinancing a bond the same review redeemed;
draws repaid in the same review; a bond's fee pushing the cash below the reserve.

## GUI recipes (`corporate_gui.h`, `*_gui.cpp`)

| File | Role |
|------|------|
| `corporate_gui.h` | Entry points: `Show…Window()`, the Corporate menu, `StockOrder` |
| `corporate_gui_common.h/.cpp` | **Shared helpers**: number formats, dates of dues (`GetCorporateDateString()`), grades and their colours, tables of figures (`CorporateFigures`), **tables with a header row** (`CorporateTable`, drawn whole or one column per widget), **panels** (`CorporatePanel`: paragraphs, figures and tables one below the other), colour icons, the price chart, the shareholder bar, the order descriptions (`GetStockOrderDescription()`), the sentiment's words (`GetSentimentLevelName()`, `GetSentimentText()`) |
| `corporate_toolbar_gui.cpp` | The Corporate menu |
| `stock_exchange_gui.cpp` | Stock exchange: sortable list (`WC_STOCK_EXCHANGE`, number 0) |
| `company_shares_gui.cpp` | Shares of one company: figures, chart, shareholders, order buttons (`WC_COMPANY_SHARES`, number = company) |
| `corporate_order_gui.h/.cpp` | **The order dialog of every system** (`WC_CORPORATE_ORDER`, number 0, child of the window it came from): amount, slider, live terms, verdict, confirm; what it orders is a `CorporateOrder` |
| `stock_order_gui.cpp` | The stock exchange's orders, a `CorporateOrder` each |
| `banking_gui.h` | The banking window's data (`BankingView`), its panel builders, `Show{Bank,Bond,Insolvency}OrderWindow()` |
| `banking_gui.cpp` | Banking of one company (`WC_BANKING`, number = company): summary, alert, tabs Rating / Banks / Bonds / Maturities / Distress, balance sheet button |
| `banking_rating_gui.cpp`, `banking_debt_gui.cpp`, `banking_distress_gui.cpp` | The builders: summary, alert and rating; banks, bonds and the maturity ladder; the insolvency ladder (`GetCreditorName()` names any creditor of any debt) |
| `banking_order_gui.cpp`, `insolvency_order_gui.cpp` | Draw and repay at a bank (the Crown through upstream's loan commands), issue and redeem a bond; file for restructuring, repay the restructured loan |
| `balance_sheet_gui.cpp` | Balance sheet of one company (`WC_BALANCE_SHEET`, number = company), also from upstream's finance window |
| `climate_gui.cpp` | Economy (`WC_ECONOMIC_CLIMATE`) |
| `founders_league_gui.cpp` | Founders' league, the score (`WC_FOUNDERS_LEAGUE`) |
| `deal_gui.h` | The parts of the deal windows: the shares window's tender panel (`SharesTenderView`, `BuildSharesTenderView()`), shared texts (`GetTenderConditionText()`, `GetTenderOutcomeText()`, `GetLoanSecurityText()`, `AddCompanyLoanEvaluation()`) and the `Show…OrderWindow()` of every deal order |
| `tender_panel_gui.cpp`, `tender_order_gui.cpp` | The tender panel (the contest, the offers, the viewer's position: its holding, its own offer, or the owner's defences); launch/raise, tender/take back, withdraw |
| `takeover_gui.cpp` | Takeovers (`WC_TAKEOVERS`, number 0): open offers, recent results, the viewer's waiting periods |
| `company_loans_gui.cpp`, `company_loan_order_gui.cpp` | Loans between companies (`WC_COMPANY_LOANS`, number 0: the local company's): offers received and made, loans both ways, what the selected one means; offer/request, accept, repay (decline and withdraw post at once) |
| `banking_collateral_gui.cpp`, `collateral_order_gui.cpp` | The banking window's Collateral tab (holdings: held, pledged, free; every pledge: to whom, for which debt, worth, lending value, owed, state); pledge, release |
| `auction_gui.cpp`, `auction_order_gui.cpp` | Auctions and sales (`WC_AUCTIONS`, number 0): lots, companies for sale, past auctions the viewer took part in; bid/withdraw, buy a company |
| `corporate_news.h/.cpp`, `corporate_news_gui.cpp` | Clickable news: `AddCorporateNewsItem(text, type, window, company, subject)`; `OpenCorporateNewsLink()` opens the window (hook in `news_gui.cpp`) |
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
* Query once per invalidation and keep the result, and query capital and merger terms with
  `StockQueryBasis::LastValuation` (no vehicle walk; the command re-quotes with `Now`). Never
  refresh from `OnGameTick()` or a timer.
* The shares window explains the price in words: a sentiment row ("Warm (+5.2%)") and a panel
  with the level's sentence, the latest news with their effect and age, and the outlook when it
  differs by 0.5 % or more; the dividend record with its streak, payout and bonus; the retained
  profits. The dividend order shows the retained profits, the largest dividend they pay and whether
  the cash covers the quarter; a dividend above the profits is refused in words
  (`STR_STOCK_ORDER_VERDICT_NOT_COVERED`).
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
| `stock.cpp` `InvalidateStockWindows()` | each daily price step (exchange open), month, quarter, year; every executed action; a company created, merged or removed | `WC_STOCK_EXCHANGE`, `WC_COMPANY_SHARES`, `WC_CORPORATE_ORDER`, `WC_FOUNDERS_LEAGUE` |
| `bank.cpp` `InvalidateCreditWindows(data)` | every bank, debt and court settlement (`ApplyBankSettlement()`, `ApplyDebtSettlement()`, `ApplyInsolvencySettlement()`), the quarter's reviews, a company removed (`CI_CHANGED`); every day's accrual (`CI_DAY`); upstream's loan commands (`CorporateOnLoanChanged()`) | `WC_BANKING`, `WC_BALANCE_SHEET`, `WC_CORPORATE_ORDER` (and repaints `WC_FINANCES`) |
| `climate.cpp` `AdvanceClimate()` | monthly | `WC_ECONOMIC_CLIMATE` (the exchange's climate strip follows with the stock month) |
| `stock.cpp` `InvalidateStockWindows()`, `tender.cpp` `InvalidateTenderWindows()` | as above; every tender settlement | also `WC_TAKEOVERS` (M2-D2) |
| `bank.cpp` `InvalidateCreditWindows(data)` | as above | also `WC_COMPANY_LOANS`, `WC_AUCTIONS` (M2-D2; they coalesce like the banking window) |

A new system adds an `Invalidate…Windows()` to its shell, called where its state changes, and
`InvalidateWindowClassesData()` for each class of its windows. The data says what changed
(`CorporateInvalidation`, `corporate_gui.h`): `CI_CHANGED`, or `CI_DAY` for a mere day, on which a
window skips what is expensive (the court's preview walks the vehicles). **Coalesce**: a month's work
settles every company in turn and invalidates once per company, and upstream calls `OnInvalidateData()`
once per call; the banking windows, the balance sheet and the order dialog only note the most thorough
invalidation in `OnInvalidateData()` (and close there when their company is gone) and query once in
`OnPaint()`, laying out again (`ReInit()`) when the data outgrew or shrank the layout.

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

**Order dialog options** (M2-D2). Besides its amount an order may offer up to `CORPORATE_ORDER_MAX_OPTIONS`
(6) choices, shown as rows of a label and a dropdown under the amount: `GetOptions()` returns them (label,
tooltip, the choices as text, the choice made) and `SelectOption(option, choice)` records a choice; the dialog
asks for the range, the options and the quote again after every choice and every invalidation (a counterparty
may be gone), and lays out again when the number of options changes. The order keeps its choices and builds
them from its system's queries (the companies, the rate band, the usual terms, the holdings, the banks that
lend against shares, the shares a bid may seek). Examples: a tender bid (price as the amount; shares sought,
condition, financing bank, part of the bank's limit borrowed), a loan proposal (principal; counterparty, rate,
term, security, what happens to it on a default), a pledge (shares; holding, bank).

**Order dialog pattern** (`corporate_order_gui.h`; M2-D1 made M1's stock dialog generic): one
window for every system; a system's GUI implements `CorporateOrder` over its queries and opens it with
`ShowCorporateOrderWindow(parent, std::make_unique<MyOrder>(…))` (one dialog at a time; it closes with
its parent). (1) `GetRange()`: the amounts accepted now from the system's `Get…Range()` query, with a
`step` (the Crown lends in steps of £10,000; the slider snaps to it) and, when empty, the refusal as a
sentence; (2) the amount (`GetAmountKind()`: a count, money typed in the player's currency, a price with
two decimals, or none — a merger, a filing, a redemption), a default (`GetDefaultAmount()`: the middle of
the range, or the current dividend), typed (`QueryString`) or chosen with the slider; (3) `Quote(amount,
invalidation)` on every change and invalidation returns the terms and consequences (`CorporateFigures`;
changes as "before → after", `GetChangeText()`) and the verdict: the refusal in red, a warning in orange
(the founder giving up the majority, a rating downgrade, a bank that would call its loan, a filing that
cannot be undone), a note otherwise; an action refused before it is priced shows its labels with "-";
`Quote()` may keep its last quote on `CI_DAY` when its preview is expensive (the filing); (4) confirm is
enabled only for an allowed quote and calls `Post(amount)` with exactly that amount;
`IsStillValid()` closes the dialog when the local company changed or a company is gone. The stock
exchange's orders are `StockCorporateOrder` (`stock_order_gui.cpp`: a `StockOrder` value, a row in
`_stock_order_texts`, its description in `GetStockOrderDescription()`); the credit orders are in
`banking_order_gui.cpp` and `insolvency_order_gui.cpp`. A new order: a class, its strings, a `Show…()`.

**What a viewer may see** (M2-D2; `disclosure_func.h`, the one rule): `GetCompanyDisclosure(viewer, company)`
gives `Own`, `Insider` (a stake of `DISCLOSURE_INSIDER_LEVEL`, 10 %, GAME_PLAN §5.2) or `Outsider` (anyone else,
spectators too). The company and insiders see everything. An outsider sees **public** facts exactly (name,
listing, a listed company's market data and published accounts — price, value, earnings, book value, dividends,
retained profits —, disclosed stakes of 5 %+, the grade and its date, announced events: arrears and their
amount, the court's rung and deadlines, a call, offers, auctions, a sale and its price; bonds outstanding;
the league), **coarse** figures (`GetCoarseMoney()`: two significant digits, shares to whole percent; drawn
"~£1,200,000" by `GetCorporateFigureString()`/`GetCorporateShareFigureString()`, and exact below £100): the
balance sheet's totals, what it owes each bank, what falls due, an unlisted company's value and accounts, the
undisclosed stakes lumped together; and nothing **private**: the score and components and their levers, the
banks' limits, build-up, covenants and headroom, the bonds it could issue, loans between companies, pledges,
the court's plan, distress before arrears. Applied in the shares window (unlisted figures, the register), the
exchange (an unlisted company's value), the banking window (summary, Rating, Banks, Bonds, Maturities,
Collateral, Distress, footer) and the balance sheet. Display policy only: no game state reads it.

**Dates** (M2-D2 replaces the note below): `GetCorporateDateString()` is upstream's way of showing a day of the
economy: "Mar 1955" in calendar timekeeping, "in 3 minutes" / "2 minutes ago" in wallclock timekeeping (an
economy month is a minute; the calendar may stand still); `GetCorporateMonthsString()` is
`{UNITS_MONTHS_OR_MINUTES}`. Strings embed them as `{RAW_STRING}`, so write "closes {RAW_STRING}" or "due
{RAW_STRING}", never "on {RAW_STRING}". The news items that used `{DATE_SHORT}` use it too. Durations of rules
are `{UNITS_MONTHS_OR_MINUTES}` (a count of economy months) or `{UNITS_YEARS_OR_MINUTES}` (years) in the strings
themselves (M2 engineering review: "{NUM} months" was wrong under wall-clock timekeeping); never `{NUM} months`.
Durations in days ("lapses after 45 days") are still `{NUM} days`.

**Clickable advice** (M2-D2): post every news item of the corporate layer with `AddCorporateNewsItem()`, naming
the window it opens (`CorporateNewsWindow`: shares, banking, takeovers, loans, auctions) and a company or a
subject to select (an offer, an auction). `ShowCompanyLoansWindow(select)` and `ShowAuctionsWindow(select)`
select in an open window too. `NewsItem::data` must never be read as `CompanyNewsInformation` unless it is one
(see "Traps").
The M2 engineering review's walkthrough (every action of every command: reachable, previewed, outcome told,
victim told) added what was silent: stake advice and the listing/dividend advice open the company's shares
window (they were plain items); a void tender offer is told to its bidder (escrow free, no cost) and the
newspaper; a withdrawn or void loan proposal to its addressee; a losing bidder learns who bought the lot and
whether its bid was passed over (arrears or cash at the close), or that the auction was cancelled; a lending
company what the auction of its borrower's pledge paid it; a pledger's seizure advice opens its lot; a loan
from another company falling due is warned like a bond; a restructured loan's first installment is announced
a month ahead. Columns of the viewer's own position ("You tendered", "Your bid", the exchange's "Your stake")
are left out for a spectator (and the target's owner); a company for sale says the vehicle limit, not "not
asked yet", to a buyer upstream's sale never asks. Still silent: a holder that tendered is not told its fill
at the close (the Takeovers results show it); a Crown draw from upstream's finance window has no preview.
The screenshot review of the same pass (every tour at 100 % on 1440x900 and 200 % on 1920x1080) found no window
cut off; the tallest, the Distress tab of a company with five creditors, leaves 4 px at 200 % and grows a row per
creditor (move the settlement preview to the filing dialog, or make the table scroll, before claims multiply).
Left for a GUI pass: whole paragraphs in pure red and real figures in disabled grey are hard to read; the
small-font notes are tiny at 100 %; the tender panel names each defence three ways; the shares window and the
Banks tab are long lists without group headings; an order dialog with "Allowed now: none" still previews an
amount of 1; history rows of the Takeovers window ignore its colour legend.

**Tables and panels** (for the next windows of lists and reports). `CorporateTable`: a header row
(titles in black, a rule) and rows of cells (`CorporateCell`: text and colour; labels `TC_GOLD`, figures
`TC_WHITE`, problems orange or red); the first column is left-aligned and takes the space the others
leave, every other column is right-aligned to its widest cell; `rule = true` draws a total's line.
`GetCorporateTableSize()`/`DrawCorporateTable(r, table, highlighted)` draw it whole (a highlighted row
for a selection; `GetCorporateTableRowAt()` for clicks: the bond list); `GetCorporateTableColumnSize()`/
`DrawCorporateTableColumn()` draw one column per widget, so buttons can sit under each column (the banks).
`CorporatePanel`: paragraphs (`AddText(text, colour, font)`), figures and tables one below the other;
`GetCorporatePanelSize(panel, text_width)` lays paragraphs out for a width (`ScaleGUITrad()`), so a
panel is a whole tab in one `WWT_EMPTY`. Build them from queries once per invalidation; draw only.

**Tabs** (`banking_gui.cpp`): text buttons over an `NWID_SELECTION` of panels, the shown one lowered; a
stacked widget takes the size of its largest plane, so the content widgets of the other tabs ask for
no size (`GetWidgetTab()`) and the window is laid out again on a switch: it fits the tab shown in height,
and since M2-D2 keeps its width (the summary asks for the widest tab's width, `GetWidestTab()`). The banks'
characters moved into their columns' tooltips, so the Banks tab fits 1080 lines at 200 % (about 910). A tab
that only matters sometimes (Distress) sits in a selection of its own and is the tab a window opens on
while it matters. Buttons of a company's own orders sit in selections shown for its owner only; a
disabled one says why in `OnTooltip()` (`STR_BANKING_TOOLTIP_REFUSED`).

**Reaching windows**: the Corporate menu has Banking (the local company's; shaded for a spectator and
while banking is off) after a divider, then after another divider the deals: Takeovers (shaded while the
exchange is closed), Loans between companies ("(2 awaiting your answer)" while offers wait; shaded for a
spectator and while banking is off) and Auctions and sales. Another company's banking opens from its shares
window ("Banking" in the chart row); a company's balance sheet from its banking window and from upstream's
finance window. The tender panel opens in the target's shares window (offers listed in Takeovers open it;
"Tender offer" / "Raise offer" in the trade row launches); the defences' buttons open the capital orders.

**Dates** of dues: see "Dates" above (M2-D2).

**Visual verification** (GUI code that was never rendered is wrong in ways the source does not show):

```sh
sh dev/stock_scenario.sh    # once: build/stock_scenario/runs/f.sav (needs WrightAI, see Traps)
sh dev/gui_scenario.sh      # ~30 s headless: build/gui_scenario/gui.sav, a listed human company with a
                            # rival on its register and a stake in it, a retired founder, a long name
sh dev/gui_screens.sh       # ~20 s, the real game, minimised: build/gui_screens/screenshot/magnate_NN_<step>.png
sh dev/gui_screens.sh build/gui_scenario/gui.sav build/gui_screens_200 200   # at 200 % interface scale
sh dev/gui_crash_test.sh    # a few minutes headless, assertions on: every window and dialog open for
                            # thousands of ticks as the human company, a spectator, another company,
                            # exchange off; the banking windows in every state, seen by others, a company
                            # wound up under them, banking off
sh dev/banking_scenario.sh  # ~30 s headless: build/banking_scenario/{healthy,arrears,court,probation}.sav
sh dev/gui_screens.sh build/banking_scenario/court.sav build/shots/court 100 banking            # banking tour
sh dev/gui_screens.sh build/banking_scenario/court.sav build/shots/court_200 200 banking 2560,1440
```
**Staging deals** (`dev/deal_scenario.sh`, from `banking_scenario`'s `healthy.sav`, about a minute):
month by month, each run from the middle of a month to the middle of the next with its orders on the first
between, the human company 1 and the AIs act through the console (the money cheat for rich founders,
`corporate drain` for companies that spend everything); the script then loads every month's save at debug
level 2 and picks the first that shows what each save is for: `target.sav` (company 1 the target of a
contested offer, company 12 over 25 % on its register), `bidder.sav` (company 1 bidding against company 14 for
company 5, financed by Meridian Capital), `loans.sav` (offers received and made, loans both ways, one secured
by 1,000 shares of company 12), `auction.sav` (a pledged holding, company 10's seized shares at auction, company
7 for sale after a filing and a default on probation). Prints DEAL SCENARIO OK. Timing is found, not assumed:
if a change of the economy moves a month, the picker still finds the save or says which is missing.
`sh dev/gui_screens.sh build/deal_scenario/<save>.sav build/shots/<save> 100 deals` takes the deals tour
(`AddDealTourSteps()`: the Corporate menu, the tender panel and every tender order the save allows, Takeovers,
the loans window and its orders, the Collateral tab with pledge and release, a draw with the covenants
afterwards, the auctions window with a bid and a purchase, an outsider's and an insider's banking, balance sheet
and shares, the deal advice samples (`PostDealNewsSample()`), and the windows as a spectator); at 200 % pass
`2560,1440`. `gui_crash_test.sh` runs `deals_<save>` (every deal window and order through four months),
`deals_spectator`, `deals_rival`, `deals_gone` (a company for sale wound up under its buy dialog) and
`deals_off`.

**Staging credit states** (`dev/banking_scenario.sh`, from `gui.sav`): the human company first buys a
business (tender offers and mergers of two AI companies: without vehicles there are no earnings, so no
limits worth the name and no restructured loan), then borrows at the three banks and sells two bonds
(`healthy.sav`, rated A), then spends everything at the start of every month (`corporate drain 1`):
missed interest, arrears, Meridian's call (`arrears.sav`), a month before the default (`court.sav`: the
preview terms out, converts and dilutes the founder), the settlement (`probation.sav`: the restructured
loan in its holiday). Saves are taken mid-month. Company 12 (an AI holding 25 %) is the rival viewer.
The banking tour (`corporate tour <prefix> banking`) shows every tab, every order dialog, the balance
sheet, the finance window with its button, the company seen by a rival and the credit advice samples
(`PostCreditNewsSample()`); at 200 % pass a 2560,1440 screen, as a player at that scale has.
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

## Multiplayer check (`dev/multiplayer_check.sh`)

`sh dev/multiplayer_check.sh [seed]` (Git Bash; about 4 minutes; prints `MULTIPLAYER CHECK OK`): a
dedicated server and a headless client on this machine play two network games.
1. *directors*: a new game with four script AIs and their finance directors; the client founds a
   company of its own and, from a monthly console script, trades shares (`stock buy me …`), tries a
   dividend (refused: no profits yet) and an injection, and borrows from and repays the Crown
   Savings Bank (`bank draw me crown …`), pledges shares to Meridian Capital and releases them, and
   offers an AI company a loan, which its director declines, all through the network. 4 years (`MP_YEARS`).
2. *human*: the server loads `build/gui_scenario/gui.sav` (one made by an older build is migrated
   on the server's load, and the client gets the migrated map); the client joins as a spectator and the
   server moves it into the listed human company (`move 2 1`: upstream admits a client to a company
   only with its key on the company's allow list, and a single-player company's list is empty),
   which then posts its capital actions and trades and draws on and repays all three banks, issues
   and redeems a bond, pledges and releases shares and offers an AI a loan; the directors are
   switched on. 2 years.
3. *restructure* (M2-C1): a single-player run takes the tender scenario's last save
   (`build/tender_scenario/runs/merger.sav`): the player's company (company 6: rated BB, rich, 27 % of
   company 5) pledges its holding to Meridian Capital, repays the Crown and borrows all Union Commercial
   and Meridian lend (`build/multiplayer/restructure_prep/borrowed.sav`). The server loads that; the client
   is moved into company 6, launches a tender offer for company 5 that closes two months later, then gives
   cash to company 4 (`corporate give me …`, now allowed in a network game for one's own company:
   upstream's ordinary command) in halving amounts from 2^24 pounds down to 1,024, each of which the
   server pays or refuses (since the M2 review only what the cash holds beyond all the debts may be given),
   and spends the rest on shares of the other companies (halving numbers, executed or refused) which it
   pledges to Meridian Capital the month after, so that nothing is free to sell before the default; it
   misses its interest: arrears, Meridian's call, the default, restructuring proceedings (the stay), the
   settlement. 2 years. The borrowing is prepared in single player because a client's console
   computes "max" from the state before the month's work, which the server does before the command
   arrives: a draw of the whole limit was refused by a few pounds.
4. *liquidate*: a single-player run takes the same save, has company 6 borrow from the Crown, spend
   everything, file, repay its restructured loan and wait out its probation, then borrow as in phase 3
   (`build/multiplayer/liquidate_prep/borrowed.sav`); in the network game the client spends its cash as in
   phase 3 and, restructured less than a decade ago, the company defaults into liquidation: the sale, the auctions,
   its end (the client watches as a spectator). 2 years.

**Verdict.** Both processes run at desync debug level 1 (upstream's `commands-out.log`, see
`docs/debugging_desyncs.md`). Upstream's client disconnects on a random-state mismatch (`sync_err`).
The corporate layer adds `msg: <date>; <fract>; corporate state <hash>`, written once per economy
day by every process (`LogCorporateStateDigest()` in `CorporateOnStateGameLoopEnd()`): an FNV-1a
hash of `DescribeCorporateState()`, the dump of every subsystem (`CorporateSubsystem::dump`:
ledger, climate, stock market, banks with the court orders, debt market, insolvency court, tender book,
directors) and every company's money, loans and upstream's sale state (`months_of_bankruptcy`,
`bankrupt_value`, `bankrupt_asked`, `bankrupt_timeout`, which the court drives). A difference that leaves the random generator alone (a
trade on other terms, another valuation) shows there too. The check passes when the client played
to the server's last day, without a sync error, with the same digest every day. `MP_DESYNC_LEVEL=2`
also writes the full dump on the first day of every month (`corporate …` lines): diff them to find
the field. The `msg:` prefix keeps the lines out of upstream's command replay. A new subsystem's
state belongs in its `dump`, or the check cannot see it.

**Isolation.** The server binds to `127.0.0.1:<MP_PORT>` only (`-D 127.0.0.1:3999`: TCP and UDP),
and the check fails if netstat shows either process listening anywhere else; loopback sockets do
not trigger the firewall prompt. `server_game_type = local` (no game coordinator, invisible),
`use_relay_service = never`, `participate_survey = no`; nothing opens the content service. The
dedicated server allocates a console window on Windows (`CreateConsole()`): it is started hidden
through `dev/multiplayer_process.ps1 -Start` and closes with the server, which quits by itself after
the last month (a chain of `schedule on-next-calendar-month` scripts). The client runs `-vnull` and
is stopped when the server has gone. A trap stops both on any exit; a watchdog
(`multiplayer_process.ps1 -Watch`) stops them should the shell itself be killed.

**What it found.** (1) The headless client never finished joining: upstream sent a frame's sync
packet after its frame packet, and a client that never sleeps played the frame before it knew of
the check (fixed, see "Upstream touchpoints"). (2) A hidden process on Windows 11 sleeps in steps of
15.6 ms (the timer resolution it asked for is ignored while no window of it is visible), and the
dedicated server's console poll waits 1 ms per tick, so it ran at about 70 ticks a second whatever
the speed; `-Start` exempts the process (`SetProcessInformation(ProcessPowerThrottling,
IGNORE_TIMER_RESOLUTION)`), and the server then runs the 2000 % the check asks for (`corporate speed
2000` on the server). (3) No desync of the corporate layer: 1461 and 717 days with identical
digests. (4) M2-B1: loan offers to AI companies lapsed (30 days) before their directors' next monthly
review in 31-day months, so most were never declined: the lifetime is 45 days now. The human
company of the second phase is rated CC–CCC, so its bond issues are refused (grade, leverage cap):
over the network the bond is exercised as a refusal only; `dev/debt_scenario.sh` covers the issue. (5) M2-C1: the client company of phases 3 and 4 is rated BB with a holding to borrow against (it
borrows in the single-player preparation; draws through the network are covered by phases 1 and 2), and
the court's restructuring and liquidation of it are covered (identical digests through the stay, the settlement, the sale, the auctions and the deletion), as is
a tender offer launched and closed through the network. **Not covered**: a GUI client, several clients, a client joining in the middle of a game
it has not seen from the start of a phase, a merger of the client's own company, a server save and
reload during the game.

## Traps

* **Assertions are on** in the dev build (`-DOPTION_USE_ASSERTS=ON` in `dev/build.cmd`), but release
  builds may have them off: never rely on `assert` for validation. A failed assertion opens a
  message box, also in `openttd_test` and in headless runs, and **the process then waits for ever**:
  a test or a headless run that never finishes is most likely an assertion. Pools assert that
  `CanAllocateItem()` was asked before every `new` (`REQUIRE(Company::CanAllocateItem())` in tests).
  To read the box of a hung `openttd_test.exe`: PowerShell UI Automation over its windows
  (`[System.Windows.Automation.AutomationElement]::RootElement`, the process's windows, all
  descendants' `Current.Name`); in M2-B1 it said "String 0x… is invalid" (see the next trap).
* **Unit tests cannot format any fork string**: there is no language pack, so `GetString()` of a
  `STR_…` asserts ("String 0x… is invalid"). Test the `StringID` a query returns (e.g.
  `GetStockRefusalMessage()`), not the sentence (`GetStockRefusalReason()`).
* A scheduled console script runs in the calendar month timer, before the economy timers of the same
  tick: the **economy date is still the last day of the previous month** when it runs. An offer made
  then lapses 45 days after that day; an auction that closes "on the first" still takes its bids
  (bids are valid until the closing day's monthly work closes it). A save made by `quit` from such a
  script is taken before that day's economy work, so a one-tick round trip from it is not identical:
  end a scripted run away from a month boundary (dev/debt_scenario.sh).
* Shell `sed` with `\|` in a replacement or a pattern that should be literal mangles the scripts
  (`\|` is alternation in a pattern and a literal `|` in a replacement): edit `dev/*.sh` with the Edit tool.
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
* **Hidden or headless processes on Windows** (the multiplayer check): a process without a visible
  window sleeps in 15.6 ms steps on Windows 11 (start it through `dev/multiplayer_process.ps1
  -Start`); a `-vnull` client never sleeps, which upstream's sync handshake did not expect (fixed,
  see the touchpoints); `fmt::print` to a redirected stderr or to a `script` log is buffered, so a
  process stopped with `taskkill /F` loses its last lines (close and reopen the `script` log to
  write it out; let a server quit by itself).
* Network games of single-player saves: a company's allow list is empty, so a joining client is
  made a spectator by the server while it may still think it plays the company it asked for; its
  first command as that company gets it kicked ("wrong company-id"). Join as a spectator and
  `move <client> <company>` on the server.
* Background jobs of a non-interactive shell ignore SIGINT, so `kill -INT` of a check started with
  `&` does nothing (and its trap cannot be set); test Ctrl-C with `set -m`.
* Debug levels used: 0 = data damage (also a broken invariant of the stock market, a director's
  command failing after its quote was accepted), 1 = lifecycle (company founded/removed/merged,
  after load, a director's personality), the climate (phase changes, one line per year), the stock
  exchange (every action, threshold crossing, missed dividend, one line per company per year),
  the banks (every credit event, a company's first rating, one line per company per year), the
  debt instruments (every event, one line per company with instruments per year) and
  the finance directors (every action with its reason, a refused action, one line per company per
  year), 2 = loaded ledger summary, full stock dump, bank state and director state per company,
  every quarterly rating review, paid dividends, 4 = every ledger flow, 5 = periodic dispatch, 6 = per subsystem.
* With `-c <cfg>` the personal directory is the config file's directory (the smoke run relies on it).
* The banks' interest accrues on the balance at the start of each economy day; the first day of a
  month accrues into the month that ends (its economy DAY timer runs before the MONTH timer), and
  `TimerGameEconomy::days_since_last_month` is that month's length when the month's work runs. A
  draw made on the first of a month (before the day's timers, e.g. from a scheduled script) pays one
  day of interest in the closing month.
* Scripted test scenarios must not depend on an AI's wealth: any change to the economy (interest,
  the climate's random draws) changes every AI's history. `corporate money <company> <amount>`
  (upstream's money cheat) makes a company rich for a test; leaving `difficulty.infinite_money` on
  lets the script AIs build without limit and run every company into the red.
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
* **News data**: `NewsItem::data` is any `NewsAllocatedData`; upstream's `GetStatusText()` cast it to
  `CompanyNewsInformation` unchecked (fixed with a tagged hook). Never post news data elsewhere without
  checking every reader. A crash that only the status bar's ticker triggers is timing-dependent: in a headless
  run it shows as a random exit with `0xC0000409` (PowerShell) or 127 (Git Bash) and no `exit.sav`.
* **The money cheat cannot push cash below zero** (a positive cost needs the money): to put a company in
  arrears, borrow at a bank that collects (Union, Meridian) and `corporate drain` it, as the scenarios do.
* **Scripting the scripts**: the Bash tool unescapes `\\` in heredocs passed to Python, so `\r\n` meant for a
  shell `printf` becomes real CR LF characters; write such patches to a file with the Write tool first, and
  open files with `newline=''` (Python on Windows otherwise writes CRLF).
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

**One entry point** (M2 engineering review): `sh dev/check_all.sh [--no-build] [--no-multiplayer]` builds, then
runs the unit tests, the smoke run, every scenario, the determinism check, the GUI crash test and the multiplayer
check in dependency order, independent steps at the same time (each script has its own `build/<name>`
directory), every step under a time limit (a failed assertion waits for ever), and prints one verdict:
`CHECK ALL OK` or `CHECK ALL FAILED: <steps>`, with `build/check_all/summary.txt` (seconds per step) and a log per
step. On the way out, also when interrupted, it stops every `openttd.exe`/`openttd_test.exe` it started from this
worktree's `build/` (by start time and path; other worktrees' and the user's games are never touched). Wall time
about 9 minutes on 12 cores (543 s at the M2 engineering review): the multiplayer check takes 7 of them and starts
as soon as the GUI and tender scenarios' saves exist; everything else is done in about 5 (the unit suite takes a
second, the scenarios 30-210 s each, the determinism check 100 s, the GUI crash test 100 s). A faster
suite would come from the multiplayer check (four phases of server and client, each generating or loading its own
world); the scenarios already run side by side. Not included: the screenshot tour (it opens the game's window).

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
# Judge the credit economy: long games with more companies on a larger map (45 years of eight AIs on
# 512 x 512 take 30-50 minutes; several may run at once, each in build/soak/<name>), then one row per run.
# A copy of the game (openttd.exe, lang/, baseset/, ai/) in another directory keeps a run going while
# build/ is rebuilt, and gives a baseline to compare with (the same seeds, before a change).
sh dev/soak.sh <name> [seed] [years] [ais] [map] [aggression] [game dir]
python dev/soak_summary.py --pair build/soak/<new> build/soak/<baseline> ...
sh dev/stock_scenario.sh                               # STOCK SCENARIO OK; needs WrightAI in build/stock_scenario/ai
sh dev/bank_scenario.sh                                # BANK SCENARIO OK; needs WrightAI in build/bank_scenario/ai
sh dev/debt_scenario.sh                                # DEBT SCENARIO OK; needs WrightAI in build/debt_scenario/ai
sh dev/insolvency_scenario.sh                          # INSOLVENCY SCENARIO OK; needs WrightAI in build/insolvency_scenario/ai
sh dev/determinism_check.sh [seed]                     # DETERMINISM CHECK OK (~5 min): same seed twice, and play-through
                                                       # versus save -> load in the middle, must end in identical states
                                                       # (tender offers open across the load in the middle since M2-C1;
                                                       # since the M2 review also a financed offer, bank debt against a pledge,
                                                       # a loan between companies and a company in arrears and before the court)
sh dev/tender_scenario.sh                              # TENDER SCENARIO OK; needs WrightAI in build/tender_scenario/ai
sh dev/deal_scenario.sh                                # DEAL SCENARIO OK (~1 min, needs banking_scenario's healthy.sav)
sh dev/gui_scenario.sh && sh dev/gui_crash_test.sh     # GUI SCENARIO OK, GUI CRASH TEST OK (needs the deal saves)
sh dev/gui_screens.sh                                  # GUI SCREENS OK; look at build/gui_screens/screenshot/*.png
sh dev/multiplayer_check.sh [seed]                     # MULTIPLAYER CHECK OK (~6 min, 127.0.0.1 only; needs the tender scenario's save): server + client,
                                                       # identical corporate state every day (see "Multiplayer check")
./build/openttd_test.exe "Stock market - buying every share below fair value*"   # the strategy statistics (INFO lines with -s)
grep -a "Stock news:" build/smoke/newgame.log          # what the newspaper made of every stake change
```

A stock save prints `corporate save version 0` and `opened empty ledgers for N companies`; a fork
save prints its version and the per-company ledger summary. M0 verified both, including a non-zero
ledger surviving save → load → save (with a temporary booking hack, since M0 has no money flows yet).
`regression/regression/test.sav` (upstream's regression game) is a stock save at hand. With the
climate, a stock or M0 save prints `no climate data in the savegame`, and a reloaded M1 save prints
the climate it was saved with (`Climate after load: …`).
