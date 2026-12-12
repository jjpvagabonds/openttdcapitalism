#!/bin/sh
# Headless stock exchange scenario (docs/magnate/DEV_NOTES.md, "Stock exchange"): plays a new game
# with three AI companies for four years, then four more years in which the console command "stock"
# posts the exchange's real commands: three IPOs, dividends, monthly stake building, follow-on
# issues, a founder injection and a merger through upstream's acquisition. Finally a save -> load ->
# save round trip must give an identical dump of the market. Prints STOCK SCENARIO OK.
#
# In the last month of the first four years twelve more AIs fill every company slot, so a loaded
# game has no slot for a human company and the local player plays company 1. The merger takes that
# company over, which must leave the player a spectator (with assertions on, a current company
# left pointing at the absorbed company stops the game), and loading the game keeps the player a
# spectator. The finance directors are off: the console script acts for the companies instead.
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
printf '[gui]\r\nautosave_on_exit = true\r\n[difficulty]\r\nmax_no_competitors = 3\r\ncompetitors_interval = 0\r\n[game_creation]\r\nmap_x = 8\r\nmap_y = 8\r\n[corporate]\r\nfinance_director = false\r\n[ai_players]\r\nWrightAI = \r\nWrightAI = \r\nWrightAI = \r\n' > openttd.cfg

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

# Four years of accounts for the AIs, so they may list. A chain of monthly scripts waits until the
# last month and then starts twelve more AIs, one for every free slot.
FILL_MONTH=47
printf 'schedule on-next-calendar-month scripts/wait1.scr\r\n' > scripts/game_start.scr
for month in $(seq 1 $((FILL_MONTH - 1))); do
	printf 'schedule on-next-calendar-month scripts/wait%d.scr\r\n' $((month + 1)) > "scripts/wait$month.scr"
done
for slot in $(seq 1 12); do printf 'start_ai\r\n'; done > "scripts/wait$FILL_MONTH.scr"
run start -g $((4 * TICKS_PER_YEAR)) 1
[ "$(grep -a -c "Company [0-9]* founded" runs/start.log)" -eq 15 ] || fail "the new game did not fill all fifteen company slots"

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
# Year 3: second follow-on issue; company 3 takes control of company 1. How much cash an AI has by
# now depends on the whole game (the climate's random draws, the banks' variable interest), so
# upstream's money cheat makes company 3 rich enough for the raid and the merger; the purchases and
# the merger are the real commands, limited by the monthly volume.
printf 'corporate money 3 6000000\r\nstock issue 1 max\r\nstock info\r\nschedule on-next-calendar-month scripts/monthly.scr\r\n' > scripts/phase.scr
run c runs/b.sav $TICKS_PER_YEAR 1
# Year 4: the merger of company 1, the local player's company.
printf 'stock merge 3 1\r\nstock info\r\nschedule on-next-calendar-month scripts/monthly_d.scr\r\n' > scripts/phase.scr
printf 'stock buy 2 3 max\r\nstock buy 4 2 max\r\nschedule on-next-calendar-month scripts/monthly_d.scr\r\n' > scripts/monthly_d.scr
run d runs/c.sav 8000 1
grep -a "Stock: company .* merges company" runs/d.log || fail "no merger in run d"
grep -a "Company .* merges into company" runs/d.log > /dev/null || fail "the merger did not go through upstream's acquisition"
grep -a "the local player's company was taken over" runs/d.log || fail "the merger did not take over the local player's company"

# The player whose company was taken over watches as a spectator: loading the save keeps it so (no
# new company is founded for them), and so does loading a save made after that.
rm -f scripts/game_start.scr
run e0 runs/d.sav 1 1
grep -a "the player stays a spectator" runs/e0.log > /dev/null || fail "loading d did not keep the retired player a spectator"
! grep -a "Company [0-9]* founded" runs/e0.log || fail "loading d founded a company for the retired player"
run e1 runs/e0.sav 1 1
grep -a "the player stays a spectator" runs/e1.log > /dev/null || fail "a save made by the spectator did not keep the player a spectator"

# Round trip: load and dump, save after one tick (no day boundary: 8000 ticks left date_fract at 8),
# load and dump again. The GUI scenario wants a human company in the slot the merger freed: the
# retired player founds one there ('corporate found'); the comparison starts from the save that has it.
printf 'corporate found\r\n' > scripts/game_start.scr
run e runs/d.sav 1 2
grep -a "Company 0 founded" runs/e.log > /dev/null || fail "the retired player could not found a new company"
rm -f scripts/game_start.scr
run f runs/e.sav 1 2
run g runs/f.sav 1 2
grep -a "Stock loaded\|Director loaded" runs/f.log | sed 's/^\[[^]]*\] //' > runs/dump_f.txt
grep -a "Stock loaded\|Director loaded" runs/g.log | sed 's/^\[[^]]*\] //' > runs/dump_g.txt
grep -a "retired founder" runs/dump_f.txt || fail "no retired founder in the savegame"
grep -a "listed true" runs/dump_f.txt > /dev/null || fail "no listed company in the savegame"
[ "$(grep -a -c "Director loaded" runs/dump_f.txt)" -eq 15 ] || fail "not every company has a finance director in the savegame"
cmp -s runs/dump_f.txt runs/dump_g.txt || { diff runs/dump_f.txt runs/dump_g.txt; fail "save -> load -> save changed the market or the directors"; }

echo "STOCK SCENARIO OK"
