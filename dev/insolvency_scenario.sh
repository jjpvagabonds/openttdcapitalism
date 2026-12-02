#!/bin/sh
# Headless scenario of the insolvency ladder (docs/magnate/DEV_NOTES.md, "Insolvency"): plays a new
# game with five AI companies for three years, then drives real companies down the whole ladder with
# the real commands from console scripts:
#   - company 2 borrows all Union and Meridian lend and spends its cash: missed interest, arrears; it
#     files for restructuring itself and the court settles every claim at once, as previewed (a term
#     loan, new shares);
#     it earns again and its three years of probation end: restructuring and recovery;
#   - company 4 does the same but never files: three months of arrears, the default, and the court
#     restructures it; it spends its cash on probation, its running costs overdraw the Crown's working
#     line (arrears to the Crown), it defaults again and is liquidated; company 1,
#     asked by the liquidator (upstream's sale of a bankrupt company), buys it as a going concern;
#   - company 3 also holds shares of company 5 (listed for it): before its default it sells some of them
#     to pay what falls due (a default must be genuine, M2-C1), then defaults all the same and is
#     restructured; on probation it pledges the rest of its holding to Meridian Capital (pledged shares are
#     its creditors' security, not sold before a default) and spends everything every month, so the
#     interest on the Crown's working line goes unpaid; once these arrears are material (about two years:
#     trivial arrears never make a default) it relapses into liquidation, nobody buys it whole, its
#     shareholding is auctioned
#     (companies 1 and 6 bid, 6 more and wins), its estate pays its creditors in order of seniority and it
#     is removed through upstream's deletion. (Before M2-C1 it was liquidated over a few hundred pounds
#     while it held shares worth far more.)
# The game runs in segments of four weeks, so no month falls between two saves (the stages of a liquidation
# last one or two months); after every segment a save -> load -> save round trip must give an
# identical dump of the corporate layer, so every stage of the ladder (proceedings, probation, a
# liquidation's sale and auctions) is checked. Prints INSOLVENCY SCENARIO OK. Company ids
# of the console start at 1, those of the log at 0. The money cheat stands in for rich founders and for
# companies that spend everything ("corporate drain"), so the scenario does not depend on the AIs' fortunes.
#
# Usage (Git Bash, from the repository root):  sh dev/insolvency_scenario.sh [work dir]
#   work dir  default build/insolvency_scenario; it needs WrightAI (an AI without library dependencies)
#             in <work dir>/ai:  python dev/fetch_ais.py --dest <work dir>/ai WrightAI
#
# Everything happens in the work dir: openttd.cfg, scripts/, runs/<run>.log|.sav|.console.log.
# About two minutes.
set -e

REPO=$(cd "$(dirname "$0")/.." && pwd)
EXE="$REPO/build/openttd.exe"
WORK=${1:-"$REPO/build/insolvency_scenario"}
TICKS_PER_YEAR=27010
TICKS_PER_DAY=74
SEGMENT_TICKS=$((28 * TICKS_PER_DAY))
SEGMENTS=45

fail() { echo "INSOLVENCY SCENARIO FAILED: $*"; exit 1; }
[ -x "$EXE" ] || fail "$EXE not found; run dev/build.cmd first"
ls "$WORK"/ai/WrightAI*.tar > /dev/null 2>&1 || fail "no WrightAI in $WORK/ai (python dev/fetch_ais.py --dest $WORK/ai WrightAI)"

cd "$WORK"
rm -rf runs scripts save
mkdir -p runs scripts
printf '[gui]\r\nautosave_on_exit = true\r\n[difficulty]\r\nmax_no_competitors = 5\r\ncompetitors_interval = 0\r\n[game_creation]\r\nmap_x = 8\r\nmap_y = 8\r\n[corporate]\r\nfinance_director = false\r\n[ai_players]\r\nWrightAI = \r\nWrightAI = \r\nWrightAI = \r\nWrightAI = \r\nWrightAI = \r\n' > openttd.cfg

# run <name> <save to load, or -g for a new game> <ticks> <debug level>
run() {
	rm -rf save/autosave insolvency_console.log
	printf 'debug_level corporate=%s\r\n' "$4" > scripts/autoexec.scr
	if [ "$2" = "-g" ]; then LOAD=""; else LOAD="$2"; fi
	"$EXE" -vnull:ticks="$3" -snull -mnull -g $LOAD -G 4242 -x -c "$WORK/openttd.cfg" 2> "runs/$1.log" || fail "run $1 exited with an error"
	[ -f save/autosave/exit.sav ] || fail "run $1 wrote no save"
	cp save/autosave/exit.sav "runs/$1.sav"
	if [ -f insolvency_console.log ]; then cp insolvency_console.log "runs/$1.console.log"; fi
	! grep -a "inconsistent court\|inconsistent debt market\|inconsistent credit market\|inconsistent market\|upstream's loan command failed\|filing for restructuring failed" "runs/$1.log" || fail "run $1 broke an invariant"
}

# roundtrip <run>: load the run's save and dump, save after one tick (no day boundary), load and dump again.
PATTERN="Insolvency loaded\|Debt loaded\|Bank loaded\|Stock loaded\|Director loaded\|Climate after load\|Ledger: company"
roundtrip() {
	rm -f scripts/game_start.scr
	run "$1_f" "runs/$1.sav" 1 2
	run "$1_g" "runs/$1_f.sav" 1 2
	grep -a "$PATTERN" "runs/$1_f.log" | sed 's/^\[[^]]*\] //' > "runs/dump_$1_f.txt"
	grep -a "$PATTERN" "runs/$1_g.log" | sed 's/^\[[^]]*\] //' > "runs/dump_$1_g.txt"
	grep -a -q "Insolvency loaded: company" "runs/dump_$1_f.txt" || fail "the savegame of $1 holds no court record"
	cmp -s "runs/dump_$1_f.txt" "runs/dump_$1_g.txt" || { diff "runs/dump_$1_f.txt" "runs/dump_$1_g.txt"; fail "save -> load -> save changed the corporate layer at $1"; }
}

# Three years of accounts and vehicles for the AIs.
rm -f scripts/game_start.scr
run start -g $((3 * TICKS_PER_YEAR)) 1

# Segment 0: the companies borrow and spend. A loaded game is still paused while game_start.scr runs:
# the orders go at the start of the next months, before the monthly work of the same day.
printf 'script insolvency_console.log\r\nschedule on-next-calendar-month scripts/m1.scr\r\n' > scripts/game_start.scr
printf 'corporate money 1 8000000\r\ncorporate money 2 3000000\r\ncorporate money 3 3000000\r\ncorporate money 4 3000000\r\ncorporate money 5 2000000\r\ncorporate money 6 5000000\r\nbank repay 2 crown all\r\nbank repay 3 crown all\r\nbank repay 4 crown all\r\nstock ipo 5 max\r\nschedule on-next-calendar-month scripts/m2.scr\r\n' > scripts/m1.scr
printf 'stock buy 3 5 max\r\nbank draw 2 union max\r\nbank draw 2 meridian max\r\nbank draw 3 union max\r\nbank draw 3 meridian max\r\nbank draw 4 union max\r\nbank draw 4 meridian max\r\ncorporate drain 2\r\ncorporate drain 4\r\nschedule on-next-calendar-month scripts/m3.scr\r\n' > scripts/m2.scr
printf 'stock buy 3 5 max\r\ncorporate drain 2\r\ncorporate drain 3\r\ncorporate drain 4\r\ninsolvency preview 2\r\ninsolvency file 2\r\ninsolvency info\r\nschedule on-next-calendar-month scripts/m4.scr\r\n' > scripts/m3.scr
printf 'corporate drain 3\r\ncorporate drain 4\r\ninsolvency info\r\nschedule on-next-calendar-month scripts/m5.scr\r\n' > scripts/m4.scr
printf 'corporate money 2 1000000\r\ncorporate drain 3\r\ncorporate drain 4\r\ninsolvency info\r\nschedule on-next-calendar-month scripts/month.scr\r\n' > scripts/m5.scr
# Every later month: companies 3 and 4 spend everything; company 1 tries to buy company 4 once it is
# offered; companies 1 and 6 bid for what company 3 auctions.
printf 'corporate drain 3\r\ncorporate drain 4\r\ninsolvency sales 1\r\ninsolvency buy 1 4\r\ndebt bid 1 first reserve\r\ndebt bid 6 first reserve+5000\r\ninsolvency info\r\nschedule on-next-calendar-month scripts/month.scr\r\n' > scripts/month.scr
# From the seventh segment (company 3 is on probation by then): company 3 pledges what is left of its
# holding to Meridian Capital (the first time; later months are refused).
printf 'corporate drain 3\r\ndebt pledge 3 meridian 5 max\r\ncorporate drain 4\r\ninsolvency sales 1\r\ninsolvency buy 1 4\r\ndebt bid 1 first reserve\r\ndebt bid 6 first reserve+5000\r\ninsolvency info\r\nschedule on-next-calendar-month scripts/month_late.scr\r\n' > scripts/month_late.scr
run s0 runs/start.sav $((4 * 31 * TICKS_PER_DAY + 10 * TICKS_PER_DAY)) 1
roundtrip s0

PREVIOUS=s0
i=1
while [ $i -le $SEGMENTS ]; do
	if [ $i -lt 7 ]; then MONTH_SCRIPT=month; else MONTH_SCRIPT=month_late; fi
	printf 'script insolvency_console.log\r\nschedule on-next-calendar-month scripts/%s.scr\r\n' "$MONTH_SCRIPT" > scripts/game_start.scr
	run "s$i" "runs/$PREVIOUS.sav" $SEGMENT_TICKS 1
	roundtrip "s$i"
	PREVIOUS="s$i"
	i=$((i + 1))
done

for i in $(seq 0 $SEGMENTS); do cat "runs/s$i.log"; done > runs/all.log
cat runs/dump_s*_f.txt > runs/all_dumps.txt

expect() {
	grep -a -q "$1" runs/all.log || fail "$2 (no '$1' in runs/all.log)"
}
expect_dump() {
	grep -a -q "$1" runs/all_dumps.txt || fail "$2 (no '$1' in the round trips' dumps)"
}

# Company 2: restructuring and recovery.
expect "Insolvency: company 1 files for restructuring" "company 2 did not file"
expect "Insolvency: company 1 restructuring settled" "company 2 was not restructured"
expect "Debt: company 1 restructured loan made\|Debt: company 1 claim settled" "company 2's claims were not settled"
expect "Insolvency: company 1 probation ended" "company 2's probation did not end"
! grep -a -q "Insolvency: company 1 liquidation opened" runs/all.log || fail "company 2 was liquidated although it recovered"
# Company 4: forced restructuring, relapse, liquidation, sold as a going concern to company 1.
expect "Insolvency: company 3 restructuring proceedings opened" "the court did not restructure company 4 at its default"
expect "Insolvency: company 3 restructuring settled" "company 4 was not restructured"
expect "Insolvency: company 3 liquidation opened" "company 4 did not relapse into liquidation"
expect "Insolvency: company 3 sold as a whole to company 0" "company 1 did not buy company 4 as a going concern"
expect "Company 3 merges into company 0" "upstream's acquisition did not absorb company 4"
# Company 3: forced restructuring, relapse, liquidation, contested auction, dissolution.
expect "Insolvency: company 2 restructuring proceedings opened" "the court did not restructure company 3 at its default"
expect "Insolvency: company 2 liquidation opened" "company 3 did not relapse into liquidation"
expect "Insolvency: company 2 assets at auction" "company 3's assets were not auctioned"
expect "Debt: company 2 bids in auction .*, company 0:" "company 1 did not bid for company 3's shares"
expect "Debt: company 2 bids in auction .*, company 5:" "company 6 did not bid for company 3's shares"
expect "Debt: company 2 auction won: .*, company 5:" "company 6 did not win the contested auction"
expect "Insolvency: company 2 wound up" "company 3's estate was not paid out"
expect "Company 2 removed" "company 3 was not removed"
# Every stage went through a round trip.
expect_dump "Insolvency loaded: company 3 stage 1" "no save during restructuring proceedings"
expect_dump "Insolvency loaded: company 1 stage 2" "no save during a probation"
expect_dump "Insolvency loaded: company [23] stage 3 phase 0" "no save during a liquidation's sale"
expect_dump "Insolvency loaded: company 2 stage 3 phase 1" "no save during a liquidation's auctions"
expect_dump "Debt loaded: restructured loan" "no save with a restructured loan"

echo "INSOLVENCY SCENARIO OK"
