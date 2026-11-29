#!/bin/sh
# Savegame for looking at the corporate layer's windows as a human player (docs/magnate/DEV_NOTES.md,
# "GUI recipes"). Starts from the stock scenario's f.sav, in which a merger freed company slot 1 and
# the loaded game gave the local player a new, human company there. Headless, about 30 seconds:
#   month 1     an AI gives the human company money, so its book value is positive, and the human
#               company gets the longest name a company may have (AIs rename themselves on load);
#   month 24 on the human company lists as soon as it has two years of accounts (it has made no
#               profits, so it may pay no dividend; company 2, which has, sets one);
#               company 2 issues new shares (its float was bought up), the human company
#               buys some of them every month, and company 2 buys its shares every month.
# The result, build/gui_scenario/gui.sav, has: a listed human company with a rival on its register
# and a stake in that rival, listed and unlisted AI companies, price history, and a retired founder.
# Prints GUI SCENARIO OK.
#
# Usage (Git Bash, from the repository root):  sh dev/gui_scenario.sh
#   Needs build/stock_scenario/runs/f.sav: run sh dev/stock_scenario.sh first.
set -e

REPO=$(cd "$(dirname "$0")/.." && pwd)
EXE="$REPO/build/openttd.exe"
WORK="$REPO/build/gui_scenario"
START="$REPO/build/stock_scenario/runs/f.sav"
TICKS_PER_MONTH=2250
MONTHS=33
LIST_MONTH=24

fail() { echo "GUI SCENARIO FAILED: $*"; exit 1; }
[ -x "$EXE" ] || fail "$EXE not found; run dev/build.cmd first"
[ -f "$START" ] || fail "no $START; run sh dev/stock_scenario.sh first"

rm -rf "$WORK"
mkdir -p "$WORK/scripts"
cp "$START" "$WORK/start.sav"
printf '[gui]\r\nautosave_on_exit = true\r\n[corporate]\r\nfinance_director = false\r\n' > "$WORK/openttd.cfg"
printf 'debug_level corporate=1\r\n' > "$WORK/scripts/autoexec.scr"

# A loaded game is paused while game_start.scr runs, so every action waits for the next month;
# a chain of monthly scripts counts the months (one scheduled script at a time).
printf 'script gui_scenario_console.log\r\nschedule on-next-calendar-month scripts/month1.scr\r\n' > "$WORK/scripts/game_start.scr"
printf 'corporate give 3 1 60000\r\ncorporate rename 1 "Fudingbridge & Wombleton Motors"\r\nschedule on-next-calendar-month scripts/month2.scr\r\n' > "$WORK/scripts/month1.scr"
for month in $(seq 2 $((LIST_MONTH - 1))); do
	printf 'schedule on-next-calendar-month scripts/month%d.scr\r\n' $((month + 1)) > "$WORK/scripts/month$month.scr"
done
printf 'stock ipo 1 max\r\nstock dividend 2 0.20\r\nstock issue 2 max\r\nstock buy 1 2 max\r\nstock buy 2 1 max\r\nschedule on-next-calendar-month scripts/month%d.scr\r\n' $LIST_MONTH > "$WORK/scripts/month$LIST_MONTH.scr"

cd "$WORK"
"$EXE" -vnull:ticks=$((MONTHS * TICKS_PER_MONTH)) -snull -mnull -g start.sav -x -c "$WORK/openttd.cfg" 2> gui_scenario.log || fail "the game exited with an error"
[ -f save/autosave/exit.sav ] || fail "no save was written"
cp save/autosave/exit.sav gui.sav
grep -a "Stock: company 0 IPO" gui_scenario.log > /dev/null || fail "the human company did not list (see $WORK/gui_scenario.log)"
grep -a "Stock: company 1 buys .* of company 0" gui_scenario.log > /dev/null || fail "no rival bought shares of the human company"
grep -a "Stock: company 0 buys .* of company 1" gui_scenario.log > /dev/null || fail "the human company bought no shares of a rival"
! grep -a "inconsistent market" gui_scenario.log || fail "an invariant of the market broke"
! grep -a "Command failed" gui_scenario_console.log || fail "a console command failed (see $WORK/gui_scenario_console.log)"
echo "GUI SCENARIO OK: $WORK/gui.sav"
