#!/bin/sh
# Determinism and save/load continuity of the corporate layer (docs/magnate/DEV_NOTES.md,
# "Verification"). Prints DETERMINISM CHECK OK.
#
#   same seed   two new games with the same seed and the same AIs, played for START_YEARS years,
#               must end in identical states;
#   continuity  from the end of that game, playing CONT_TICKS ticks in one go must end exactly
#               where playing them with a save -> load in the middle (mid-day, mid-month) ends.
#
# The state compared is what every corporate subsystem prints at debug level 2 when a game is
# loaded (share registry, prices, valuations, dividend records, volumes, profit adjustments,
# fortunes, price histories, retired founders, directors, the climate, the ledgers, the banks'
# facilities, interest records and ratings, the debt market's bonds, loans, restructured loans,
# offers, liens and auctions, the insolvency court's records, the tender offers and the failed
# bidders waiting), plus every
# company's money, loan and value from the console command "companies". The finance directors
# trade throughout, so their decisions, the commands they execute in the game loop, the daily
# prices and the quarterly dividends are all covered; the banks charge every loan's interest daily
# accrued and review every rating quarterly. In the continuity runs a console script builds a stake in
# an AI company and launches two competing tender offers for it a month before the
# save -> load in the middle, so the offers are open across it and close after it: the market's daily
# reaction to them and the close's random draw are covered.
#
# Script AIs start from scratch after a load and so would make the continuity runs differ for a
# reason that has nothing to do with the game: those runs use a copy of the game without any AI
# scripts, where every AI company runs upstream's idle dummy AI while its vehicles keep earning
# and its finance director keeps acting. (Which AI a slot gets is drawn with the interactive
# random generator, so the AIs are named in the configuration.)
#
# Usage (Git Bash, from the repository root):  sh dev/determinism_check.sh [seed]
#   Needs build/openttd.exe with CluelessPlus, NoNoCAB and WrightAI in build/ai
#   (python dev/fetch_ais.py --dest build/ai CluelessPlus NoNoCAB WrightAI). About five minutes.
set -e

REPO=$(cd "$(dirname "$0")/.." && pwd)
EXE="$REPO/build/openttd.exe"
WORK="$REPO/build/determinism"
SEED=${1:-4242}
TICKS_PER_YEAR=27010
START_YEARS=6
CONT_TICKS=$((3 * TICKS_PER_YEAR))
HALF_TICKS=$((CONT_TICKS / 2 + 777))

fail() { echo "DETERMINISM CHECK FAILED: $*"; exit 1; }
[ -x "$EXE" ] || fail "$EXE not found; run dev/build.cmd first"
for ai in CluelessPlus NoNoCAB WrightAI; do
	ls "$REPO"/build/ai/$ai*.tar > /dev/null 2>&1 || fail "no $ai in build/ai (python dev/fetch_ais.py --dest build/ai CluelessPlus NoNoCAB WrightAI)"
done

rm -rf "$WORK"
mkdir -p "$WORK/rt" "$WORK/runs"
# The game without AI scripts: the binary with its language files and base set only.
cp "$EXE" "$WORK/rt/"
cp -r "$REPO/build/lang" "$REPO/build/baseset" "$WORK/rt/"
cd "$WORK"

printf '[gui]\r\nautosave_on_exit = true\r\n[difficulty]\r\nmax_no_competitors = 4\r\ncompetitors_interval = 1\r\n[game_creation]\r\nmap_x = 8\r\nmap_y = 8\r\n[ai_players]\r\nWrightAI = \r\nCluelessPlus = \r\nNoNoCAB = \r\nWrightAI = \r\n' > openttd.cfg

# offers_month <n>: the console commands of month n of the continuity runs' tender offers. The bidder is
# company 5, a company without an AI in this game (the player's), so it has no finance director and only
# these orders move its stake (a director could sell a stake below the 25 % a launch needs, or merge a
# target it controls). The target is company 1, whose director (an Opportunist) buys back shares only
# against a holder that could win control from the float, which company 5 cannot (the other personalities
# would buy the whole float back first). Company 5 gets the money, company 1 issues new shares (a float to
# buy from) and company 5 buys it for six months (about 30 %, the float that is left is bid for); in
# the eighteenth month, six weeks before the save -> load in the middle, company 5 bids for company 1 at the
# highest price allowed, financed by Meridian Capital against the shares it buys, and company 4 competes with
# its own cash by the smallest step (a rival needs no stake). The offers close two months later, after the
# save -> load. Before that, so that the banks and the instruments are in use across the load: company 5
# keeps buying (an issue of company 1 may dilute it), pledges part of its stake to Meridian Capital and
# borrows from it and from the Union (bank debt, a lien, collateral counted in a limit), and borrows from
# company 2 at its own request (a loan between companies, served monthly; company 5 has no director to repay
# it early); company 3 borrows all the Union and Meridian lend and its cash is drained every month from then
# on (arrears, its director's cures and sales, a filing or a default, the court).
offers_month() {
	case "$1" in
		1) printf 'corporate money 5 50000000\r\nstock issue 1 max\r\n' ;;
		2|3|4|5|6|7) printf 'stock buy 5 1 max\r\n' ;;
		8) printf 'stock buy 5 1 max\r\ndebt pledge 5 meridian 1 2000\r\nbank draw 5 meridian max\r\nbank draw 5 union max\r\ndebt loan ask 5 2 200000 base+300 36\r\ndebt loan accept 2 first\r\nbank info 5\r\ndebt info 5\r\n' ;;
		9|10|11) printf 'stock buy 5 1 max\r\n' ;;
		12) printf 'stock buy 5 1 max\r\nbank draw 3 union max\r\nbank draw 3 meridian max\r\ncorporate drain 3\r\n' ;;
		13|14|15|16|17) printf 'stock buy 5 1 max\r\ncorporate drain 3\r\n' ;;
		18) printf 'tender launch 5 1 max max none meridian max\r\ntender launch 4 1 min max none\r\ntender info\r\nstock info 1\r\nbank info 3\r\ninsolvency info 3\r\n' ;;
	esac
}

# run <name> <exe> <save to load, or -g for a new game> <ticks> <debug level> [offers]
run() {
	rm -rf save/autosave scripts
	mkdir -p scripts
	printf 'debug_level corporate=%s\r\n' "$5" > scripts/autoexec.scr
	printf 'script runs/%s.console.log\r\ncompanies\r\n' "$1" > scripts/game_start.scr
	if [ "$6" = "offers" ]; then
		for n in $(seq 1 18); do
			{
				offers_month "$n"
				if [ "$n" -lt 18 ]; then printf 'schedule on-next-calendar-month scripts/c%d.scr\r\n' $((n + 1)); fi
			} > "scripts/c$n.scr"
		done
		printf 'schedule on-next-calendar-month scripts/c1.scr\r\n' >> scripts/game_start.scr
	fi
	if [ "$3" = "-g" ]; then LOAD=""; else LOAD="$3"; fi
	"$2" -vnull:ticks="$4" -snull -mnull -g $LOAD -G "$SEED" -x -c "$WORK/openttd.cfg" 2> "runs/$1.log" || fail "run $1 exited with an error"
	[ -f save/autosave/exit.sav ] || fail "run $1 wrote no save"
	cp save/autosave/exit.sav "runs/$1.sav"
	! grep -a "inconsistent market\|inconsistent credit market\|inconsistent debt market\|inconsistent court\|inconsistent book\|failed after its quote\|upstream's loan command failed\|filing for restructuring failed" "runs/$1.log" || fail "run $1 broke an invariant or a command failed after its quote"
}

# dump <name> <save>: load the save without AIs and keep what the corporate layer and the console report.
dump() {
	run "$1" "$WORK/rt/openttd.exe" "$2" 1 2
	{
		grep -a "Stock loaded\|Director loaded\|Bank loaded\|Debt loaded\|Insolvency loaded\|Tender loaded\|Climate after load\|Ledger: company" "runs/$1.log" | sed 's/^\[[^]]*\] //'
		grep -a "Money:" "runs/$1.console.log" || true
	} > "runs/$1.txt"
	[ -s "runs/$1.txt" ] || fail "dump $1 is empty"
}

# Same seed twice, with real AIs.
run start1 "$EXE" -g $((START_YEARS * TICKS_PER_YEAR)) 1
run start2 "$EXE" -g $((START_YEARS * TICKS_PER_YEAR)) 1
grep -a "Director [0-9]* (" runs/start1.log > /dev/null || fail "the finance directors did nothing in the first game"
grep -a "IPO" runs/start1.log > /dev/null || fail "nobody listed in the first game"
dump same1 runs/start1.sav
dump same2 runs/start2.sav
cmp -s runs/same1.txt runs/same2.txt || { diff runs/same1.txt runs/same2.txt | head -20; fail "the same seed gave different games"; }
echo "same seed: identical after $START_YEARS years ($(grep -a -c "Director [0-9]* (" runs/start1.log) director actions, $(grep -a -c "Stock: company" runs/start1.log) exchange actions)"

# Continuity, without script AIs: in one go, and with a save -> load in the middle.
run whole "$WORK/rt/openttd.exe" runs/start1.sav $CONT_TICKS 1 offers
run part1 "$WORK/rt/openttd.exe" runs/start1.sav $HALF_TICKS 1 offers
run part2 "$WORK/rt/openttd.exe" runs/part1.sav $((CONT_TICKS - HALF_TICKS)) 1
grep -a "Director [0-9]* (" runs/whole.log > /dev/null || fail "the finance directors did nothing in the continuity run"
grep -a "Tender: company [0-9]* launches offer" runs/whole.log > /dev/null || fail "no tender offer was launched in the continuity run (see runs/whole.console.log)"
# The credit layer in use across the load (log ids start at 0): bank debt against a pledge, a loan between companies, arrears.
grep -a -q "Debt: company 4 pledges as lien" runs/part1.log || fail "company 5 pledged nothing before the load in the middle"
grep -a -q "Bank: company 4 Meridian Capital: draws" runs/part1.log || fail "company 5 borrowed nothing from Meridian Capital before the load in the middle"
grep -a -q "Debt: company 4 borrows loan" runs/part1.log || fail "company 5 borrowed nothing from company 2 before the load in the middle"
grep -a -q "Bank: company 2: arrears" runs/part1.log || fail "company 3 was never in arrears before the load in the middle"
echo "continuity: across the load $(grep -a -c "Debt: company 4 pays interest of loan" runs/part2.log) interest payments between companies, $(grep -a -c "Insolvency: company 2 " runs/whole.log) court events of company 3, $(grep -a -c "Bank: company 2: arrears" runs/whole.log) arrears"
# part2 launches nothing: an offer that closes in it was open across the save -> load.
grep -a "Tender: company [0-9]* offer succeeded\|Tender: company [0-9]* offer failed" runs/part2.log > /dev/null || fail "no tender offer was open across the load in the middle"
dump cont_whole runs/whole.sav
dump cont_parts runs/part2.sav
cmp -s runs/cont_whole.txt runs/cont_parts.txt || { diff runs/cont_whole.txt runs/cont_parts.txt | head -20; fail "a save -> load in the middle changed how the game continued"; }
echo "continuity: identical after $CONT_TICKS ticks ($(grep -a -c "Director [0-9]* (" runs/whole.log) director actions, $(grep -a -c "Stock: company" runs/whole.log) exchange actions), with or without a load after $HALF_TICKS"

echo "DETERMINISM CHECK OK"
