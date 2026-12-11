#!/bin/sh
# Headless banking scenario (docs/magnate/DEV_NOTES.md, "Banking and credit"): plays a new game with
# three AI companies for three years, then drives the banks' real command from console scripts:
# company 2 (the healthiest with seed 4242) borrows all the Union Commercial Bank and Meridian
# Capital lend, repays its Crown loan, and spends all its cash at the start of every month ("corporate
# drain": since the M2 review a company may give away only cash beyond all its debts), so the month's interest
# finds nothing to collect: a missed payment, arrears, the rating falling to C, Meridian calling its
# loan (its covenant wants CCC), the call unpaid, default (D) after the grace period. At the default
# the insolvency ladder takes over (docs/magnate/DEV_NOTES.md, "Insolvency"): the court settles the
# banks' claims a month later, the arrears end and the company is on probation, where the banks lend
# it nothing. Company 3 borrows from the Crown Savings Bank (upstream's loan) through the same command
# and repays part. Then a rich founder repays company 2's restructured loan early. Finally a
# save -> load -> save round trip must give an identical dump of the banks (and the rest of the
# corporate layer). Prints BANK SCENARIO OK. Company ids of the console start at 1, those of the log at 0.
#
# Usage (Git Bash, from the repository root):  sh dev/bank_scenario.sh [work dir]
#   work dir  default build/bank_scenario; it needs WrightAI (an AI without library dependencies)
#             in <work dir>/ai:  python dev/fetch_ais.py --dest <work dir>/ai WrightAI
#
# Everything happens in the work dir: openttd.cfg, scripts/, runs/<run>.log|.sav|.console.log.
# About a minute.
set -e

REPO=$(cd "$(dirname "$0")/.." && pwd)
EXE="$REPO/build/openttd.exe"
WORK=${1:-"$REPO/build/bank_scenario"}
TICKS_PER_YEAR=27010

fail() { echo "BANK SCENARIO FAILED: $*"; exit 1; }
[ -x "$EXE" ] || fail "$EXE not found; run dev/build.cmd first"
ls "$WORK"/ai/WrightAI*.tar > /dev/null 2>&1 || fail "no WrightAI in $WORK/ai (python dev/fetch_ais.py --dest $WORK/ai WrightAI)"

cd "$WORK"
rm -rf runs scripts save
mkdir -p runs scripts
printf '[gui]\r\nautosave_on_exit = true\r\n[difficulty]\r\nmax_no_competitors = 3\r\ncompetitors_interval = 0\r\n[game_creation]\r\nmap_x = 8\r\nmap_y = 8\r\n[corporate]\r\nfinance_director = false\r\n[ai_players]\r\nWrightAI = \r\nWrightAI = \r\nWrightAI = \r\n' > openttd.cfg

# run <name> <save to load, or -g for a new game> <ticks> <debug level>
run() {
	rm -rf save/autosave bank_console.log
	printf 'debug_level corporate=%s\r\n' "$4" > scripts/autoexec.scr
	if [ "$2" = "-g" ]; then LOAD=""; else LOAD="$2"; fi
	"$EXE" -vnull:ticks="$3" -snull -mnull -g $LOAD -G 4242 -x -c "$WORK/openttd.cfg" 2> "runs/$1.log" || fail "run $1 exited with an error"
	[ -f save/autosave/exit.sav ] || fail "run $1 wrote no save"
	cp save/autosave/exit.sav "runs/$1.sav"
	if [ -f bank_console.log ]; then cp bank_console.log "runs/$1.console.log"; fi
	! grep -a "inconsistent debt market\|inconsistent credit market\|inconsistent market\|upstream's loan command failed" "runs/$1.log" || fail "run $1 broke an invariant"
}

# expect <run> <pattern> <what>: the run's log must contain the pattern.
expect() {
	grep -a -q "$2" "runs/$1.log" || fail "run $1: $3 (no '$2' in runs/$1.log)"
}

# Three years of accounts and vehicles for the AIs.
rm -f scripts/game_start.scr
run start -g $((3 * TICKS_PER_YEAR)) 1
grep -a -q "Credit: company 0 first rated" runs/start.log || fail "the new companies were not rated"

# A loaded game is still paused while scripts/game_start.scr runs: the bank orders go at the start of
# the next month, before the banks' monthly work of the same day. Fourteen months: the default, the
# settlement and the probation's first months.
printf 'script bank_console.log\r\nschedule on-next-calendar-month scripts/borrow.scr\r\n' > scripts/game_start.scr
printf 'bank info\r\nbank draw 2 union max\r\nbank draw 2 meridian max\r\nbank repay 2 crown all\r\nbank draw 3 crown 50000\r\nbank repay 3 crown 20000\r\ncorporate drain 2\r\nbank info 2\r\nschedule on-next-calendar-month scripts/drain2.scr\r\n' > scripts/borrow.scr
# Drained until its default (five months); on probation it lives on its business again and pays the
# restructured loan's interest (the holiday spares the principal only).
for n in 2 3 4 5; do
	if [ $n -lt 5 ]; then NEXT="schedule on-next-calendar-month scripts/drain$((n + 1)).scr\r\n"; else NEXT=""; fi
	printf "corporate drain 2\r\nbank info 2\r\n$NEXT" > "scripts/drain$n.scr"
done
run a runs/start.sav $((14 * TICKS_PER_YEAR / 12)) 1
expect a "Bank: company 1 Union Commercial Bank: draws" "company 2 did not borrow from the Union Commercial Bank"
expect a "Bank: company 1 Meridian Capital: draws" "company 2 did not borrow from Meridian Capital"
expect a "Bank: company 2 Crown Savings Bank: draws" "company 3 did not borrow from the Crown Savings Bank"
expect a "Bank: company 2 Crown Savings Bank: repays" "company 3 did not repay the Crown Savings Bank"
expect a "Bank: company 1 .*: payment missed" "company 2 missed no payment"
expect a "Bank: company 1: arrears" "company 2 did not go into arrears"
expect a "Credit: company 1 rated C " "company 2's rating did not fall to C"
expect a "Bank: company 1 Meridian Capital: loan called" "Meridian Capital did not call its loan"
expect a "Bank: company 1: default" "company 2 did not default"
expect a "Credit: company 1 rated D " "company 2 was not rated D"
expect a "Insolvency: company 1 restructuring proceedings opened" "the court did not open proceedings at company 2's default"
expect a "Debt: company 1 claim settled by the court: .*Union Commercial Bank" "the court did not settle the Union Commercial Bank's claim"
expect a "Debt: company 1 claim settled by the court: .*Meridian Capital" "the court did not settle Meridian Capital's claim"
expect a "Bank: company 1: arrears cured" "company 2's arrears did not end"
expect a "Insolvency: company 1 restructuring settled" "company 2 was not restructured"
[ "$(grep -a -c "Bank: company 1 [A-Za-z ]*: draws" runs/a.log)" -eq 2 ] || fail "run a: company 2 borrowed after its default"

# The rescue: the AI scripts spend what they were given, so upstream's sandbox setting "infinite
# money" stands in for a rich founder; company 2 repays its restructured loan early through the real
# command, and the banks still lend it nothing on probation.
printf 'script bank_console.log\r\nschedule on-next-calendar-month scripts/cure.scr\r\n' > scripts/game_start.scr
printf 'setting difficulty.infinite_money true\r\ninsolvency repay 2 first all\r\nbank draw 2 union 10000\r\nbank info 2\r\ninsolvency info 2\r\n' > scripts/cure.scr
run b runs/a.sav 4000 1
expect b "Debt: company 1 repays early restructured loan" "company 2 did not repay its restructured loan"
! grep -a -q "Bank: company 1 Union Commercial Bank: draws" runs/b.log || fail "run b: the Union Commercial Bank lent to a company on probation"

# Round trip: load and dump, save after one tick (no day boundary), load and dump again.
rm -f scripts/game_start.scr
run f runs/b.sav 1 2
run g runs/f.sav 1 2
grep -a "Debt loaded\|Bank loaded\|Stock loaded\|Director loaded\|Climate after load\|Ledger: company" runs/f.log | sed 's/^\[[^]]*\] //' > runs/dump_f.txt
grep -a "Debt loaded\|Bank loaded\|Stock loaded\|Director loaded\|Climate after load\|Ledger: company" runs/g.log | sed 's/^\[[^]]*\] //' > runs/dump_g.txt
[ "$(grep -a -c "Bank loaded" runs/dump_f.txt)" -ge 3 ] || fail "not every company has credit data in the savegame"
grep -a "Bank loaded: company 1 " runs/dump_f.txt | grep -a -q -v "rating 0 " || fail "company 2's rating did not stay below AAA after its default"
cmp -s runs/dump_f.txt runs/dump_g.txt || { diff runs/dump_f.txt runs/dump_g.txt; fail "save -> load -> save changed the banks or the rest of the corporate layer"; }

echo "BANK SCENARIO OK"
