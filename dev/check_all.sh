#!/bin/sh
# Every check of the corporate layer, in the right order, with one verdict (docs/magnate/DEV_NOTES.md,
# "Verification"). Prints CHECK ALL OK, or CHECK ALL FAILED and the steps that failed.
#
#   build        dev/build.cmd openttd openttd_test (skipped with --no-build)
#   unit         build/openttd_test.exe (every test, upstream's too)
#   smoke        dev/smoke.cmd 5
#   scenarios    stock -> gui -> banking -> deal (each needs the save of the one before), bank, debt,
#                insolvency, tender, determinism
#   gui_crash    dev/gui_crash_test.sh, once the deal and insolvency saves exist
#   multiplayer  dev/multiplayer_check.sh, once the GUI and tender scenarios' saves exist
#
# Independent steps run at the same time (each script works in its own build/<name> directory and runs
# its own games); a chain stops at its first failure and whatever depends on it is skipped. Every step
# has a time limit (a failed assertion opens a message box and the process then waits for ever: see
# "Traps"). On the way out, also when interrupted, every openttd.exe and openttd_test.exe this run
# started from this worktree's build directory is stopped: nothing is left behind, and games of other
# worktrees or of the user are never touched. The screenshot tour (dev/gui_screens.sh) is not part of it:
# it shows the game's window and its pictures need a human (or an agent) to look at them.
#
# Usage (Git Bash, from the repository root):  sh dev/check_all.sh [--no-build] [--no-multiplayer]
#   --no-build        use the binaries in build/ as they are
#   --no-multiplayer  leave out the longest step (about ten minutes)
# Logs: build/check_all/<step>.log; the summary: build/check_all/summary.txt.
set -u

REPO=$(cd "$(dirname "$0")/.." && pwd)
OUT="$REPO/build/check_all"
BUILD=1
MULTIPLAYER=1
for arg in "$@"; do
	case "$arg" in
		--no-build) BUILD=0 ;;
		--no-multiplayer) MULTIPLAYER=0 ;;
		*) echo "usage: sh dev/check_all.sh [--no-build] [--no-multiplayer]"; exit 2 ;;
	esac
done

rm -rf "$OUT"
mkdir -p "$OUT"
cd "$REPO"
START_EPOCH=$(date +%s)
# Processes of this run are told apart from others by their start time and their path.
START_STAMP=$(powershell.exe -NoProfile -Command "(Get-Date).AddSeconds(-2).ToString('o')" | tr -d '\r')
REPO_WIN=$(cygpath -w "$REPO")

cat > "$OUT/stop_processes.ps1" <<'EOF'
param([string]$Since, [string]$Under)
$since = [datetime]::Parse($Since)
Get-CimInstance Win32_Process -Filter "Name='openttd.exe' OR Name='openttd_test.exe'" |
	Where-Object { $_.ExecutablePath -and $_.ExecutablePath.StartsWith($Under, [StringComparison]::OrdinalIgnoreCase) -and $_.CreationDate -ge $since } |
	ForEach-Object { Write-Output "stopping $($_.Name) $($_.ProcessId)"; Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
EOF

# Stop every game this run started; also called when the run is interrupted.
stop_processes() {
	powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$(cygpath -w "$OUT/stop_processes.ps1")" -Since "$START_STAMP" -Under "$REPO_WIN\\build\\" 2> /dev/null | tr -d '\r' >> "$OUT/stopped.txt"
}
on_exit() {
	trap - EXIT INT TERM
	stop_processes
	# Background chains that are still waiting are ended too.
	jobs -p | xargs -r kill 2> /dev/null
}
trap on_exit EXIT
trap 'echo "interrupted"; exit 130' INT TERM

# Run one step: its log, its time limit, its verdict (<step>.ok or <step>.fail with the duration).
#   run_step <name> <seconds> <command...>
run_step() {
	name=$1; limit=$2; shift 2
	started=$(date +%s)
	echo "[$(date +%H:%M:%S)] start $name"
	timeout --kill-after=10 "$limit" "$@" > "$OUT/$name.log" 2>&1
	rc=$?
	took=$(( $(date +%s) - started ))
	if [ $rc -eq 0 ]; then
		echo "$took" > "$OUT/$name.ok"
		echo "[$(date +%H:%M:%S)] ok    $name (${took}s)"
	else
		[ $rc -eq 124 ] && echo "TIME LIMIT of ${limit}s reached" >> "$OUT/$name.log"
		echo "$took exit $rc" > "$OUT/$name.fail"
		echo "[$(date +%H:%M:%S)] FAIL  $name (${took}s, exit $rc, see build/check_all/$name.log)"
	fi
	return $rc
}

# Mark a step that never ran because what it needs failed.
skip_step() {
	echo "0 skipped: $2" > "$OUT/$1.fail"
	echo "[$(date +%H:%M:%S)] SKIP  $1 ($2)"
}

# Wait until each named step has a verdict (at most an hour); fail (return 1) if any of them failed.
wait_for() {
	waited=0
	for dep in "$@"; do
		while [ ! -e "$OUT/$dep.ok" ] && [ ! -e "$OUT/$dep.fail" ] && [ $waited -lt 3600 ]; do sleep 5; waited=$((waited + 5)); done
		[ -e "$OUT/$dep.ok" ] || return 1
	done
	return 0
}

# A scenario that plays script AIs needs WrightAI in its work directory (from build/ai, no download).
provide_ai() {
	mkdir -p "$REPO/build/$1/ai"
	ls "$REPO"/build/$1/ai/WrightAI*.tar > /dev/null 2>&1 || cp "$REPO"/build/ai/WrightAI*.tar "$REPO/build/$1/ai/"
}

if [ $BUILD -eq 1 ]; then
	run_step build 3600 cmd.exe //c "dev\\build.cmd openttd openttd_test" || { echo "CHECK ALL FAILED: the build"; exit 1; }
	if grep -q "warning C" "$OUT/build.log"; then echo "note: the build printed warnings (build/check_all/build.log)"; fi
fi
[ -x "$REPO/build/openttd.exe" ] && [ -x "$REPO/build/openttd_test.exe" ] || { echo "CHECK ALL FAILED: no binaries in build/"; exit 1; }
ls "$REPO"/build/ai/WrightAI*.tar "$REPO"/build/ai/CluelessPlus*.tar "$REPO"/build/ai/NoNoCAB*.tar > /dev/null 2>&1 ||
	{ echo "CHECK ALL FAILED: AIs missing in build/ai (python dev/fetch_ais.py --dest build/ai CluelessPlus NoNoCAB WrightAI)"; exit 1; }
for scenario in stock_scenario bank_scenario debt_scenario insolvency_scenario tender_scenario; do provide_ai $scenario; done

# Wave 1: everything that needs nothing but the binaries; the GUI chain builds its saves one after another.
( run_step unit 900 "$REPO/build/openttd_test.exe" ) &
( run_step smoke 900 cmd.exe //c "dev\\smoke.cmd 5" ) &
( after="an earlier step of its chain failed"
	run_step stock_scenario 1200 sh dev/stock_scenario.sh || { skip_step gui_scenario "$after"; skip_step banking_scenario "$after"; skip_step deal_scenario "$after"; exit 1; }
	run_step gui_scenario 600 sh dev/gui_scenario.sh || { skip_step banking_scenario "$after"; skip_step deal_scenario "$after"; exit 1; }
	run_step banking_scenario 900 sh dev/banking_scenario.sh || { skip_step deal_scenario "$after"; exit 1; }
	run_step deal_scenario 900 sh dev/deal_scenario.sh ) &
( run_step bank_scenario 900 sh dev/bank_scenario.sh ) &
( run_step debt_scenario 900 sh dev/debt_scenario.sh ) &
( run_step insolvency_scenario 1200 sh dev/insolvency_scenario.sh ) &
( run_step tender_scenario 1200 sh dev/tender_scenario.sh ) &
( run_step determinism_check 1500 sh dev/determinism_check.sh ) &

# Wave 2: as soon as their saves exist.
( if wait_for deal_scenario insolvency_scenario; then run_step gui_crash_test 1800 sh dev/gui_crash_test.sh; else skip_step gui_crash_test "a scenario it needs failed"; fi ) &
if [ $MULTIPLAYER -eq 1 ]; then
	( if wait_for gui_scenario tender_scenario; then run_step multiplayer_check 2400 sh dev/multiplayer_check.sh; else skip_step multiplayer_check "a scenario it needs failed"; fi ) &
fi
wait

STEPS="unit smoke stock_scenario gui_scenario banking_scenario deal_scenario bank_scenario debt_scenario insolvency_scenario tender_scenario determinism_check gui_crash_test"
[ $MULTIPLAYER -eq 1 ] && STEPS="$STEPS multiplayer_check"
[ $BUILD -eq 1 ] && STEPS="build $STEPS"
failed=""
{
	printf '%-20s %-8s %s\n' step verdict seconds
	for step in $STEPS; do
		if [ -e "$OUT/$step.ok" ]; then
			printf '%-20s %-8s %s\n' "$step" ok "$(cat "$OUT/$step.ok")"
		else
			printf '%-20s %-8s %s\n' "$step" FAILED "$(cat "$OUT/$step.fail" 2> /dev/null || echo 'no verdict')"
		fi
	done
	printf '%-20s %-8s %s\n' total "" "$(( $(date +%s) - START_EPOCH ))"
} > "$OUT/summary.txt"
cat "$OUT/summary.txt"
for step in $STEPS; do [ -e "$OUT/$step.ok" ] || failed="$failed $step"; done
if [ -z "$failed" ]; then
	echo "CHECK ALL OK"
	exit 0
fi
echo "CHECK ALL FAILED:$failed"
exit 1
