#!/bin/sh
# Screenshot tour of the corporate layer's windows (docs/magnate/DEV_NOTES.md, "GUI recipes"): loads
# a savegame in the real, windowed game, and a start script runs the console command
# "corporate tour", which opens every window and order dialog in turn, takes a screenshot of each
# with the game's own screenshot facility and quits. A headless run cannot do this: its blitter
# draws nothing.
#
# Usage (Git Bash, from the repository root):  sh dev/gui_screens.sh [savegame] [out dir] [gui scale] [tour] [resolution]
#   savegame   default build/gui_scenario/gui.sav (sh dev/gui_scenario.sh makes it): the local,
#              human company 1 is listed, company 2 holds a stake in it and it holds a stake
#              in company 2, some AI companies may list, and one founder has retired.
#   out dir    default build/gui_screens; the PNGs end up in <out dir>/screenshot/, the console
#              output in <out dir>/tour_console.log.
#   gui scale  interface scale in percent (100 = upstream's reference size), default 100.
#   tour       "all" (default): every window; "banking": the Corporate menu and the banking windows
#              only (every tab and order dialog, the balance sheet, the finance window, a rival's view,
#              the credit advice), for the saves of dev/banking_scenario.sh; "deals": the windows of deals
#              between companies (the tender panel of each party and its orders, the Takeovers, loans and
#              auctions windows with their orders, the collateral tab, an outsider's and an insider's view,
#              the deal advice, a spectator's view), for the saves of dev/deal_scenario.sh.
#   resolution of the game window, default 1440,900; a 200 % interface wants a larger screen (2560,1440).
#
# The game window opens minimised, so it neither covers the desktop nor takes the keyboard; the
# game draws into its own buffer, and the screenshots are taken from there. About 20 seconds.
set -e

REPO=$(cd "$(dirname "$0")/.." && pwd)
EXE="$REPO/build/openttd.exe"
SAVE=${1:-"$REPO/build/gui_scenario/gui.sav"}
OUT=${2:-"$REPO/build/gui_screens"}
SCALE=${3:-100}
TOUR=${4:-all}
RESOLUTION=${5:-1440,900}

fail() { echo "GUI SCREENS FAILED: $*"; exit 1; }
[ -x "$EXE" ] || fail "$EXE not found; run dev/build.cmd first"
[ -f "$SAVE" ] || fail "no savegame $SAVE (sh dev/gui_scenario.sh makes one)"

rm -rf "$OUT"
mkdir -p "$OUT/scripts" "$OUT/save"
OUT=$(cd "$OUT" && pwd)
cp "$SAVE" "$OUT/save/tour.sav"
printf '[misc]\r\nresolution = %s\r\nfullscreen = false\r\ngui_scale = %s\r\nscreenshot_format = png\r\n[gui]\r\nautosave_on_exit = false\r\n' "$RESOLUTION" "$SCALE" > "$OUT/openttd.cfg"
# The tour runs in real time, also while a loaded game is still paused.
case "$TOUR" in
	banking|deals) TOUR_ARGS=" magnate_ $TOUR" ;;
	*) TOUR_ARGS="" ;;
esac
printf 'script tour_console.log\r\ncorporate tour%s\r\n' "$TOUR_ARGS" > "$OUT/scripts/game_start.scr"

cd "$OUT"
WIN_EXE=$(cygpath -w "$EXE")
WIN_OUT=$(cygpath -w "$OUT")
powershell.exe -NoProfile -Command "\$p = Start-Process -FilePath '$WIN_EXE' -ArgumentList '-g','save\\tour.sav','-c','$WIN_OUT\\openttd.cfg' -WorkingDirectory '$WIN_OUT' -WindowStyle Minimized -PassThru; if (-not \$p.WaitForExit(120000)) { \$p.Kill(); exit 2 }; exit \$p.ExitCode" || fail "the game did not finish the tour (an assertion waits in a message box; see $OUT/tour_console.log for the last step)"

COUNT=$(ls screenshot/*.png 2> /dev/null | wc -l)
[ "$COUNT" -gt 0 ] || fail "no screenshots in $OUT/screenshot"
echo "GUI SCREENS OK: $COUNT screenshots in $OUT/screenshot"
