#!/bin/sh
# Savegames for looking at the banking windows as a human player (docs/magnate/DEV_NOTES.md, "Banking
# and credit", "Debt instruments", "Insolvency", "GUI recipes"). Starts from dev/gui_scenario.sh's
# gui.sav (January 1960), whose human company 1, "Fudingbridge & Wombleton Motors" (listed, no
# vehicles), is the company a player plays when a save is loaded in single player (the first company
# that is not an AI). Without vehicles a company has no earnings, so no bank limit worth the name and
# no restructured loan (the court terms out only what half the earnings can serve): company 1 first buys
# a business by taking over two AI companies through the stock exchange. Headless, from console scripts
# with the real commands; the money cheat stands in for a rich founder ("corporate money") and for a
# company that spends everything ("corporate drain"), so nothing depends on the AIs' fortunes. Company
# ids of the console start at 1, those of the log at 0.
#   1960      companies 2 and 3 (AIs rated AAA, with aircraft) issue shares; company 3 (28 % of company
#             2) puts company 2 in play with a small tender offer, company 1 answers with an offer for
#             every share on condition of control and company 3 tenders to it; company 1 wins and merges
#             company 2 (its business, and its 40 % of company 3; its 40 % of company 1 is cancelled);
#             company 1 issues shares, company 12 (an AI) lists and buys them (25 %);
#   1961      company 3 issues again (its founder falls below half), company 1 bids for every other
#             share on condition of control, wins and merges company 3 (earnings ~170-200k a year);
#             company 1 buys 15 % of company 12 and, in August, borrows from all three banks and sells
#             a 5-year and a 10-year bond;
#   Sep 1961  on, company 1 sells its holding (5 % a month, by November) and spends everything at the
#             start of every month: missed interest, arrears (rated C), Meridian calls its loan;
#   Dec 1961  the default (rated D), restructuring proceedings; on 1 January 1962 the court settles.
# The saves (in the work dir), each taken in the middle of a month, all with company 1 as the player:
#   healthy.sav    1961-08-15: rated A (all five components scoring), solvent; Crown Savings Bank 100k
#                  of 300k, Union Commercial Bank 250k (381k more available), Meridian Capital 150k (1.0M
#                  more); bonds of 150k (5 years, 6.3 %) and 100k (10 years, 6.8 %); total debt 750k;
#                  cash 1.5M; 17 aircraft; 15 % of company 12;
#   arrears.sav    1961-10-15: rated C, ~10k overdue to the Union and Meridian (missed interest; Meridian
#                  has called its loan), the default on 1961-12-01 (two months ahead), bonds still current;
#   court.sav      1961-11-15: rated C, ~17k overdue, one month before the default (1961-12-01), which
#                  opens restructuring proceedings settled on 1962-01-01. The court's preview (what the
#                  forced restructuring would do now): of 767k owed (Crown, Union, Meridian, two bonds),
#                  381k termed out (74 installments from 1962-12-01) and 381k converted into new shares,
#                  nothing written off, the founder from 75 % to 31 %;
#   probation.sav  1962-01-15: settled on 1962-01-01 (the founder from 75 % to 19 %), on probation until
#                  1965-01-01, rated CCC, a restructured loan of 386k at 6.5 % in its payment holiday
#                  (first installment 1963-02-01); the Crown lends only its 20k working line.
# The rival viewer: company 12 (an AI, listed, rated AAA, holds 25 % of company 1 before the
# restructuring; company 1 holds 15 % of it in healthy.sav). Every save is loaded again headless (debug
# level 2 and the console's bank, debt, insolvency and stock queries: runs/verify_<save>.*), its
# essentials are checked (grade, facilities, bonds, arrears and deadline, the court's plan, the
# restructured loan), and it is summarised in one line. The figures above are those of the gui.sav of
# December 2026; another gui.sav gives others, the checks hold or fail loudly. Prints BANKING SCENARIO OK.
#
# Usage (Git Bash, from the repository root):  sh dev/banking_scenario.sh [work dir]
#   work dir       default build/banking_scenario
#   EXE=<game>     the game to run (default build/openttd.exe), e.g. a copy while build/ is rebuilt
#   START=<save>   the savegame to start from (default build/gui_scenario/gui.sav: run sh
#                  dev/gui_scenario.sh first, which needs dev/stock_scenario.sh's f.sav)
# No AI needs to be installed: the AI companies' vehicles keep earning whether or not their scripts run.
# Everything happens in the work dir: openttd.cfg, scripts/, runs/<run>.log|.sav|.console.log, the
# four saves. About half a minute.
set -e

REPO=$(cd "$(dirname "$0")/.." && pwd)
EXE=${EXE:-"$REPO/build/openttd.exe"}
START=${START:-"$REPO/build/gui_scenario/gui.sav"}
WORK=${1:-"$REPO/build/banking_scenario"}
TICKS_PER_DAY=74

fail() { echo "BANKING SCENARIO FAILED: $*"; exit 1; }
[ -x "$EXE" ] || fail "$EXE not found; run dev/build.cmd first"
[ -f "$START" ] || fail "no $START; run sh dev/gui_scenario.sh first"

mkdir -p "$WORK"
cd "$WORK"
rm -rf runs scripts save healthy.sav arrears.sav court.sav probation.sav
mkdir -p runs scripts
cp "$START" runs/start.sav
printf '[gui]\r\nautosave_on_exit = true\r\n[corporate]\r\nfinance_director = false\r\n' > openttd.cfg

# run <name> <save to load> <ticks> <debug level>
run() {
	rm -rf save/autosave banking_console.log
	printf 'debug_level corporate=%s\r\n' "$4" > scripts/autoexec.scr
	"$EXE" -vnull:ticks="$3" -snull -mnull -g "$2" -G 4242 -x -c "$WORK/openttd.cfg" 2> "runs/$1.log" || fail "run $1 exited with an error"
	[ -f save/autosave/exit.sav ] || fail "run $1 wrote no save"
	cp save/autosave/exit.sav "runs/$1.sav"
	if [ -f banking_console.log ]; then cp banking_console.log "runs/$1.console.log"; fi
	! grep -a "inconsistent book\|inconsistent court\|inconsistent debt market\|inconsistent credit market\|inconsistent market\|upstream's loan command failed\|failed after" "runs/$1.log" || fail "run $1 broke an invariant"
	if [ -f "runs/$1.console.log" ]; then
		! grep -a "Refused\|Command failed\|No amount is possible\|Invalid amount\|Unknown company" "runs/$1.console.log" || fail "a console command of run $1 was refused (see $WORK/runs/$1.console.log)"
	fi
}

# chain <prefix> <months>: monthly scripts <prefix>1 .. <prefix><months>, each scheduling the next; the
# commands of month n come from the function month_<prefix> n. A loaded game is paused while
# game_start.scr runs, so the orders go at the start of the next months (when the economy date is still
# the last day of the month before, ahead of the month's work).
chain() {
	for n in $(seq 1 "$2"); do
		{
			printf 'getdate\r\n'
			"month_$1" "$n"
			if [ "$n" -lt "$2" ]; then printf 'schedule on-next-calendar-month scripts/%s%d.scr\r\n' "$1" $((n + 1)); fi
		} > "scripts/$1$n.scr"
	done
	printf 'script banking_console.log\r\nschedule on-next-calendar-month scripts/%s1.scr\r\n' "$1" > scripts/game_start.scr
}

# expect <run> <pattern> <what>: the run's log must contain the pattern.
expect() {
	grep -a -q "$2" "runs/$1.log" || fail "run $1: $3 (no '$2' in runs/$1.log)"
}

# has <save> <pattern> <what>: what loading the save printed (its console output or its debug log) must match.
has() {
	grep -a -q "$2" "runs/verify_$1.console.log" "runs/verify_$1.log" || fail "$1.sav: $3 (no '$2' in $WORK/runs/verify_$1.*)"
}

# count <save> <pattern>: how many lines of the console's output match.
count() {
	grep -a -c "$2" "runs/verify_$1.console.log" || true
}

# verify <save>: load the save headless at debug level 2 (the loaded state: Bank/Debt/Insolvency loaded),
# let the console's queries describe company 1, check what every save must have, then check_<save>, and
# print one line. The save is kept in the work dir.
verify() {
	cp "runs/$1.sav" "$1.sav"
	printf 'script banking_console.log\r\ngetdate\r\ncompanies\r\nbank info 1\r\ndebt info 1\r\ninsolvency info 1\r\ninsolvency preview 1\r\nstock info 1\r\nstock info 12\r\n' > scripts/game_start.scr
	run "verify_$1" "$1.sav" 1 2
	rm -f scripts/game_start.scr
	V="runs/verify_$1.console.log"
	[ -f "$V" ] || fail "loading $1.sav printed nothing"
	DATE=$(grep -a -m 1 "^Date: " "$V" | sed 's/^Date: //')
	DAY=$(echo "$DATE" | sed 's/^[0-9]*-[0-9]*-0*//')
	[ "$DAY" -ge 5 ] && [ "$DAY" -le 25 ] || fail "$1.sav was not taken away from a month boundary ($DATE)"
	grep -a "^#:" "$V" | grep -a -v ") AI$" | head -n 1 | grep -a -q "^#:1(" || fail "company 1 is not the player's company in $1.sav"
	has "$1" "^#:1(.*(T:[0-9]*, R:[0-9]*, P:[1-9]" "company 1 runs no aircraft"
	has "$1" "^Company 1: listed" "company 1 is not listed"
	has "$1" "^#:12(.*) AI$" "company 12, the rival, is gone"
	has "$1" "^Company 12: listed" "company 12, the rival, is not listed"
	has "$1" "Bank loaded: company 0 " "no credit record of company 1"
	has "$1" "Insolvency loaded: company 0 " "no court record of company 1"
	"check_$1"
	GRADE=$(grep -a -m 1 "^Company 1: rated " "$V" | sed 's/^Company 1: rated \([A-D]*\) .*/\1/')
	DEBT=$(grep -a -m 1 "^Company 1: total debt " "$V" | sed 's/^Company 1: total debt \([^,]*\), arrears \([^,]*\),.*/\1 (arrears \2)/')
	BANKS=$(grep -a "^  \(crown\|union\|meridian\): drawn " "$V" | sed 's/^  \([a-z]*\): drawn \([^,]*\),.*/\1 \2/' | tr '\n' ' ' | sed 's/ $//; s/ \([a-z]\)/, \1/g')
	BONDS=$(grep -a "^  bond #" "$V" | sed 's/^  bond #[0-9]*: face \([^ ]*\) at [^,]*, \([0-9]*\) years.*/\1 \2y/' | tr '\n' ' ' | sed 's/ $//; s/y \([0-9]\)/y + \1/g')
	STATUS=$(grep -a "^Company 1: [a-z].*deadline" "$V" | head -n 1)
	STAGE=$(echo "$STATUS" | sed 's/^Company 1: \([^,]*\),.*/\1/')
	NEXT=$(echo "$STATUS" | sed -e 's/.*deadline - .*/nothing/' -e 's/.*deadline \([^ ]*\) (in \([0-9]*\) months) then \([^,]*\),.*/\3 on \1/')
	LOAN=$(grep -a -m 1 "^  restructured loan #" "$V" | sed 's/.*owed \([^ ]*\) .* from \([^,]*\),.*/\1, first payment \2/')
	NAME=$(grep -a -m 1 "^#:1(" "$V" | sed "s/^#:1([^)]*) Company Name: '\([^']*\)'.*/\1/")
	echo "$1.sav ($DATE): company 1 '$NAME', $GRADE, debt $DEBT: ${BANKS}; bonds ${BONDS:-none}; $STAGE, next $NEXT${LOAN:+; restructured loan $LOAN}"
}

# healthy: rated BB or better, solvent, every bank drawn and lending more, two bonds, positive cash.
check_healthy() {
	has healthy "^Company 1: rated \(AAA\|AA\|A\|BBB\|BB\) " "company 1 is rated below BB"
	has healthy "^Company 1: solvent, arrears 0 " "company 1 is not solvent"
	has healthy "Bank loaded: company 0 .*/false" "company 1 is in arrears"
	for bank in crown union meridian; do
		has healthy "^  $bank: drawn [1-9][^,]*, available [1-9][^,]*, .*, lends\." "company 1 owes $bank nothing or $bank lends it no more"
	done
	[ "$(count healthy "^  bond #[0-9]*: face [1-9]")" -ge 2 ] || fail "healthy.sav: company 1 has fewer than two bonds"
	has healthy "^#:1(.*Money: [1-9]" "company 1 has no cash"
	has healthy "^  now: leverage [1-9][0-9]*/350 ([-0-9]*bp) interest cover [1-9]" "company 1's earnings do not cover its interest (a rating without a business)"
}

# arrears: overdue amounts at the banks, the default one or two months ahead, the bonds still there.
check_arrears() {
	has arrears "^Company 1: arrears, arrears [1-9][^,]* for [0-9]* months, deadline [-0-9]* (in [12] months) then restructuring" "company 1 is not in arrears with its default one or two months ahead"
	has arrears "Bank loaded: company 0 .*/true" "the credit record of company 1 is not in arrears"
	has arrears "^  meridian: drawn [1-9].*, called\." "Meridian Capital has not called its loan"
	[ "$(count arrears "^  claim of [A-Za-z ]*: [^,]* owed, [1-9][^ ]* overdue")" -ge 2 ] || fail "arrears.sav: fewer than two creditors are owed overdue amounts"
	[ "$(count arrears "^  bond #")" -ge 2 ] || fail "arrears.sav: company 1 has fewer than two bonds"
}

# court: the default next month; the court's plan terms out and converts part of every claim (three banks,
# two bonds) and the founder's stake falls by at least ten points.
check_court() {
	has court "^Company 1: arrears, .* (in 1 months) then restructuring, may restructure yes" "company 1 does not face its default next month"
	! grep -a -A 1 "^Company 12: listed" runs/verify_court.console.log | grep -a -q " company 1: " || fail "court.sav: company 1 still holds shares, which would be sold to pay its arrears before the default"
	has court "^Company 1: restructuring possible on .*, termed [1-9].*, converted [1-9][^ ]* into [1-9]" "the restructuring would not term out and convert"
	[ "$(count court "(senior): owed [^,]*, swept [^,]*, termed [1-9][^,]*, converted [1-9]")" -ge 5 ] || fail "court.sav: the restructuring does not term out and convert every bank's and bond's claim"
	FOUNDER=$(grep -a -m 1 "^  equity .*; founder " "runs/verify_court.console.log" | sed 's/.*; founder \([0-9]*\)[.0-9]*% -> \([0-9]*\)[.0-9]*%;.*/\1 \2/')
	[ "${FOUNDER% *}" -ge $((${FOUNDER#* } + 10)) ] || fail "court.sav: the founder's stake falls too little ($FOUNDER)"
}

# probation: settled, on probation, a restructured loan whose first installment is still to come.
check_probation() {
	has probation "^Company 1: probation, arrears 0 " "company 1 is not on probation"
	has probation "Insolvency loaded: company 0 stage 2 " "the court record of company 1 is not a probation"
	has probation "Debt loaded: restructured loan [0-9]* debtor 0 " "the savegame holds no restructured loan of company 1"
	FIRST=$(grep -a -m 1 "^  restructured loan #[0-9]* of company 1: owed [1-9]" "runs/verify_probation.console.log" | sed 's/.* from \([-0-9]*\),.*/\1/')
	[ -n "$FIRST" ] || fail "probation.sav: company 1 owes nothing on a restructured loan"
	[ "$(printf '%s\n%s\n' "$DATE" "$FIRST" | sort | head -n 1)" = "$DATE" ] || fail "probation.sav: the restructured loan's payment holiday is over ($FIRST)"
}

# A: the business and the borrowing, from mid-January 1960 (month 1 = February 1960) to mid-August 1961.
month_a() {
	case "$1" in
		1) printf 'setting corporate.finance_director false\r\ncorporate money 1 30000000\r\ncorporate money 3 2000000\r\nstock issue 2 max\r\nstock issue 3 max\r\n' ;;
		2) printf 'tender launch 3 2 min 1300 none\r\ntender launch 1 2 min+3000 max control\r\ntender tender 3 2 all\r\ntender info\r\n' ;;
		3|4|15|16) printf 'tender info\r\n' ;;
		5) printf 'tender info\r\nstock merge 1 2\r\nstock info 1\r\nbank info 1\r\n' ;;
		6) printf 'corporate drain 1\r\ncorporate money 1 500000\r\nstock issue 1 max\r\nstock ipo 12 max\r\n' ;;
		7|8|9|10|11) printf 'stock buy 12 1 max\r\n' ;;
		13) printf 'corporate money 1 35000000\r\nstock issue 3 max\r\ntender launch 1 3 min+8000 max control\r\ntender info\r\n' ;;
		17) printf 'tender info\r\nstock merge 1 3\r\nstock buy 1 12 max\r\nstock info 1\r\nbank info 1\r\n' ;;
		18) printf 'stock buy 1 12 max\r\ncorporate drain 1\r\ncorporate money 1 1500000\r\nbank info 1\r\n' ;;
		19) printf 'stock buy 1 12 max\r\nbank repay 1 crown all\r\nbank draw 1 crown 100000\r\nbank draw 1 union 250000\r\ndebt bond issue 1 5 150000\r\ndebt bond issue 1 10 100000\r\nbank draw 1 meridian 150000\r\nbank info 1\r\ndebt info 1\r\n' ;;
	esac
}
chain a 19
run healthy runs/start.sav $((578 * TICKS_PER_DAY)) 1
expect healthy "Tender: company 0 offer succeeded: #2 for company 1" "company 1's tender offer for company 2 did not succeed"
expect healthy "Stock: company 0 merges company 1" "company 1 did not merge company 2"
expect healthy "Tender: company 0 offer succeeded: #3 for company 2" "company 1's tender offer for company 3 did not succeed"
expect healthy "Stock: company 0 merges company 2" "company 1 did not merge company 3"
expect healthy "Bank: company 0 Union Commercial Bank: draws" "company 1 did not borrow from the Union Commercial Bank"
expect healthy "Bank: company 0 Meridian Capital: draws" "company 1 did not borrow from Meridian Capital"
expect healthy "Debt: company 0 issues bond" "company 1 issued no bond"
verify healthy

# B: at the start of September and October 1961 company 1 sells a third of its holding (the most a month)
# and spends everything: the month's interest finds nothing to collect.
month_b() {
	printf 'stock sell 1 12 max\r\ncorporate drain 1\r\nbank info 1\r\ninsolvency info 1\r\n'
}
chain b 2
run arrears runs/healthy.sav $((61 * TICKS_PER_DAY)) 1
expect arrears "Bank: company 0: arrears" "company 1 did not go into arrears"
expect arrears "Credit: company 0 rated C " "company 1 was not downgraded to C"
expect arrears "Bank: company 0 Meridian Capital: loan called" "Meridian Capital did not call its loan"
verify arrears

# C: and in November: the last of the holding goes (nothing is left for the sale before a default, which
# would otherwise pay the arrears).
month_c() {
	printf 'stock sell 1 12 max\r\ncorporate drain 1\r\nbank info 1\r\ninsolvency info 1\r\ninsolvency preview 1\r\n'
}
chain c 1
run court runs/arrears.sav $((31 * TICKS_PER_DAY)) 1
verify court

# D: and in December: the default, restructuring proceedings (the stay), the settlement on 1 January 1962.
month_d() {
	case "$1" in
		1) printf 'corporate drain 1\r\ninsolvency info 1\r\ninsolvency preview 1\r\n' ;;
		2) printf 'insolvency info 1\r\nbank info 1\r\n' ;;
	esac
}
chain d 2
run probation runs/court.sav $((61 * TICKS_PER_DAY)) 1
expect probation "Bank: company 0: default" "company 1 did not default"
expect probation "Insolvency: company 0 restructuring proceedings opened" "the court did not open proceedings at company 1's default"
expect probation "Insolvency: company 0 restructuring settled" "the court did not settle company 1's claims"
expect probation "Debt: company 0 restructured loan made" "the court made no restructured loan"
! grep -a -q "Insolvency: company 0 liquidation opened" runs/probation.log || fail "company 1 was liquidated"
verify probation

echo "BANKING SCENARIO OK"
