#!/bin/sh
# Headless crash test of the corporate layer's windows (docs/magnate/DEV_NOTES.md, "GUI recipes"):
# keeps every window and order dialog open while the game runs a few thousand ticks with
# assertions on. The null video driver still lays out and paints windows (its blitter draws
# nothing), so layout, invalidation and drawing code all run. Four runs:
#   human     build/gui_scenario/gui.sav as its human company: every window, every order dialog
#             (one at a time; each month the next), prices ticking under them;
#   spectator the same save, its windows switched to a spectator (no orders);
#   other     the same save, its windows switched to another company (other orders);
#   closed    a new game with the stock exchange switched off: every window and the refusals.
# Prints GUI CRASH TEST OK. About a minute. An assertion opens a message box and the run waits:
# a run that times out most likely hit one.
#
# Usage (Git Bash, from the repository root):  sh dev/gui_crash_test.sh
#   Needs build/gui_scenario/gui.sav (sh dev/gui_scenario.sh).
set -e

REPO=$(cd "$(dirname "$0")/.." && pwd)
EXE="$REPO/build/openttd.exe"
WORK="$REPO/build/gui_crash_test"
SAVE="$REPO/build/gui_scenario/gui.sav"
TICKS_PER_MONTH=2250

fail() { echo "GUI CRASH TEST FAILED: $*"; exit 1; }
[ -x "$EXE" ] || fail "$EXE not found; run dev/build.cmd first"
[ -f "$SAVE" ] || fail "no $SAVE; run sh dev/gui_scenario.sh first"

rm -rf "$WORK"
mkdir -p "$WORK/scripts"
cd "$WORK"

# run <name> <-g for a new game, or a save> <ticks> <config>
run() {
	printf '%b' "$4" > openttd.cfg
	if [ "$2" = "-g" ]; then LOAD=""; else LOAD="$2"; fi
	timeout 300 "$EXE" -vnull:ticks="$3" -snull -mnull -g $LOAD -G 4242 -x -c "$WORK/openttd.cfg" 2> "$1.log" || fail "run $1 exited with an error or timed out (an assertion?), see $WORK/$1.log"
	[ -f "$1_console.log" ] && grep -a "Unknown command\|Developer access\|does not exist" "$1_console.log" && fail "a console command of run $1 failed"
	! grep -a "inconsistent market" "$1.log" || fail "run $1 broke an invariant of the market"
	echo "run $1 done"
}

OPEN_ALL='corporate open exchange\r\ncorporate open economy\r\ncorporate open league\r\ncorporate open shares 1\r\ncorporate open shares 2\r\ncorporate open shares 3\r\n'
CFG='[gui]\r\nautosave_on_exit = false\r\n'

# Human: every window, and each month the next order dialog (they replace each other).
printf "script human_console.log\r\n${OPEN_ALL}corporate open order 1 dividend\r\nschedule on-next-calendar-month scripts/h1.scr\r\n" > scripts/game_start.scr
printf 'corporate open order 1 ipo\r\ncorporate open order 1 issue\r\ncorporate open order 1 buyback\r\ncorporate open order 1 inject\r\nschedule on-next-calendar-month scripts/h2.scr\r\n' > scripts/h1.scr
printf 'corporate open order 3 buy\r\ncorporate open order 2 sell\r\nschedule on-next-calendar-month scripts/h3.scr\r\n' > scripts/h2.scr
printf 'corporate open order 2 merge\r\n' > scripts/h3.scr
run human "$SAVE" $((4 * TICKS_PER_MONTH)) "$CFG"

# Spectator: windows opened for the human company must follow the local company when it changes,
# and windows opened as a spectator have no orders. ("corporate view" works outside the game
# loop only, so it is in game_start.scr; the scheduled script opens the windows again later.)
rm -f scripts/h*.scr
printf "script spectator_console.log\r\n${OPEN_ALL}corporate open order 1 dividend\r\ncorporate view spectator\r\nschedule on-next-calendar-month scripts/s1.scr\r\n" > scripts/game_start.scr
printf "${OPEN_ALL}corporate open order 2 buy\r\n" > scripts/s1.scr
run spectator "$SAVE" $((3 * TICKS_PER_MONTH)) "$CFG"

# Another company: the windows follow when the player takes over another company.
printf "script other_console.log\r\n${OPEN_ALL}corporate view 2\r\ncorporate open order 2 buyback\r\nschedule on-next-calendar-month scripts/s1.scr\r\n" > scripts/game_start.scr
printf "${OPEN_ALL}corporate open order 1 buy\r\n" > scripts/s1.scr
run other "$SAVE" $((3 * TICKS_PER_MONTH)) "$CFG"

# Stock exchange closed: a new game with two AI companies (a headless new game has no human
# company), every window and dialog refuses.
rm -f scripts/s*.scr
printf "script closed_console.log\r\nschedule on-next-calendar-month scripts/c1.scr\r\n" > scripts/game_start.scr
printf "corporate open exchange\r\ncorporate open economy\r\ncorporate open league\r\ncorporate open shares 1\r\ncorporate open order 1 ipo\r\nschedule on-next-calendar-month scripts/c2.scr\r\n" > scripts/c1.scr
printf 'corporate open order 1 dividend\r\n' > scripts/c2.scr
run closed -g $((3 * TICKS_PER_MONTH)) '[gui]\r\nautosave_on_exit = false\r\n[difficulty]\r\nmax_no_competitors = 2\r\ncompetitors_interval = 0\r\n[game_creation]\r\nmap_x = 8\r\nmap_y = 8\r\n[corporate]\r\nstock_exchange = false\r\n'

echo "GUI CRASH TEST OK"
