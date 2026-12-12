#!/bin/sh
# Headless scenario of tender offers (docs/magnate/DEV_NOTES.md, "Tender offers"): plays a new game with
# five AI companies for three years, lists three of them and dilutes their founders below half with two
# follow-on issues, lets raiders build stakes of about 30 %, then drives three tender offers with the real
# commands from console scripts:
#   A  company 1 bids for company 2 at the highest price allowed (where the whole float is expected to
#      tender) for every share it does not own, on condition of
#      control, financed by Meridian Capital against the shares the offer buys (a leveraged buy-out); it
#      succeeds, and company 1 merges company 2: the pledged shares cease to exist, the pledge ends and the
#      bank is repaid what the merged company's limit does not cover;
#   B  company 4 bids for company 3 at the minimum premium on condition of control; the public does not
#      tender enough: the offer fails, costs company 4, and a second launch is refused (it waits a year);
#   C  company 4 also bids for company 5 on condition of control (it may not withdraw while it is the best
#      offer); company 6 (the player's company) answers as a white knight with a higher unconditional
#      offer; the raider raises, the knight raises again (which extends the close); the finance directors
#      are switched on the day before A and B close and company 3's director tenders its holding of company
#      5 to both offers; the knight wins, the raider is outbid. Company 1 merges company 2 the month A
#      closes: its director, a cash-rich one, would otherwise repay the bank and release the pledge first
#      (as it should), and the merger would have no pledged shares to settle.
# Save -> load -> save must give an identical dump of the corporate layer with offers open and after the
# merger. Prints TENDER SCENARIO OK. Company ids of the console start at 1, those of the log at 0. The
# money cheat stands in for rich founders, so the scenario does not depend on the AIs' fortunes. The last
# save, runs/merger.sav, is where dev/multiplayer_check.sh drives the player's company through the court.
#
# Usage (Git Bash, from the repository root):  sh dev/tender_scenario.sh [work dir]
#   work dir  default build/tender_scenario; it needs WrightAI (an AI without library dependencies)
#             in <work dir>/ai:  python dev/fetch_ais.py --dest <work dir>/ai WrightAI
#
# Everything happens in the work dir: openttd.cfg, scripts/, runs/<run>.log|.sav|.console.log.
# About fifteen seconds.
set -e

REPO=$(cd "$(dirname "$0")/.." && pwd)
EXE="$REPO/build/openttd.exe"
WORK=${1:-"$REPO/build/tender_scenario"}
TICKS_PER_YEAR=27010
TICKS_PER_DAY=74

fail() { echo "TENDER SCENARIO FAILED: $*"; exit 1; }
[ -x "$EXE" ] || fail "$EXE not found; run dev/build.cmd first"
ls "$WORK"/ai/WrightAI*.tar > /dev/null 2>&1 || fail "no WrightAI in $WORK/ai (python dev/fetch_ais.py --dest $WORK/ai WrightAI)"

cd "$WORK"
rm -rf runs scripts save
mkdir -p runs scripts
printf '[gui]\r\nautosave_on_exit = true\r\n[difficulty]\r\nmax_no_competitors = 5\r\ncompetitors_interval = 0\r\n[game_creation]\r\nmap_x = 8\r\nmap_y = 8\r\n[corporate]\r\nfinance_director = false\r\n[ai_players]\r\nWrightAI = \r\nWrightAI = \r\nWrightAI = \r\nWrightAI = \r\nWrightAI = \r\n' > openttd.cfg

# run <name> <save to load, or -g for a new game> <ticks> <debug level>
run() {
	rm -rf save/autosave tender_console.log
	printf 'debug_level corporate=%s\r\n' "$4" > scripts/autoexec.scr
	if [ "$2" = "-g" ]; then LOAD=""; else LOAD="$2"; fi
	"$EXE" -vnull:ticks="$3" -snull -mnull -g $LOAD -G 4242 -x -c "$WORK/openttd.cfg" 2> "runs/$1.log" || fail "run $1 exited with an error"
	[ -f save/autosave/exit.sav ] || fail "run $1 wrote no save"
	cp save/autosave/exit.sav "runs/$1.sav"
	if [ -f tender_console.log ]; then cp tender_console.log "runs/$1.console.log"; fi
	! grep -a "inconsistent book\|inconsistent court\|inconsistent debt market\|inconsistent credit market\|inconsistent market\|failed after\|tendering to offer .* failed" "runs/$1.log" || fail "run $1 broke an invariant"
}

# roundtrip <run>: load the run's save and dump, save after one tick (no day boundary), load and dump again.
PATTERN="Tender loaded\|Insolvency loaded\|Debt loaded\|Bank loaded\|Stock loaded\|Director loaded\|Climate after load\|Ledger: company"
roundtrip() {
	rm -f scripts/game_start.scr
	run "$1_f" "runs/$1.sav" 1 2
	run "$1_g" "runs/$1_f.sav" 1 2
	grep -a "$PATTERN" "runs/$1_f.log" | sed 's/^\[[^]]*\] //' > "runs/dump_$1_f.txt"
	grep -a "$PATTERN" "runs/$1_g.log" | sed 's/^\[[^]]*\] //' > "runs/dump_$1_g.txt"
	cmp -s "runs/dump_$1_f.txt" "runs/dump_$1_g.txt" || { diff "runs/dump_$1_f.txt" "runs/dump_$1_g.txt"; fail "save -> load -> save changed the corporate layer at $1"; }
}

# chain <prefix> <months>: monthly scripts <prefix>1 .. <prefix><months>, each scheduling the next; the
# commands of month n come from the function month_<prefix> n. The console log is opened by game_start.scr.
chain() {
	for n in $(seq 1 "$2"); do
		{
			"month_$1" "$n"
			if [ "$n" -lt "$2" ]; then printf 'schedule on-next-calendar-month scripts/%s%d.scr\r\n' "$1" $((n + 1)); fi
		} > "scripts/$1$n.scr"
	done
}

# Three years of accounts and vehicles for the AIs.
rm -f scripts/game_start.scr
run start -g $((3 * TICKS_PER_YEAR)) 1

# Setup, from February of the fourth year: rich founders, three listings, two follow-on issues a year apart
# (the founders fall to about 42 %), then six months of buying towards stakes of about 30 %.
month_s() {
	case "$1" in
		1) printf 'corporate money 1 40000000\r\ncorporate money 4 40000000\r\ncorporate money 6 40000000\r\ncorporate money 3 5000000\r\nstock ipo 2 max\r\nstock ipo 3 max\r\nstock ipo 5 max\r\n' ;;
		12|24) printf 'stock issue 2 max\r\nstock issue 3 max\r\nstock issue 5 max\r\n' ;;
		25|26|27|28|29|30) printf 'stock buy 1 2 max\r\nstock buy 4 3 max\r\nstock buy 4 5 max\r\n' ;;
	esac
	if [ "$1" -eq 25 ] || [ "$1" -eq 26 ]; then printf 'stock buy 3 5 max\r\n'; fi
	if [ "$1" -eq 30 ]; then printf 'stock info\r\n'; fi
}
chain s 30
printf 'script tender_console.log\r\nschedule on-next-calendar-month scripts/s1.scr\r\n' > scripts/game_start.scr
run setup runs/start.sav $((30 * 31 * TICKS_PER_DAY)) 1

# The offers (a scheduled script runs before the economy's day: the economy date is the last of the month
# before), numbered in the order of their launch: #1 A, #2 B, #3 the raider's for company 5, #4 the knight's.
# The raider may not withdraw while its offer is the best; a month later the white knight answers, the
# raider raises and a second offer for the same target is refused.
month_l() {
	case "$1" in
		1) printf 'tender launch 1 2 max max control meridian max\r\ntender launch 4 3 min max control\r\ntender launch 4 5 min+500 max control\r\ntender withdraw 4 3\r\ntender info\r\n' ;;
		2) printf 'tender launch 6 5 max max none\r\ntender raise 4 3 min same same\r\ntender launch 4 3 min max control\r\ntender info 3\r\n' ;;
	esac
}
chain l 2
printf 'script tender_console.log\r\nschedule on-next-calendar-month scripts/l1.scr\r\n' > scripts/game_start.scr
run offers runs/setup.sav $((45 * TICKS_PER_DAY)) 1
roundtrip offers

# The contest: the knight raises again the day before A and B close (which extends C's close by a month), and
# the finance directors are switched on; after A succeeded company 1 merges company 2, whose shares it
# pledged to Meridian Capital, and after B failed company 4 waits before bidding for company 3 again; then C
# closes.
month_c() {
	case "$1" in
		1) printf 'tender raise 6 4 min same same\r\nsetting corporate.finance_director true\r\ntender info\r\n' ;;
		2) printf 'tender info\r\nstock merge 1 2\r\nstock info\r\ntender launch 4 3 min max control\r\n' ;;
		3) printf 'tender info\r\n' ;;
	esac
}
chain c 3
printf 'script tender_console.log\r\nschedule on-next-calendar-month scripts/c1.scr\r\n' > scripts/game_start.scr
run contest runs/offers.sav $((80 * TICKS_PER_DAY)) 1
roundtrip contest

# C has closed, company 2 is gone.
month_m() {
	case "$1" in
		1) printf 'tender info\r\nstock info\r\n' ;;
		2) printf 'tender info\r\n' ;;
	esac
}
chain m 2
printf 'script tender_console.log\r\nschedule on-next-calendar-month scripts/m1.scr\r\n' > scripts/game_start.scr
run merger runs/contest.sav $((50 * TICKS_PER_DAY)) 1
roundtrip merger

cat runs/start.log runs/setup.log runs/offers.log runs/contest.log runs/merger.log > runs/all.log
cat runs/*.console.log > runs/all_console.log 2> /dev/null || true

expect() {
	grep -a -q "$1" runs/all.log || fail "$2 (no '$1' in runs/all.log)"
}
expect_console() {
	grep -a -q "$1" runs/all_console.log || fail "$2 (no '$1' in the console logs)"
}

# A: a leveraged offer that succeeds and ends in a merger.
expect "Tender: company 0 launches offer #1 for company 1" "company 1 did not launch its offer for company 2"
expect "Bank: company 0 Meridian Capital: draws" "Meridian Capital did not finance company 1's offer"
expect "Tender: company 0 offer succeeded: #1 for company 1" "company 1's offer did not succeed"
expect "Debt: company 0 pledges as lien" "the shares bought were not pledged to the bank"
expect "Debt: company 0 merges company 1: [0-9]* pledged shares of it cease to exist" "the merger did not end the pledge of the target's shares"
expect "Stock: company 0 merges company 1" "company 1 did not merge company 2"
# B: an offer that fails on its condition, and the wait.
expect "Tender: company 3 launches offer #2 for company 2" "company 4 did not launch its offer for company 3"
expect "Tender: company 3 offer failed on its condition: #2 for company 2" "company 4's offer did not fail on its condition"
expect_console "Refused: already bidding" "a second offer of company 4 for company 3 was not refused while the first was open"
expect_console "Refused: cooling off" "company 4 did not have to wait after its failed offer"
# C: a contested offer won by a white knight.
expect "Tender: company 3 launches offer #3 for company 4" "company 4 did not launch its offer for company 5"
expect_console "Refused: withdrawal not allowed" "company 4 could withdraw an offer nobody had outbid"
expect "Tender: company 5 launches a rival offer #4 for company 4" "the player's company did not answer as a white knight"
expect "Tender: company 3 raises offer #3" "the raider did not raise"
expect "Tender: company 5 raises offer #4" "the white knight did not raise"
expect "Director 2 ([A-Za-z]*): tenders [0-9]* shares of company 4" "company 3's director did not tender its holding of company 5"
expect "Tender: company 5 offer succeeded: #4 for company 4" "the white knight did not win"
expect "Tender: company 3 offer outbid: #3" "the raider was not outbid"
# Round trips with offers open.
grep -a -q "Tender loaded: offer" runs/dump_offers_f.txt || fail "the save with offers open holds no offer"
grep -a -q "Tender loaded: cooldown" runs/dump_contest_f.txt || fail "the save after the contest holds no failed bidder waiting"

echo "TENDER SCENARIO OK"
