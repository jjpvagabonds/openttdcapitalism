# Magnate — engineering guide

Magnate is a fork of OpenTTD 15.3 that adds a corporate layer (stock exchange, banking, industry
ownership, the state, crime, diplomacy). Design and roadmap: `docs/magnate/GAME_PLAN.md`
(§8 = architecture). This file is the rulebook for anyone changing code. Everything is in English.

## Build, test, run (Windows, MSVC + Ninja + vcpkg)

| Task | Command (from Git Bash) |
|------|-------------------------|
| Build game + tests | `cmd.exe //c "dev\\build.cmd openttd openttd_test"` |
| Unit tests | `./build/openttd_test.exe` (Catch2; e.g. `./build/openttd_test.exe "[corporate]"`) |
| Headless smoke run | `cmd.exe //c "dev\\smoke.cmd 5"` (years; prints `SMOKE OK`) |
| **Everything** | `sh dev/check_all.sh` — build, unit tests, smoke, every scenario, determinism, GUI crash test, multiplayer; one verdict (`CHECK ALL OK`), about 9 minutes. `--no-build`, `--no-multiplayer` (the multiplayer step is 7 of the 9 minutes) for quick iterations. |

* Redirect build output to a file and read only the tail / the `error` lines; the full log is huge.
* Editing `src/lang/english.txt`, `command_type.h`, `settings_type.h` or other widely-included
  headers triggers a near-full rebuild (several minutes). Batch such edits; do not rebuild after
  each one.
* The build directory is shared. Never run two builds at once and never delete `build/`.
* New source files must be added to the `CMakeLists.txt` of their directory (`add_files(...)`,
  tests: `add_test_files(...)`).

## Architecture rules

1. **Fork code lives in `src/corporate/`** (plus `src/saveload/corporate_sl.cpp`,
   `src/widgets/*_widget.h`, `src/tests/corporate_*.cpp`, `src/table/settings/corporate_settings.ini`).
   Follow upstream file suffixes: `_type.h` (types/enums), `_base.h` (state), `_func.h` (queries for
   other systems), `_cmd.h/.cpp` (commands), `_gui.cpp`, plus ours: `_calc.h/.cpp` (pure formulas)
   and `_balance.h` (tunables).
2. **Upstream files get one-line hooks only**, each on a line carrying a `// MAGNATE:` comment
   saying why. Logic never goes into upstream files. `git grep "MAGNATE:"` must list every
   touchpoint. Do not reformat, reorder or "clean up" upstream code.
3. **Functional core.** Formulas are pure functions over plain input structs in `*_calc.*`: no
   globals, no pools, no `Random()` (pass random values in). They must be unit-tested. A thin
   layer gathers inputs from game state and applies results.
4. **Dependency direction**: `calc` ← `base/logic` ← `cmd` ← `gui`. Systems use each other only
   through `*_func.h`. GUI code never mutates game state except by posting commands.
5. **No magic numbers.** Tunables are `constexpr` in `*_balance.h` (with unit and meaning in the
   Doxygen comment) or game settings.

## Determinism (multiplayer safety) — non-negotiable

* Game state changes only inside command execution (`DoCommandFlag::Execute`) or game-loop timers.
* No floating point in game logic. Use `Money` and integer fixed point (basis points, 1/10000;
  helpers in `corporate_type.h`). Watch for overflow and for division order.
* `Random()`/`RandomRange()` only in the game loop or command execution; GUI uses `InteractiveRandom()`.
* Iterate companies/pools in index order. No iteration over unordered containers, no pointers as keys.
* Nothing in game state may depend on local settings, the local company, wall-clock time or window state.

## Commands

* Every player action is a `Cmd*(DoCommandFlags flags, ...)` in a `*_cmd.cpp`, declared with
  `DEF_CMD_TRAIT` in `*_cmd.h`, added to `Commands` in `command_type.h` (before `CMD_END`) and to the
  table in `command.cpp`. Study `misc_cmd.cpp` (`CmdIncreaseLoan`) and `economy_cmd.h` first.
* `Commands` is a `uint8_t` enum: slots are scarce. Give a system few commands and multiplex
  actions through an enum parameter.
* Validate everything on the server side: company validity, ownership, amounts > 0, limits,
  feature toggles. Return a `CommandCost` with a specific error string. The test run
  (no `Execute`) must change nothing and must predict the exec result.
* Never trust the GUI to have pre-validated; never let a company act for another company.

## Savegames

* Fork state goes in **fork-owned table chunks** in `src/saveload/corporate_sl.cpp`. Do not add
  fields to upstream `SaveLoad` descriptors and do not bump `SaveLoadVersion`.
* Fork-level migrations use the fork save version stored in the fork header chunk.
* A stock OpenTTD 15.x savegame must load, with fork state initialised to sensible defaults.
* Everything that affects game logic must be saved. Caches must be rebuilt after load.

## Strings, settings, GUI

* User-visible text: `src/lang/english.txt` only, inside the Magnate block at the end of the file
  (between the `##### MAGNATE BEGIN` / `##### MAGNATE END` markers). Prefix: `STR_CORPORATE_…` or a
  system prefix (`STR_STOCK_…`). Study neighbouring strings for parameter syntax.
* Settings: `_settings_game.corporate.*`, defined in `corporate_settings.ini`; one master toggle
  per system. When a system is disabled its commands fail cleanly and its periodic work is skipped.
* Windows follow upstream patterns (`NWidgetPart` tree, `WindowDesc`, `Window` subclass, widget
  enum in `src/widgets/`). Reuse existing widgets, sprites and the graph base classes; no new
  graphics assets (sole exception: the private-army unit sprite set, plan §5.7 and §8.3).

## Code style

`CODINGSTYLE.md` applies: tabs, `this->` for members, Doxygen comment on every file, type,
function and member, `stdafx.h` first and `safeguards.h` last in every `.cpp`, GPL file header as
in upstream files. Prefer `enum class`, strong types and `constexpr`. Keep functions short; one
responsibility per file.

## Definition of done

* Builds with no new warnings and `sh dev/check_all.sh` prints `CHECK ALL OK` on the final tree
  (run the full suite once at the end; use `--no-multiplayer` while iterating). No game or build
  process is left running.
* New formulas have unit tests (boundaries, monotonicity, conservation of money).
* No magic numbers; every upstream touchpoint tagged; strings in English.
* Workers do **not** run `git commit`, `git stash`, `git reset` or `git checkout` — the
  orchestrator reviews and commits. Leave the tree in a building state.
* Report back briefly: what was built, files added, upstream files touched, known gaps,
  deviations from the plan (with reason).
