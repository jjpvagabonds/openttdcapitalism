#!/bin/sh
# A long headless game with real AIs, to judge how the AI companies live in the corporate economy
# (docs/magnate/DEV_NOTES.md, "Finance director", soaks). Writes the corporate debug log at level 1
# to build/soak/<name>/newgame.log; summarise one or many runs with
#   python dev/soak_summary.py build/soak/<name> [...]
#
# Usage (Git Bash, from the repository root):
#   sh dev/soak.sh <name> [seed] [years] [ais] [map] [aggression] [game dir]
#     seed        game seed                                  (default 4242)
#     years       years to play                              (default 45)
#     ais         AI companies: WrightAI, CluelessPlus and NoNoCAB in turn (default 8)
#     map         map_x = map_y: 8 is 256 x 256, 9 is 512 x 512 (default 9)
#     aggression  corporate.ai_finance_aggression: 0 passive, 1 normal, 2 aggressive (default 1)
#     game dir    a directory with openttd.exe, lang/, baseset/ and ai/ (default build/): to compare
#                 builds, or to keep a game running while build/ is rebuilt, copy them there first
#
# Several soaks may run at once (each has its own directory). A 45-year game with eight AIs on a
# 512 x 512 map takes about half an hour. Never leave one running: `taskkill //F //IM openttd.exe`
# stops every game, including other checks.
set -e

REPO=$(cd "$(dirname "$0")/.." && pwd)
NAME=${1:?usage: sh dev/soak.sh <name> [seed] [years] [ais] [map] [aggression] [game dir]}
SEED=${2:-4242}
YEARS=${3:-45}
AIS=${4:-8}
MAP=${5:-9}
AGGRESSION=${6:-1}
GAME=${7:-$REPO/build}
WORK="$REPO/build/soak/$NAME"
TICKS_PER_YEAR=27010

fail() { echo "SOAK FAILED ($NAME): $*"; exit 1; }
[ -x "$GAME/openttd.exe" ] || fail "$GAME/openttd.exe not found"
for ai in CluelessPlus NoNoCAB WrightAI; do
	ls "$GAME"/ai/$ai*.tar > /dev/null 2>&1 || fail "no $ai in $GAME/ai (python dev/fetch_ais.py --dest build/ai CluelessPlus NoNoCAB WrightAI)"
done

rm -rf "$WORK"
mkdir -p "$WORK/scripts"
cd "$WORK"

# Which AI a slot gets is drawn with the interactive random generator: name them, so a seed gives one game.
players=""
i=0
while [ $i -lt "$AIS" ]; do
	case $((i % 3)) in
		0) players="${players}WrightAI = \r\n" ;;
		1) players="${players}CluelessPlus = \r\n" ;;
		2) players="${players}NoNoCAB = \r\n" ;;
	esac
	i=$((i + 1))
done
printf "[gui]\r\nautosave_on_exit = true\r\n[difficulty]\r\nmax_no_competitors = %d\r\ncompetitors_interval = 1\r\n[game_creation]\r\nmap_x = %d\r\nmap_y = %d\r\n[corporate]\r\nai_finance_aggression = %d\r\n[ai_players]\r\n$players" \
	"$AIS" "$MAP" "$MAP" "$AGGRESSION" > openttd.cfg
printf 'debug_level corporate=1\r\n' > scripts/autoexec.scr
printf 'seed %s\nyears %s\nais %s\nmap %s\naggression %s\ngame %s\n' "$SEED" "$YEARS" "$AIS" "$MAP" "$AGGRESSION" "$GAME" > soak.txt

"$GAME/openttd.exe" -vnull:ticks=$((YEARS * TICKS_PER_YEAR)) -snull -mnull -g -G "$SEED" -x -c "$WORK/openttd.cfg" 2> newgame.log || fail "the game exited with an error, see $WORK/newgame.log"
! grep -a "inconsistent market\|inconsistent credit market\|inconsistent debt market\|inconsistent court\|inconsistent book\|failed after its quote\|upstream's loan command failed" newgame.log || fail "an invariant broke or a command failed after its quote"
echo "SOAK OK ($NAME)"
