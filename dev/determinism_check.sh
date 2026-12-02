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
# offers, liens and auctions, the insolvency court's records), plus every
# company's money, loan and value from the console command "companies". The finance directors
# trade throughout, so their decisions, the commands they execute in the game loop, the daily
# prices and the quarterly dividends are all covered; the banks charge every loan's interest daily
# accrued and review every rating quarterly.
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

# run <name> <exe> <save to load, or -g for a new game> <ticks> <debug level>
run() {
	rm -rf save/autosave scripts
	mkdir -p scripts
	printf 'debug_level corporate=%s\r\n' "$5" > scripts/autoexec.scr
	printf 'script runs/%s.console.log\r\ncompanies\r\n' "$1" > scripts/game_start.scr
	if [ "$3" = "-g" ]; then LOAD=""; else LOAD="$3"; fi
	"$2" -vnull:ticks="$4" -snull -mnull -g $LOAD -G "$SEED" -x -c "$WORK/openttd.cfg" 2> "runs/$1.log" || fail "run $1 exited with an error"
	[ -f save/autosave/exit.sav ] || fail "run $1 wrote no save"
	cp save/autosave/exit.sav "runs/$1.sav"
	! grep -a "inconsistent market\|inconsistent credit market\|inconsistent debt market\|inconsistent court\|failed after its quote\|upstream's loan command failed\|filing for restructuring failed" "runs/$1.log" || fail "run $1 broke an invariant or a command failed after its quote"
}

# dump <name> <save>: load the save without AIs and keep what the corporate layer and the console report.
dump() {
	run "$1" "$WORK/rt/openttd.exe" "$2" 1 2
	{
		grep -a "Stock loaded\|Director loaded\|Bank loaded\|Debt loaded\|Insolvency loaded\|Climate after load\|Ledger: company" "runs/$1.log" | sed 's/^\[[^]]*\] //'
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
run whole "$WORK/rt/openttd.exe" runs/start1.sav $CONT_TICKS 1
run part1 "$WORK/rt/openttd.exe" runs/start1.sav $HALF_TICKS 1
run part2 "$WORK/rt/openttd.exe" runs/part1.sav $((CONT_TICKS - HALF_TICKS)) 1
grep -a "Director [0-9]* (" runs/whole.log > /dev/null || fail "the finance directors did nothing in the continuity run"
dump cont_whole runs/whole.sav
dump cont_parts runs/part2.sav
cmp -s runs/cont_whole.txt runs/cont_parts.txt || { diff runs/cont_whole.txt runs/cont_parts.txt | head -20; fail "a save -> load in the middle changed how the game continued"; }
echo "continuity: identical after $CONT_TICKS ticks ($(grep -a -c "Director [0-9]* (" runs/whole.log) director actions, $(grep -a -c "Stock: company" runs/whole.log) exchange actions), with or without a load after $HALF_TICKS"

echo "DETERMINISM CHECK OK"
