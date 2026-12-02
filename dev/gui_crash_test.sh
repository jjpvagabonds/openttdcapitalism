#!/bin/sh
# Headless crash test of the corporate layer's windows (docs/magnate/DEV_NOTES.md, "GUI recipes"):
# keeps every window and order dialog open while the game runs a few thousand ticks with
# assertions on. The null video driver still lays out and paints windows (its blitter draws
# nothing), so layout, invalidation and drawing code all run. The runs:
#   human     build/gui_scenario/gui.sav as its human company: every window, every order dialog
#             (one at a time; each month the next), prices ticking under them;
#   spectator the same save, its windows switched to a spectator (no orders);
#   other     the same save, its windows switched to another company (other orders);
#   closed    a new game with the stock exchange switched off: every window and the refusals;
#   banking_<state>  each save of dev/banking_scenario.sh (healthy, arrears, court, probation) as its
#             human company: every tab of the banking window, the balance sheet and every order dialog,
#             through three months (the court save runs through the default, the proceedings and the
#             settlement under its open windows);
#   banking_viewers  the healthy save: the banking windows of the human company and of a rival, seen by
#             a spectator and then by the rival;
#   banking_gone     the insolvency scenario's save before company 3 is wound up (if it exists): its
#             banking window and balance sheet stay open until the company is deleted and must close;
#   banking_off      a new game with banking switched off: the banking window and the balance sheet.
# Prints GUI CRASH TEST OK. A few minutes. An assertion opens a message box and the run waits: a run
# that times out most likely hit one.
#
# Usage (Git Bash, from the repository root):  sh dev/gui_crash_test.sh
#   Needs build/gui_scenario/gui.sav (sh dev/gui_scenario.sh) and build/banking_scenario/*.sav
#   (sh dev/banking_scenario.sh); uses build/insolvency_scenario/runs/s32.sav when it exists.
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

# Banking: every tab and order dialog of the human company (company 1) in each state, months passing
# under them. Dialogs replace each other: each is built, quoted and closed by the next.
BANKING="$REPO/build/banking_scenario"
rm -f scripts/c*.scr
for state in healthy arrears court probation; do
	[ -f "$BANKING/$state.sav" ] || fail "no $BANKING/$state.sav; run sh dev/banking_scenario.sh first"
	printf "script banking_${state}_console.log\r\ncorporate open balance 1\r\ncorporate open banking 1 rating\r\ncorporate open bank 1 crown draw\r\ncorporate open bank 1 union repay\r\nschedule on-next-calendar-month scripts/b1.scr\r\n" > scripts/game_start.scr
	printf 'corporate open banking 1 banks\r\ncorporate open bank 1 crown repay\r\ncorporate open bank 1 union draw\r\ncorporate open bank 1 meridian repay\r\ncorporate open bank 1 meridian draw\r\nschedule on-next-calendar-month scripts/b2.scr\r\n' > scripts/b1.scr
	printf 'corporate open banking 1 bonds\r\ncorporate open bond 1 redeem 1\r\ncorporate open bond 1 issue 10\r\ncorporate open banking 1 maturities\r\nschedule on-next-calendar-month scripts/b3.scr\r\n' > scripts/b2.scr
	printf 'corporate open banking 1 distress\r\ncorporate open restructured 1\r\ncorporate open file 1\r\n' > scripts/b3.scr
	run "banking_$state" "$BANKING/$state.sav" $((3 * TICKS_PER_MONTH + TICKS_PER_MONTH / 2)) "$CFG"
done

# Banking seen by others: a spectator, then a rival (company 12 holds a stake in company 1).
printf "script banking_viewers_console.log\r\ncorporate open banking 1 banks\r\ncorporate open banking 12 rating\r\ncorporate open balance 1\r\ncorporate view spectator\r\nschedule on-next-calendar-month scripts/b1.scr\r\n" > scripts/game_start.scr
printf 'corporate open banking 1 distress\r\ncorporate open banking 12 bonds\r\ncorporate open bank 1 union draw\r\n' > scripts/b1.scr
rm -f scripts/b2.scr scripts/b3.scr
run banking_viewers "$BANKING/healthy.sav" $((2 * TICKS_PER_MONTH)) "$CFG"
printf "script banking_rival_console.log\r\ncorporate open banking 1 banks\r\ncorporate open balance 1\r\ncorporate view 12\r\ncorporate open banking 12 banks\r\ncorporate open bank 12 crown draw\r\nschedule on-next-calendar-month scripts/b1.scr\r\n" > scripts/game_start.scr
printf 'corporate open banking 1 maturities\r\ncorporate open bond 12 issue 5\r\n' > scripts/b1.scr
run banking_rival "$BANKING/healthy.sav" $((2 * TICKS_PER_MONTH)) "$CFG"

# A company that ceases to exist under its open windows: company 3 of the insolvency scenario is wound up.
GONE="$REPO/build/insolvency_scenario/runs/s32.sav"
if [ -f "$GONE" ]; then
	printf "script banking_gone_console.log\r\ncorporate open banking 3 distress\r\ncorporate open balance 3\r\n" > scripts/game_start.scr
	rm -f scripts/b1.scr
	printf 'debug_level corporate=1\r\n' > scripts/autoexec.scr
	run banking_gone "$GONE" $((3 * TICKS_PER_MONTH)) "$CFG"
	rm -f scripts/autoexec.scr
	grep -a "Insolvency: company 2 wound up" banking_gone.log > /dev/null || fail "company 3 was not wound up in run banking_gone; the save no longer shows a removal"
else
	echo "run banking_gone skipped: no $GONE (sh dev/insolvency_scenario.sh makes it)"
fi

# Banking switched off: the windows say so, the orders do not open.
printf "script banking_off_console.log\r\nschedule on-next-calendar-month scripts/o1.scr\r\n" > scripts/game_start.scr
printf 'corporate open banking 1\r\ncorporate open balance 1\r\ncorporate open bank 1 crown draw\r\ncorporate open file 1\r\nschedule on-next-calendar-month scripts/o2.scr\r\n' > scripts/o1.scr
printf 'corporate open banking 2 banks\r\n' > scripts/o2.scr
run banking_off -g $((3 * TICKS_PER_MONTH)) '[gui]\r\nautosave_on_exit = false\r\n[difficulty]\r\nmax_no_competitors = 2\r\ncompetitors_interval = 0\r\n[game_creation]\r\nmap_x = 8\r\nmap_y = 8\r\n[corporate]\r\nbanking = false\r\n'

echo "GUI CRASH TEST OK"
