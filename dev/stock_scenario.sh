#!/bin/sh
# Headless stock exchange scenario (docs/magnate/DEV_NOTES.md, "Stock exchange"): plays a new game
# with three AI companies for four years, then four more years in which the console command "stock"
# posts the exchange's real commands: three IPOs, dividends, monthly stake building, follow-on
# issues, a founder injection and a merger through upstream's acquisition. Finally a save -> load ->
# save round trip must give an identical dump of the market. Prints STOCK SCENARIO OK.
#
# Usage (Git Bash, from the repository root):  sh dev/stock_scenario.sh [work dir]
#   work dir  default build/stock_scenario; it needs WrightAI (an AI without library
#             dependencies) in <work dir>/ai:  python dev/fetch_ais.py --dest <work dir>/ai WrightAI
#
# Everything happens in the work dir: openttd.cfg, scripts/, runs/<run>.log|.sav|.console.log.
set -e

REPO=$(cd "$(dirname "$0")/.." && pwd)
EXE="$REPO/build/openttd.exe"
WORK=${1:-"$REPO/build/stock_scenario"}
TICKS_PER_YEAR=27010

fail() { echo "STOCK SCENARIO FAILED: $*"; exit 1; }
[ -x "$EXE" ] || fail "$EXE not found; run dev/build.cmd first"
ls "$WORK"/ai/WrightAI*.tar > /dev/null 2>&1 || fail "no WrightAI in $WORK/ai (python dev/fetch_ais.py --dest $WORK/ai WrightAI)"

cd "$WORK"
rm -rf runs scripts save
mkdir -p runs scripts
printf '[gui]\r\nautosave_on_exit = true\r\n[difficulty]\r\nmax_no_competitors = 3\r\ncompetitors_interval = 0\r\n[game_creation]\r\nmap_x = 8\r\nmap_y = 8\r\n[ai_players]\r\nWrightAI = \r\nWrightAI = \r\nWrightAI = \r\n' > openttd.cfg

# run <name> <save to load, or -g for a new game> <ticks> <debug level>
run() {
	rm -rf save/autosave stock_console.log
	printf 'debug_level corporate=%s\r\n' "$4" > scripts/autoexec.scr
	if [ "$2" = "-g" ]; then LOAD=""; else LOAD="$2"; fi
	"$EXE" -vnull:ticks="$3" -snull -mnull -g $LOAD -G 777 -x -c "$WORK/openttd.cfg" 2> "runs/$1.log" || fail "run $1 exited with an error"
	[ -f save/autosave/exit.sav ] || fail "run $1 wrote no save"
	cp save/autosave/exit.sav "runs/$1.sav"
	if [ -f stock_console.log ]; then cp stock_console.log "runs/$1.console.log"; fi
	! grep -a "inconsistent market" "runs/$1.log" || fail "run $1 broke an invariant of the market"
}

# Four years of accounts for the AIs, so they may list.
rm -f scripts/game_start.scr
run start -g $((4 * TICKS_PER_YEAR)) 1

# A loaded game is still paused while scripts/game_start.scr runs (MoneyManagement commands fail):
# act at the start of the next month instead. Only one script can be scheduled at a time.
printf 'script stock_console.log\r\nschedule on-next-calendar-month scripts/phase.scr\r\n' > scripts/game_start.scr
printf 'stock buy 3 1 max\r\nstock buy 2 3 max\r\nstock buy 1 2 max\r\nschedule on-next-calendar-month scripts/monthly.scr\r\n' > scripts/monthly.scr

# Year 1: three IPOs and a dividend, then stakes build monthly: 3 in 1, 2 in 3, 1 in 2.
printf 'stock info\r\nstock ipo 1 max\r\nstock ipo 2 max\r\nstock ipo 3 max\r\nstock dividend 2 0.20\r\nstock info\r\nschedule on-next-calendar-month scripts/monthly.scr\r\n' > scripts/phase.scr
run a runs/start.sav $TICKS_PER_YEAR 1
# Year 2: follow-on issue, founder capital injection, another dividend.
printf 'stock issue 1 max\r\nstock inject 2 1000\r\nstock dividend 1 0.10\r\nstock info\r\nschedule on-next-calendar-month scripts/monthly.scr\r\n' > scripts/phase.scr
run b runs/a.sav $TICKS_PER_YEAR 1
# Year 3: second follow-on issue; company 3 takes control of company 1.
printf 'stock issue 1 max\r\nstock info\r\nschedule on-next-calendar-month scripts/monthly.scr\r\n' > scripts/phase.scr
run c runs/b.sav $TICKS_PER_YEAR 1
# Year 4: the merger. The AIs spend their cash, so upstream's sandbox setting "infinite money"
# stands in for a rich acquirer; the merger itself is the real command.
printf 'setting difficulty.infinite_money true\r\nstock merge 3 1\r\nsetting difficulty.infinite_money false\r\nstock info\r\nschedule on-next-calendar-month scripts/monthly_d.scr\r\n' > scripts/phase.scr
printf 'stock buy 2 3 max\r\nstock buy 4 2 max\r\nschedule on-next-calendar-month scripts/monthly_d.scr\r\n' > scripts/monthly_d.scr
run d runs/c.sav 8000 1
grep -a "Stock: company .* merges company" runs/d.log || fail "no merger in run d"
grep -a "Company .* merges into company" runs/d.log > /dev/null || fail "the merger did not go through upstream's acquisition"

# Round trip: load and dump, save after one tick (no day boundary: 8000 ticks left date_fract at 8), load and dump again.
rm -f scripts/game_start.scr
run e runs/d.sav 1 2
run f runs/e.sav 1 2
grep -a "Stock loaded" runs/e.log | sed 's/^\[[^]]*\] //' > runs/dump_e.txt
grep -a "Stock loaded" runs/f.log | sed 's/^\[[^]]*\] //' > runs/dump_f.txt
grep -a "retired founder" runs/dump_e.txt || fail "no retired founder in the savegame"
grep -a "listed true" runs/dump_e.txt > /dev/null || fail "no listed company in the savegame"
cmp -s runs/dump_e.txt runs/dump_f.txt || { diff runs/dump_e.txt runs/dump_f.txt; fail "save -> load -> save changed the market"; }

echo "STOCK SCENARIO OK"
