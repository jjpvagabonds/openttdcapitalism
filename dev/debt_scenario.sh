#!/bin/sh
# Headless scenario of the debt instruments (docs/magnate/DEV_NOTES.md, "Debt instruments"): plays a
# new game with five AI companies for three years, then drives the real commands from console
# scripts through every instrument's life:
#   - company 4 lists and issues a 5-year and a 10-year bond; the first coupon is paid six months on;
#     later the 5-year bond is redeemed early;
#   - company 3 offers company 5 a loan secured by company 5's shares of company 4, the lender keeping
#     the collateral on a default; company 5 accepts, then spends all its cash ("corporate drain"; a
#     company may give away only cash beyond all its debts): three months in
#     arrears and company 3 takes shares worth what is owed;
#   - company 1 offers company 2 a loan nobody answers (it lapses); company 2 asks company 3 for one,
#     which company 3 declines;
#   - company 2 buys shares of company 4 for three months, pledges them to Meridian Capital, borrows
#     all Meridian lends against them and spends all its cash: arrears, default, and Meridian seizes
#     the shares; companies 3 and 1 bid in the auction (a contested auction: 1 bids more and wins),
#     the proceeds repay Meridian; the default also opens restructuring proceedings, and a month later
#     the court settles what is left of company 2's debts (docs/magnate/DEV_NOTES.md, "Insolvency");
#   - company 1 pledges the shares it won to the Union Commercial Bank; company 3 offers company 1 a
#     loan left open; then a save -> load -> save round trip must give an identical dump of the debt
#     market (and the rest of the corporate layer). Prints DEBT SCENARIO OK. Company ids of the
#     console start at 1, those of the log at 0. The money cheat stands in for rich founders, so the
#     scenario does not depend on the AIs' fortunes.
#
# Usage (Git Bash, from the repository root):  sh dev/debt_scenario.sh [work dir]
#   work dir  default build/debt_scenario; it needs WrightAI (an AI without library dependencies)
#             in <work dir>/ai:  python dev/fetch_ais.py --dest <work dir>/ai WrightAI
#
# Everything happens in the work dir: openttd.cfg, scripts/, runs/<run>.log|.sav|.console.log.
# About half a minute.
set -e

REPO=$(cd "$(dirname "$0")/.." && pwd)
EXE="$REPO/build/openttd.exe"
WORK=${1:-"$REPO/build/debt_scenario"}
TICKS_PER_YEAR=27010

fail() { echo "DEBT SCENARIO FAILED: $*"; exit 1; }
[ -x "$EXE" ] || fail "$EXE not found; run dev/build.cmd first"
ls "$WORK"/ai/WrightAI*.tar > /dev/null 2>&1 || fail "no WrightAI in $WORK/ai (python dev/fetch_ais.py --dest $WORK/ai WrightAI)"

cd "$WORK"
rm -rf runs scripts save
mkdir -p runs scripts
printf '[gui]\r\nautosave_on_exit = true\r\n[difficulty]\r\nmax_no_competitors = 5\r\ncompetitors_interval = 0\r\n[game_creation]\r\nmap_x = 8\r\nmap_y = 8\r\n[corporate]\r\nfinance_director = false\r\n[ai_players]\r\nWrightAI = \r\nWrightAI = \r\nWrightAI = \r\nWrightAI = \r\nWrightAI = \r\n' > openttd.cfg

# run <name> <save to load, or -g for a new game> <ticks> <debug level>
run() {
	rm -rf save/autosave debt_console.log
	printf 'debug_level corporate=%s\r\n' "$4" > scripts/autoexec.scr
	if [ "$2" = "-g" ]; then LOAD=""; else LOAD="$2"; fi
	"$EXE" -vnull:ticks="$3" -snull -mnull -g $LOAD -G 4242 -x -c "$WORK/openttd.cfg" 2> "runs/$1.log" || fail "run $1 exited with an error"
	[ -f save/autosave/exit.sav ] || fail "run $1 wrote no save"
	cp save/autosave/exit.sav "runs/$1.sav"
	if [ -f debt_console.log ]; then cp debt_console.log "runs/$1.console.log"; fi
	! grep -a "inconsistent debt market\|inconsistent credit market\|inconsistent market\|upstream's loan command failed" "runs/$1.log" || fail "run $1 broke an invariant"
}

# expect <run> <pattern> <what>: the run's log must contain the pattern.
expect() {
	grep -a -q "$2" "runs/$1.log" || fail "run $1: $3 (no '$2' in runs/$1.log)"
}

# Three years of accounts and vehicles for the AIs.
rm -f scripts/game_start.scr
run start -g $((3 * TICKS_PER_YEAR)) 1

# A loaded game is still paused while scripts/game_start.scr runs: the orders go at the start of the
# next months, before the monthly work of the same day. The AI scripts cannot continue after a load
# (WrightAI's own bug), so the companies' cash changes only by their vehicles' income and the orders.
printf 'script debt_console.log\r\nschedule on-next-calendar-month scripts/m1.scr\r\n' > scripts/game_start.scr
printf 'corporate money 1 5000000\r\ncorporate money 2 3000000\r\ncorporate money 3 5000000\r\ncorporate money 4 2000000\r\ncorporate money 5 2000000\r\nstock ipo 4 max\r\nbank repay 4 crown all\r\nbank repay 2 crown all\r\nbank repay 5 crown all\r\nschedule on-next-calendar-month scripts/m2.scr\r\n' > scripts/m1.scr
printf 'stock buy 2 4 max\r\nstock buy 5 4 max\r\ndebt bond issue 4 5 100000\r\ndebt bond issue 4 10 100000\r\ndebt loan offer 3 5 100000 base+300 12 4 max keep\r\ndebt loan accept 5 first\r\ndebt loan offer 1 2 50000 base+200 12\r\ndebt loan ask 2 3 50000 base+200 12\r\ndebt loan decline 3 first\r\ndebt info\r\nschedule on-next-calendar-month scripts/m3.scr\r\n' > scripts/m2.scr
printf 'stock buy 2 4 max\r\nschedule on-next-calendar-month scripts/m4.scr\r\n' > scripts/m3.scr
printf 'stock buy 2 4 max\r\ndebt pledge 2 meridian 4 max\r\nbank draw 2 meridian max\r\ndebt info 2\r\ncorporate drain 2\r\ncorporate drain 5\r\nschedule on-next-calendar-month scripts/drain.scr\r\n' > scripts/m4.scr
printf 'corporate drain 2\r\ncorporate drain 5\r\ndebt auctions 3\r\ndebt bid 3 first reserve\r\ndebt bid 1 first reserve+25000\r\nschedule on-next-calendar-month scripts/drain.scr\r\n' > scripts/drain.scr
run a runs/start.sav $((11 * TICKS_PER_YEAR / 12)) 1
expect a "Stock: company 3 IPO" "company 4 did not list"
expect a "Debt: company 3 issues bond" "company 4 issued no bond"
expect a "Debt: company 3 pays coupon of bond" "company 4 paid no coupon"
expect a "Debt: company 2 offers a loan as offer" "company 3 offered no loan"
expect a "Debt: company 4 accepts offer" "company 5 accepted no offer"
expect a "Debt: company 4 borrows loan" "no loan between companies was made"
expect a "Debt: company 4 pledges as lien" "company 5 pledged no shares for its loan"
expect a "Debt: company 0 offer lapsed" "company 1's offer did not lapse"
expect a "Debt: company 1 asks for a loan as request" "company 2 asked for no loan"
expect a "Debt: company 2 declines offer" "company 3 declined no request"
expect a "Debt: company 4 misses a payment of" "company 5 missed no payment"
expect a "Debt: company 4 lender keeps collateral of loan" "company 3 did not keep the collateral"
expect a "shares of company 3 pass from company 4 to company 2 outside the market" "the kept shares did not move"
expect a "Debt: company 1 pledges as lien .*, Meridian Capital" "company 2 pledged nothing to Meridian Capital"
expect a "Bank: company 1 Meridian Capital: draws" "company 2 did not borrow from Meridian Capital"
expect a "Bank: company 1: default" "company 2 did not default"
expect a "Debt: company 1 collateral seized under lien" "Meridian Capital seized nothing"
expect a "Debt: company 1 auction opened" "no auction opened"
expect a "Debt: company 1 bids in auction .*, company 2:" "company 3 did not bid"
expect a "Debt: company 1 bids in auction .*, company 0:" "company 1 did not bid"
expect a "Debt: company 1 auction won: .*, company 0:" "company 1 did not win the contested auction"
expect a "Debt: company 1 proceeds paid from .*, Meridian Capital" "the proceeds did not repay Meridian Capital"
expect a "shares of company 3 pass from company 1 to company 0 outside the market" "the auctioned shares did not move"

# The early redemption, a pledge to the Union Commercial Bank, and an offer left open for the round
# trip. Run a ends on the last day of a month, so the script runs on the first day of run b; the run
# ends 27 days later, before the offer lapses (45 days), and away from a month boundary.
printf 'script debt_console.log\r\nschedule on-next-calendar-month scripts/b1.scr\r\n' > scripts/game_start.scr
printf 'debt bond redeem 4 first\r\ndebt pledge 1 union 4 max\r\ndebt loan offer 3 1 60000 base+200 12\r\ndebt info\r\n' > scripts/b1.scr
run b runs/a.sav 2000 1
expect b "Debt: company 3 redeems bond" "company 4 redeemed no bond"
expect b "Debt: company 0 pledges as lien .*, Union Commercial Bank" "company 1 pledged nothing to the Union Commercial Bank"
expect b "Debt: company 2 offers a loan as offer" "company 3 made no offer"

# Round trip: load and dump, save after one tick (no day boundary), load and dump again.
rm -f scripts/game_start.scr
run f runs/b.sav 1 2
run g runs/f.sav 1 2
PATTERN="Debt loaded\|Bank loaded\|Stock loaded\|Director loaded\|Climate after load\|Ledger: company"
grep -a "$PATTERN" runs/f.log | sed 's/^\[[^]]*\] //' > runs/dump_f.txt
grep -a "$PATTERN" runs/g.log | sed 's/^\[[^]]*\] //' > runs/dump_g.txt
grep -a -q "Debt loaded: bond" runs/dump_f.txt || fail "the savegame holds no bond"
grep -a -q "Debt loaded: lien" runs/dump_f.txt || fail "the savegame holds no lien"
grep -a -q "Debt loaded: offer" runs/dump_f.txt || fail "the savegame holds no offer"
cmp -s runs/dump_f.txt runs/dump_g.txt || { diff runs/dump_f.txt runs/dump_g.txt; fail "save -> load -> save changed the debt market or the rest of the corporate layer"; }

echo "DEBT SCENARIO OK"
