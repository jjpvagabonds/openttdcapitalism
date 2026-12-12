#!/bin/sh
# Savegames for looking at the windows of deals between companies as a human player (docs/magnate/DEV_NOTES.md,
# "GUI recipes"). Starts from dev/banking_scenario.sh's healthy.sav (15 August 1961), whose human company 1,
# "Fudingbridge & Wombleton Motors" (listed, rated A, 15 % of company 12, bank debt and two bonds), is the
# company a player plays when a save is loaded in single player. Headless, month by month (each run from the
# middle of a month to the middle of the next, its orders at the start of the month between), with the real
# commands from console scripts; the money cheat stands in for rich founders ("corporate money") and for
# companies that spend everything ("corporate drain"), so nothing depends on the AIs' fortunes. Company ids of
# the console start at 1, those of the log at 0.
#   Sep 1961  company 1 issues shares (its founder falls to 62.5 %) and company 12 buys 5 %: it holds over a
#             quarter of company 1; companies 5 and 14 list; company 1 lends company 5 an unsecured loan and
#             asks company 14 for one secured by 1,000 of its shares of company 12 (kept on a default), and
#             pledges 500 more to Meridian Capital; company 10 buys shares of company 12; company 7 borrows
#             all the Union Commercial Bank and Meridian Capital lend;
#   Oct 1961  the loans are accepted; company 12 bids for company 1 and company 5 bids against it (company 1
#             is the target of a contested offer); company 5 offers company 1 a loan, company 4 asks it for
#             one, company 1 offers company 6 one (open offers both ways);
#   every month company 7 spends everything: missed interest, arrears; in November 1961 it files for
#             restructuring (settled at once); a rich founder carries it on probation until August 1962, when
#             it spends everything again: the restructured loan's interest goes unpaid, and its default on
#             probation is liquidation (a company for sale, at the time of company 10's auction);
#   Nov 1961  on company 14 buys 5 % of company 5 every month;
#   Mar 1962  company 14 (a quarter of company 5) bids for company 5, and company 1 bids against it, financed
#             by Meridian Capital against the shares (company 1 is a bidder in a contested, leveraged offer);
#   Apr 1962  company 10 asks company 15 for a six-month loan secured by its shares of company 12 (auctioned on
#             a default), accepted in May; from September 1962 it spends everything: it misses its interest, and when
#             it is three months overdue company 15 seizes the shares, which go to auction.
# The saves (in the work dir), each the first month-middle save that shows what it is for, all with company 1
# as the player:
#   target.sav   a = company 1 the target of a contested tender offer, with company 12 (over 25 %) on its register;
#   bidder.sav   b = company 1 a bidder (financed by Meridian Capital) in a contest for company 5;
#   loans.sav    c = loan offers received and made, loans as lender and as borrower, one secured;
#   auction.sav  d = a pledged holding of company 1, a live auction it may bid in, and a company for sale.
# Every save is loaded again headless at debug level 2 and checked (runs/verify_<save>.log); prints
# DEAL SCENARIO OK. About a minute.
#
# Usage (Git Bash, from the repository root):  sh dev/deal_scenario.sh [work dir]
#   work dir       default build/deal_scenario
#   EXE=<game>     the game to run (default build/openttd.exe)
#   START=<save>   the savegame to start from (default build/banking_scenario/healthy.sav: run sh
#                  dev/banking_scenario.sh first)
set -e

REPO=$(cd "$(dirname "$0")/.." && pwd)
EXE=${EXE:-"$REPO/build/openttd.exe"}
START=${START:-"$REPO/build/banking_scenario/healthy.sav"}
WORK=${1:-"$REPO/build/deal_scenario"}
TICKS_PER_DAY=74
MONTH_TICKS=$((30 * TICKS_PER_DAY))
MONTHS=20

fail() { echo "DEAL SCENARIO FAILED: $*"; exit 1; }
[ -x "$EXE" ] || fail "$EXE not found; run dev/build.cmd first"
[ -f "$START" ] || fail "no $START; run sh dev/banking_scenario.sh first"

mkdir -p "$WORK"
cd "$WORK"
rm -rf runs scripts save target.sav bidder.sav loans.sav auction.sav
mkdir -p runs scripts
cp "$START" runs/m00.sav
printf '[gui]\r\nautosave_on_exit = true\r\n[corporate]\r\nfinance_director = false\r\n' > openttd.cfg

# run <name> <save to load> <ticks> <debug level>
run() {
	rm -rf save/autosave deal_console.log
	printf 'debug_level corporate=%s\r\n' "$4" > scripts/autoexec.scr
	"$EXE" -vnull:ticks="$3" -snull -mnull -g "$2" -G 4242 -x -c "$WORK/openttd.cfg" 2> "runs/$1.log" || fail "run $1 exited with an error"
	[ -f save/autosave/exit.sav ] || fail "run $1 wrote no save"
	cp save/autosave/exit.sav "runs/$1.sav"
	if [ -f deal_console.log ]; then cp deal_console.log "runs/$1.console.log"; fi
	! grep -a "inconsistent book\|inconsistent court\|inconsistent debt market\|inconsistent credit market\|inconsistent market\|upstream's loan command failed\|failed after" "runs/$1.log" || fail "run $1 broke an invariant"
}

# orders <n>: the console commands at the start of month n (month 1 = September 1961).
orders() {
	case "$1" in
		1) printf 'corporate money 1 20000000\r\ncorporate money 12 30000000\r\ncorporate money 5 20000000\r\ncorporate money 14 20000000\r\ncorporate money 15 2000000\r\ncorporate money 10 2000000\r\n'
		   printf 'stock issue 1 max\r\nstock buy 12 1 max\r\nstock ipo 5 max\r\nstock ipo 14 max\r\nstock buy 14 5 max\r\nstock buy 10 12 max\r\n'
		   printf 'debt loan offer 1 5 200000 base+300 24\r\ndebt loan ask 1 14 150000 base+400 36 12 1000 keep\r\ndebt pledge 1 meridian 12 500\r\n'
		   printf 'bank draw 7 union max\r\nbank draw 7 meridian max\r\n' ;;
		2) printf 'debt loan accept 5 first\r\ndebt loan accept 14 first\r\ntender launch 12 1 min max none\r\ntender launch 5 1 min+300 max none\r\n'
		   printf 'debt loan offer 5 1 300000 base+250 12\r\ndebt loan ask 4 1 50000 base+600 12\r\ndebt loan offer 1 6 80000 base+500 6\r\nstock buy 14 5 max\r\n' ;;
		3) printf 'stock buy 14 5 max\r\ninsolvency file 7\r\n' ;;
		4) printf 'stock buy 14 5 max\r\ncorporate money 7 3000000\r\n' ;;
		7) printf 'stock buy 14 5 max\r\ntender launch 14 5 min max none\r\ntender launch 1 5 min+300 max none meridian max\r\n' ;;
		8) printf 'stock buy 14 5 max\r\ndebt loan ask 10 15 80000 base+500 6 12 max\r\n' ;;
		9) printf 'stock buy 14 5 max\r\ndebt loan accept 15 first\r\n' ;;
		*) printf 'stock buy 14 5 max\r\n' ;;
	esac
	# Company 7 spends everything every month: missed interest, arrears; it files for restructuring (month 3).
	# A rich founder then carries it on probation, until it spends everything again from month 12: the
	# restructured loan's interest (due from the first month since the M2 review) goes unpaid, and its default
	# on probation is liquidation, whose sale (months 15-16) meets company 10's seized shares at auction.
	if [ "$1" -le 3 ] || [ "$1" -ge 12 ]; then printf 'corporate drain 7\r\n'; fi
	# Company 10 does so from month 13: it misses its interest to company 15, which seizes the pledged shares when it is three months overdue.
	if [ "$1" -ge 13 ]; then printf 'corporate drain 10\r\n'; fi
	printf 'tender info 1\r\ndebt info 1\r\ndebt auctions 1\r\ninsolvency info 7\r\ninsolvency info 10\r\n'
}

n=1
while [ "$n" -le "$MONTHS" ]; do
	{ printf 'getdate\r\n'; orders "$n"; } > scripts/orders.scr
	printf 'script deal_console.log\r\nschedule on-next-calendar-month scripts/orders.scr\r\n' > scripts/game_start.scr
	run "$(printf 'm%02d' "$n")" "runs/$(printf 'm%02d' $((n - 1))).sav" "$MONTH_TICKS" 1
	n=$((n + 1))
done
rm -f scripts/game_start.scr scripts/orders.scr

# dump <month>: load a month's save at debug level 2 and keep what the corporate layer loaded.
dump() {
	run "verify_$1" "runs/$1.sav" 1 2
	grep -a "loaded: \|^\[.*\] Insolvency loaded" "runs/verify_$1.log" > "runs/state_$1.txt" || true
}

# has <month> <pattern>: the month's loaded state matches.
has() {
	grep -a -q "$2" "runs/state_$1.txt"
}

# pick <save> <predicate function>: the first month whose state satisfies the predicate becomes the save.
pick() {
	n=1
	while [ "$n" -le "$MONTHS" ]; do
		m=$(printf 'm%02d' "$n")
		[ -f "runs/state_$m.txt" ] || dump "$m"
		if "$2" "$m"; then
			cp "runs/$m.sav" "$1.sav"
			DATE=$(grep -a -m 1 "^Date: " "runs/$m.console.log" 2> /dev/null | sed 's/^Date: //')
			echo "$1.sav: month $n (orders of $DATE)"
			return 0
		fi
		n=$((n + 1))
	done
	fail "no month shows what $1.sav is for (see $WORK/runs/state_*.txt)"
}

# a: two offers for company 1 (log id 0), company 12 (log id 11) holds over a quarter of it.
is_target() {
	[ "$(grep -a -c "Tender loaded: offer [0-9]* bidder [0-9]* target 0 " "runs/state_$1.txt")" -ge 2 ]
}
# b: company 1 bids, financed by Meridian Capital (lender 2), against a rival offer for the same target.
is_bidder() {
	LINE=$(grep -a -m 1 "Tender loaded: offer [0-9]* bidder 0 target [0-9]* .* lender 2 borrowed [1-9]" "runs/state_$1.txt") || return 1
	TARGET=$(echo "$LINE" | sed 's/.* target \([0-9]*\) .*/\1/')
	[ "$(grep -a -c "Tender loaded: offer [0-9]* bidder [0-9]* target $TARGET " "runs/state_$1.txt")" -ge 2 ]
}
# c: offers to and from company 1, loans as lender and as borrower, a loan secured by a lien.
is_loans() {
	has "$1" "Debt loaded: offer [0-9]* from [0-9]* to 0 " && has "$1" "Debt loaded: offer [0-9]* from 0 to " &&
		has "$1" "Debt loaded: loan [0-9]* lender 0 " && has "$1" "Debt loaded: loan [0-9]* lender [0-9]* borrower 0 " && has "$1" "Debt loaded: lien [0-9]* owner 0 creditor 1:"
}
# d: company 1 has pledged shares, an auction of seized shares is open that company 1 is no party to, a company is in its liquidation sale.
is_auction() {
	has "$1" "Debt loaded: lien [0-9]* owner 0 " && has "$1" "Debt loaded: auction [0-9]* reason 0 .* seller [1-9]" && has "$1" "Insolvency loaded: company [0-9]* stage 3 phase 0 "
}

pick target is_target
pick bidder is_bidder
pick loans is_loans
pick auction is_auction
# The auction of company 10's seized shares ran to its end live: sold (to a bidder, or to the public at the
# reserve without one) and its proceeds paid the lending company (M2 engineering review: no soak ever had one).
grep -a -q "auction won:\|auction sold to the public:" runs/m*.log || fail "the auction of company 10's seized shares never closed"
grep -a -q "proceeds paid from" runs/m*.log || fail "the auction's proceeds paid no creditor"
echo "DEAL SCENARIO OK"
