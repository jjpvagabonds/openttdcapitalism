#!/bin/sh
# Multiplayer check of the corporate layer (docs/magnate/DEV_NOTES.md, "Multiplayer check"): a
# dedicated server and a client on this machine play a network game, and the client must stay in
# step with the server to the end. Prints MULTIPLAYER CHECK OK.
#
#   directors  a new game with four script AIs (CluelessPlus, NoNoCAB, WrightAI) whose finance
#              directors run in the game loop of the server and of the client, while the AIs'
#              construction commands come over the network; the client plays a company of its
#              own, which buys and sells shares through the network from scheduled console scripts,
#              tries a dividend the exchange refuses (it has no profits), and borrows from and repays
#              the Crown Savings Bank (upstream's loan) through the banks' command.
#   human      the GUI scenario's savegame (a listed human company with a rival on its register);
#              the client joins with the map the server loaded (made by an older build, the save is
#              migrated on the server's load and the client gets the migrated state); the server
#              moves the client into the listed company, which posts its capital actions (dividend,
#              issue, buyback, injection), trades, and borrows from and repays all three banks.
#   Both phases also drive the debt instruments: pledges of shares to Meridian Capital and their
#   release, loans offered to AI companies (whose directors decline them), and in the second phase a
#   bond issued and redeemed.
#   restructure  the tender scenario's last save, after a single-player preparation in which the player's
#              company (rated BB, rich, about 27 % of company 5) pledges its holding and borrows all Union
#              Commercial and Meridian Capital lend; the client plays it: it launches a tender offer for
#              company 5 that closes, then gives away what its cash holds beyond its debts and spends
#              the rest on shares it pledges to Meridian Capital: arrears, the default, restructuring
#              proceedings (the court's stay) and their settlement.
#   liquidate  the same company after a longer preparation (it filed, was restructured, waited out its
#              probation and borrowed again): it spends its cash the same way, and since it was restructured less
#              than a decade ago its default is liquidation: the sale, the auctions, its end; the client
#              watches the rest.
#
# The verdict uses upstream's desync debugging (docs/debugging_desyncs.md): both processes run at
# desync debug level 1 and write their commands-out.log. Upstream's client compares the random
# generator with the server's every sync frame and disconnects on a desync (sync_err in its log);
# the corporate layer adds a digest of its whole state, written by every process once per economy
# day (CorporateOnStateGameLoopEnd()), so a difference that leaves the random generator alone (a
# trade with other terms, another valuation) shows too. The check passes when the client played to
# the server's last day without a sync error and every day both logged has the same digest.
# MP_DESYNC_LEVEL=2 also logs the full state on the first day of every month, to find a difference.
#
# The server is bound to 127.0.0.1 only (TCP and UDP) and is a "local" game (server_game_type), so it
# registers with no game coordinator, uses no relay and is visible nowhere; neither process takes
# part in the survey or contacts the content service. Loopback-only sockets do not trigger the
# firewall's permission prompt. The dedicated server opens a console window of its own (upstream
# allocates one on Windows); it is started hidden and closes when the server quits. The client runs
# headless. The check ends by itself with a verdict on every path: the server quits after its last
# month; a deadline (MP_TIMEOUT, wall-clock time, so a system sleep counts) bounds every wait; a trap
# stops what the script started on any exit, Ctrl-C and termination included; a watchdog process
# (dev/multiplayer_process.ps1 -Watch) stops the games should the script be killed outright, and
# stops the script itself should it hang past the deadline. At the end no game of the check may run.
#
# Usage (Git Bash, from the repository root):  sh dev/multiplayer_check.sh [seed]
#   Needs build/openttd.exe, CluelessPlus, NoNoCAB and WrightAI in build/ai,
#   build/gui_scenario/gui.sav (sh dev/stock_scenario.sh && sh dev/gui_scenario.sh) and
#   build/tender_scenario/runs/merger.sav (sh dev/tender_scenario.sh).
#   MP_YEARS (default 4; the second phase plays at most 2, the court's phases 2 each), MP_SPEED (game
#   speed of the server in percent, default 2000; the client follows its frames), MP_PORT (default
#   3999), MP_TIMEOUT (seconds for the whole check, default 420 + 90 per year). About 6 minutes.
set -e

REPO=$(cd "$(dirname "$0")/.." && pwd)
EXE="$REPO/build/openttd.exe"
WORK="$REPO/build/multiplayer"
SAVE="$REPO/build/gui_scenario/gui.sav"
COURT_SAVE="$REPO/build/tender_scenario/runs/merger.sav"
SEED=${1:-4242}
YEARS=${MP_YEARS:-4}
SPEED=${MP_SPEED:-2000}
PORT=${MP_PORT:-3999}
LEVEL=${MP_DESYNC_LEVEL:-1}
# More debug output of the client in its client.log, e.g. MP_CLIENT_DEBUG=net=7. It is set from the
# client's autoexec.scr: "-d" on the command line would open a console window on Windows.
CLIENT_DEBUG=${MP_CLIENT_DEBUG:-corporate=1}
# Seconds the whole check may take, measured on the clock: a system sleep counts, and a check
# suspended for longer fails when the machine wakes up.
TIMEOUT=${MP_TIMEOUT:-$((420 + 90 * YEARS))}
DEADLINE=$(($(date +%s) + TIMEOUT))

SERVER_PID=""
CLIENT_PID=""
PID_FILE="$WORK/processes"
HELPER=$(cygpath -w "$REPO/dev/multiplayer_process.ps1")

fail() { echo "MULTIPLAYER CHECK FAILED: $*"; exit 1; }

# check_deadline: fail once the check has run out of time.
check_deadline() { [ "$(date +%s)" -lt "$DEADLINE" ] || fail "not done within $TIMEOUT seconds (MP_TIMEOUT)"; }

# is_running <pid>
is_running() { tasklist //FI "PID eq $1" //NH 2> /dev/null | grep -q " $1 "; }

# find_games <text>: the ids of the openttd.exe processes whose command line contains the text.
find_games() { powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$HELPER" -Find -Match "$1" | tr -d '\r'; }

# remember_processes: the processes the watchdog stops should this script be killed.
remember_processes() { printf '%s\n%s\n' "$SERVER_PID" "$CLIENT_PID" > "$PID_FILE"; }

# Stop whatever this script started; runs on every exit.
cleanup() {
	if [ -n "$CLIENT_PID" ]; then taskkill //F //PID "$CLIENT_PID" > /dev/null 2>&1 || true; fi
	if [ -n "$SERVER_PID" ]; then taskkill //F //PID "$SERVER_PID" > /dev/null 2>&1 || true; fi
	CLIENT_PID=""
	SERVER_PID=""
	if [ -d "$WORK" ]; then remember_processes; fi
}
trap cleanup EXIT
trap 'echo "MULTIPLAYER CHECK FAILED: interrupted (hang-up)"; exit 129' HUP
trap 'echo "MULTIPLAYER CHECK FAILED: interrupted"; exit 130' INT
trap 'echo "MULTIPLAYER CHECK FAILED: terminated"; exit 143' TERM

[ -x "$EXE" ] || fail "$EXE not found; run dev/build.cmd first"
for ai in CluelessPlus NoNoCAB WrightAI; do
	ls "$REPO"/build/ai/$ai*.tar > /dev/null 2>&1 || fail "no $ai in build/ai (python dev/fetch_ais.py --dest build/ai CluelessPlus NoNoCAB WrightAI)"
done
[ -f "$SAVE" ] || fail "no $SAVE (sh dev/stock_scenario.sh && sh dev/gui_scenario.sh)"
[ -f "$COURT_SAVE" ] || fail "no $COURT_SAVE (sh dev/tender_scenario.sh)"
# Another process listening on the port would take the client: refuse instead of joining a stranger.
if netstat -an 2> /dev/null | grep -q "127.0.0.1:$PORT .*LISTENING"; then fail "port $PORT is in use; set MP_PORT"; fi

WIN_EXE=$(cygpath -w "$EXE")
mkdir -p "$WORK"
remember_processes
rm -f "$WORK/watchdog.log"
# The watchdog: a process of its own, so it outlives this shell; it ends with it.
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$HELPER" -Watch -ShellPid "$(cat /proc/$$/winpid)" -PidFile "$(cygpath -w "$PID_FILE")" -Match multiplayer -TimeoutSeconds $((TIMEOUT + 60)) -Log "$(cygpath -w "$WORK/watchdog.log")" > /dev/null 2>&1 &

# write_config <file> <more [gui] lines> <more [network] lines> <more sections>: the configuration of
# either process: no network service beyond this machine, no autosaves, patient time-outs. The court
# phases' client posts some eighty commands at the start of a month (halving gifts and purchases, each
# executed or refused by the server): upstream's default of 16 queued commands would drop it as a flood
# ("was sending too many commands"), hence max_commands_in_queue.
write_config() {
	printf "[gui]\r\nautosave_interval = 0\r\nautosave_on_exit = false\r\nautosave_on_network_disconnect = false\r\n%b[network]\r\nserver_game_type = local\r\nuse_relay_service = never\r\nparticipate_survey = no\r\nmax_lag_time = 5000\r\nmax_join_time = 5000\r\nmax_download_time = 5000\r\nmax_init_time = 5000\r\nmax_commands_in_queue = 256\r\n%b%b" "$2" "$3" "$4" > "$1"
}

# start_server <dir> <arguments for loading: "-g" for a new game, or the savegame>
start_server() {
	WIN_DIR=$(cygpath -w "$1")
	if [ "$2" = "-g" ]; then LOAD="'-g','-G','$SEED'"; else LOAD="'-g','$(cygpath -w "$2")'"; fi
	SERVER_PID=$(powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "& '$HELPER' -Start -Exe '$WIN_EXE' -Dir '$WIN_DIR' -Arguments '-D','127.0.0.1:$PORT',$LOAD,'-x','-c','$WIN_DIR\\openttd.cfg'" | tr -d '\r')
	[ -n "$SERVER_PID" ] || fail "the server did not start"
	remember_processes
}

# wait_listening: until the server accepts connections on the port.
wait_listening() {
	for i in $(seq 1 120); do
		if netstat -an 2> /dev/null | grep -q "127.0.0.1:$PORT .*LISTENING"; then return 0; fi
		is_running "$SERVER_PID" || fail "the server quit before it listened"
		check_deadline
		sleep 1
	done
	fail "the server did not listen on 127.0.0.1:$PORT"
}

# check_loopback_only <pid> <who>: the process listens (TCP) or receives (UDP) on 127.0.0.1 only.
check_loopback_only() {
	SOCKETS=$(netstat -ano 2> /dev/null | tr -d '\r' | awk -v pid="$1" '$NF == pid && ($1 == "UDP" || $4 == "LISTENING") { print $1, $2 }')
	if echo "$SOCKETS" | grep -v "^$" | grep -v " 127\.0\.0\.1:" | grep -q .; then
		echo "$SOCKETS"
		fail "the $2 listens on an address other than 127.0.0.1"
	fi
}

# start_client <dir> <company to join: 1-based number, 254 for a new company, 255 as a spectator>
start_client() {
	(cd "$1" && exec "$EXE" -vnull:ticks=2000000000 -snull -mnull -n "127.0.0.1:$PORT#$2" -x -c "$1/openttd.cfg" 2> client.log) &
	# The client's process is known by its configuration file, which no other process uses.
	for i in $(seq 1 20); do
		CLIENT_PID=$(find_games "$(cygpath -m "$1")/openttd.cfg" | head -1)
		if [ -n "$CLIENT_PID" ]; then break; fi
		sleep 1
	done
	[ -n "$CLIENT_PID" ] || fail "the client did not start"
	remember_processes
}

# wait_server: until the server quits by itself (its scripts quit after the last month).
wait_server() {
	while is_running "$SERVER_PID"; do
		check_deadline
		sleep 2
	done
	SERVER_PID=""
}

# digest <commands-out.log>: "date hash" of every corporate state digest line.
digest() {
	grep -a "corporate state" "$1" | sed 's/.*msg: \([0-9a-f]*\); [0-9a-f]*; corporate state \([0-9a-f]*\).*/\1 \2/' | sort -u
}

# verdict <phase dir> <name>: compare the client with the server.
verdict() {
	S="$1/server/save/autosave/commands-out.log"
	C="$1/client/save/autosave/commands-out.log"
	[ -f "$S" ] || fail "$2: the server wrote no desync log"
	[ -f "$C" ] || fail "$2: the client wrote no desync log (it never joined?)"
	! grep -a "sync_err" "$C" || fail "$2: the client desynced (upstream's check), see $C"
	! grep -a "Sync error detected\|desync" "$1/client/client.log" || fail "$2: the client reported a desync, see $1/client/client.log"
	digest "$S" > "$1/server.digest"
	digest "$C" > "$1/client.digest"
	SERVER_DAYS=$(wc -l < "$1/server.digest")
	CLIENT_DAYS=$(wc -l < "$1/client.digest")
	[ "$CLIENT_DAYS" -gt 0 ] || fail "$2: the client logged no corporate state"
	# Every day the client logged must be logged by the server with the same digest.
	join "$1/client.digest" "$1/server.digest" > "$1/both.digest" || true
	SAME=$(awk '$2 == $3' "$1/both.digest" | wc -l)
	DIFFERENT=$(awk '$2 != $3' "$1/both.digest" | wc -l)
	if [ "$DIFFERENT" -gt 0 ]; then
		FIRST=$(awk '$2 != $3 { print $1; exit }' "$1/both.digest")
		fail "$2: the corporate state differs from day $FIRST on ($DIFFERENT of $((SAME + DIFFERENT)) days); rerun with MP_DESYNC_LEVEL=2 and compare the 'corporate' lines of both commands-out.log"
	fi
	# The client played to the end: it logged every day the server logged since it joined, up to the last.
	SERVER_LAST=$(tail -1 "$1/server.digest" | cut -d' ' -f1)
	CLIENT_LAST=$(tail -1 "$1/client.digest" | cut -d' ' -f1)
	[ "$CLIENT_LAST" = "$SERVER_LAST" ] || fail "$2: the client stopped at day $CLIENT_LAST, the server played to day $SERVER_LAST"
	[ "$SAME" -eq "$CLIENT_DAYS" ] || fail "$2: $((CLIENT_DAYS - SAME)) days of the client are missing from the server's log"
	echo "$2: the client stayed in step for $SAME days ($SERVER_DAYS days on the server), every corporate digest identical"
}

# write_month_chain <scripts dir> <months> <last script's extra command>: a chain of monthly scripts that ends with a command.
write_month_chain() {
	for month in $(seq 1 $(($2 - 1))); do
		printf 'schedule on-next-calendar-month scripts/m%d.scr\r\n' $((month + 1)) > "$1/m$month.scr"
	done
	printf '%b' "$3" > "$1/m$2.scr"
}

# prepare_phase <name> <client commands each month> <server commands once the client is in>
prepare_phase() {
	P="$WORK/$1"
	rm -rf "$P"
	mkdir -p "$P/server/scripts" "$P/server/ai" "$P/client/scripts"
	cp "$REPO"/build/ai/*.tar "$P/server/ai/"
	# The dedicated server's console is a window of its own (hidden): keep a copy of what it prints.
	printf 'script server_console.log\r\ndebug_level desync=%s\r\n' "$LEVEL" > "$P/server/scripts/autoexec.scr"
	printf 'debug_level desync=%s\r\ndebug_level corporate=1\r\ndebug_level %s\r\n' "$LEVEL" "$CLIENT_DEBUG" > "$P/client/scripts/autoexec.scr"
	# The game runs only once the client has joined, then at speed; after the last month the server quits.
	printf 'unpause\r\ncorporate speed %s\r\n%b' "$SPEED" "$3" > "$P/server/scripts/on_server_connect.scr"
	write_month_chain "$P/server/scripts" $((YEARS * 12)) 'quit\r\n'
	# The client's console script, every month once it is connected.
	printf 'script client_console.log\r\nschedule on-next-calendar-month scripts/client_month.scr\r\n' > "$P/client/scripts/on_client.scr"
	# Closing and reopening the log every month writes it out: the client is stopped, not quit.
	printf "%b" "${2}script\r\nscript client_console.log\r\nschedule on-next-calendar-month scripts/client_month.scr\r\n" > "$P/client/scripts/client_month.scr"
	write_config "$P/client/openttd.cfg" "" "client_name = Magnate check client\r\n" ""
}

# run_phase <name> <server load argument> <client company>
run_phase() {
	P="$WORK/$1"
	start_server "$P/server" "$2"
	wait_listening
	check_loopback_only "$SERVER_PID" server
	start_client "$P/client" "$3"
	sleep 5
	if [ -n "$CLIENT_PID" ]; then check_loopback_only "$CLIENT_PID" client; fi
	wait_server
	# Let the client notice the server is gone, then stop it.
	sleep 3
	if [ -n "$CLIENT_PID" ]; then taskkill //F //PID "$CLIENT_PID" > /dev/null 2>&1 || true; fi
	CLIENT_PID=""
}

echo "multiplayer check: seed $SEED, $YEARS years at speed ${SPEED}% (0: as fast as it goes), port $PORT (127.0.0.1 only), desync level $LEVEL"

# Phase 1: AI companies with finance directors, a client company trading through the network.
BUYS=""
for company in 1 2 3 4 5 6; do BUYS="${BUYS}stock buy me $company 300\r\nstock sell me $company 100\r\n"; done
# Debt instruments: pledges of shares (of whichever AI companies listed) to Meridian Capital and their
# release, a loan offered to an AI company (the client's own company is company 1), whose finance
# director declines it at its next review, and the open auctions.
DEBTS="debt pledge me meridian 2 50\r\ndebt pledge me meridian 3 50\r\ndebt release me first\r\ndebt release me first\r\ndebt loan offer me 2 20000 base+200 12\r\ndebt auctions me\r\n"
prepare_phase directors "stock info\r\nstock dividend me 0.10\r\nstock inject me 1000\r\n${BUYS}bank draw me crown 20000\r\nbank repay me crown 10000\r\n${DEBTS}" ""
write_config "$WORK/directors/server/openttd.cfg" "pause_on_newgame = true\r\n" "server_name = Magnate multiplayer check\r\n" "[difficulty]\r\nmax_no_competitors = 4\r\ncompetitors_interval = 0\r\n[game_creation]\r\nmap_x = 8\r\nmap_y = 8\r\n[ai_players]\r\nWrightAI = \r\nCluelessPlus = \r\nNoNoCAB = \r\nWrightAI = \r\n"
printf 'schedule on-next-calendar-month scripts/m1.scr\r\n' > "$WORK/directors/server/scripts/game_start.scr"
# 254: join as a new company.
run_phase directors -g 254
verdict "$WORK/directors" directors
DIRECTOR_ACTIONS=$(grep -a -c "Director [0-9]* (" "$WORK/directors/client/client.log" || true)
LISTINGS=$(grep -a -c "IPO" "$WORK/directors/client/client.log" || true)
SENT=$(grep -a -c "Command sent to the server" "$WORK/directors/client/client_console.log" || true)
[ "$DIRECTOR_ACTIONS" -gt 0 ] || fail "directors: the finance directors did nothing"
[ "$LISTINGS" -gt 0 ] || fail "directors: nobody listed"
grep -a -q "not covered\|Refused: dividend not covered" "$WORK/directors/client/client_console.log" || fail "directors: the client's dividend was not refused for want of profits"
BANK_DIRECTORS=$(grep -a -c "Bank: company [0-9]* Crown Savings Bank: draws" "$WORK/directors/client/client.log" || true)
[ "$BANK_DIRECTORS" -gt 0 ] || fail "directors: the client's company did not borrow from the Crown Savings Bank through the network"
echo "directors: $DIRECTOR_ACTIONS director actions, $LISTINGS listings, $SENT commands of the client's company sent, $BANK_DIRECTORS bank draws"
DEBT_DIRECTORS=$(grep -a -c "Debt: company [0-9]* offers a loan\|Debt: company [0-9]* declines offer\|Debt: company [0-9]* pledges as lien" "$WORK/directors/client/client.log" || true)
[ "$DEBT_DIRECTORS" -gt 0 ] || fail "directors: no debt command of the client's company was executed"
echo "directors: $DEBT_DIRECTORS offers, declines and pledges of debt instruments"

# Phase 2: the client plays the GUI scenario's listed human company: capital actions through the network.
YEARS_SAVED=$YEARS
YEARS=$(( YEARS > 2 ? 2 : YEARS ))
# Upstream lets a client into a company only when the company's allow list has the client's key, and
# a company founded in single player has an empty list: the client joins as a spectator and the
# server moves it into company 1 (the first client is client #2). The savegame's directors were off
# (the GUI scenario's script acted for the companies): they are switched on once the client is in.
prepare_phase human "stock info me\r\nstock dividend me 0.05\r\nstock issue me max\r\nstock buyback me max\r\nstock inject me 1000\r\nstock buy me 2 max\r\nstock sell me 2 100\r\nbank draw me union 30000\r\nbank draw me meridian 20000\r\nbank repay me union 10000\r\nbank repay me meridian 10000\r\nbank draw me crown 10000\r\nbank repay me crown 10000\r\ndebt bond issue me 5 50000\r\ndebt bond redeem me first\r\ndebt pledge me meridian 2 max\r\ndebt release me first\r\ndebt loan offer me 2 50000 base+200 12\r\ndebt info me\r\n" "move 2 1\r\nsetting corporate.finance_director true\r\n"
YEARS=$YEARS_SAVED
write_config "$WORK/human/server/openttd.cfg" "" "server_name = Magnate multiplayer check\r\n" ""
# A loaded game runs at once: pause it until the client has joined.
printf 'pause\r\nschedule on-next-calendar-month scripts/m1.scr\r\n' > "$WORK/human/server/scripts/game_start.scr"
run_phase human "$SAVE" 255
verdict "$WORK/human" human
grep -a "Magnate check client has joined " "$WORK/human/server/server_console.log" | grep -a -q -v "has joined the game" || fail "human: the client was not moved into company 1"
SENT=$(grep -a -c "Command sent to the server" "$WORK/human/client/client_console.log" || true)
EXECUTED=$(grep -a -c "Stock: company 0 " "$WORK/human/client/client.log" || true)
[ "$SENT" -gt 0 ] || fail "human: the client sent no stock command"
[ "$EXECUTED" -gt 0 ] || fail "human: no stock command of the human company was executed"
BANK_HUMAN=$(grep -a -c "Bank: company 0 [A-Za-z ]*: draws\|Bank: company 0 [A-Za-z ]*: repays" "$WORK/human/client/client.log" || true)
[ "$BANK_HUMAN" -gt 0 ] || fail "human: no bank command of the human company was executed"
echo "human: $SENT commands of the listed human company sent, $EXECUTED executed by the exchange, $BANK_HUMAN by the banks"
DEBT_HUMAN=$(grep -a -c "Debt: company 0 " "$WORK/human/client/client.log" || true)
[ "$DEBT_HUMAN" -gt 0 ] || fail "human: no debt command of the human company was executed"
echo "human: $DEBT_HUMAN events of the human company's bonds, pledges and loans"

# Phases 3 and 4: the insolvency court and tender offers through the network. The player's company of the
# tender scenario's last save (company 6: rated BB, rich, about 27 % of company 5) can borrow; the client
# plays it. A single-player run prepares each phase: the company pledges its holding of company 5 to
# Meridian Capital (so the court, not a forced sale, disposes of it) and repays the Crown loan, and a month
# later borrows all Union Commercial and Meridian lend. (Not through the network: a client's console
# computes "max" from the state before the month's work, which the server does before the command
# arrives, so the whole limit would be refused by a few pounds.) Over the network it gives cash to
# company 4 in halving amounts from 2^24 pounds down to 1,024, each of which the server pays or refuses:
# since the M2 review a company gives away only what its cash holds beyond all its debts and its escrow
# (before, borrowed money could be handed to a friend before a default). It spends the rest on shares of
# the other companies, in halving numbers each of which the server executes or refuses (the cash, the
# monthly volume), and pledges them to Meridian Capital the month after, so that nothing is free to sell
# before a default. It misses its interest, is in arrears, Meridian calls its loan, and it defaults:
# material arrears and nothing free to sell. Its months come from a chain of console scripts (cm1, ...).
# write_client_chain <scripts dir> <months> <function>: the commands of month n come from <function> n.
write_client_chain() {
	for n in $(seq 1 "$2"); do
		{
			"$3" "$n"
			printf 'script\r\nscript client_console.log\r\n'
			if [ "$n" -lt "$2" ]; then printf 'schedule on-next-calendar-month scripts/cm%d.scr\r\n' $((n + 1)); fi
		} > "$1/cm$n.scr"
	done
	printf 'script client_console.log\r\nschedule on-next-calendar-month scripts/cm1.scr\r\n' > "$1/on_client.scr"
}

# prepare_borrowing <dir> <save>: the single-player run of a court phase's preparation from the save;
# the result is <dir>/borrowed.sav.
prepare_borrowing() {
	rm -rf "$1"
	mkdir -p "$1/scripts"
	printf '[gui]\r\nautosave_on_exit = true\r\n' > "$1/openttd.cfg"
	printf 'debug_level corporate=1\r\n' > "$1/scripts/autoexec.scr"
	printf 'script borrow_console.log\r\nschedule on-next-calendar-month scripts/b1.scr\r\n' > "$1/scripts/game_start.scr"
	printf 'debt pledge 6 meridian 5 max\r\nbank repay 6 crown all\r\nschedule on-next-calendar-month scripts/b2.scr\r\n' > "$1/scripts/b1.scr"
	printf 'bank draw 6 union max\r\nbank draw 6 meridian max\r\nbank info 6\r\n' > "$1/scripts/b2.scr"
	cp "$2" "$1/start.sav"
	(cd "$1" && "$EXE" -vnull:ticks=$((70 * 74)) -snull -mnull -g start.sav -x -c "$1/openttd.cfg" 2> borrow.log) || fail "the preparation in $1 exited with an error"
	grep -a -q "Bank: company 5 .*draws" "$1/borrow.log" || fail "company 6 borrowed nothing in the preparation (see $1/borrow.log)"
	[ -f "$1/save/autosave/exit.sav" ] || fail "the preparation in $1 wrote no save"
	cp "$1/save/autosave/exit.sav" "$1/borrowed.sav"
}

# give_away: the client company's cash to company 4, in halving amounts.
give_away() {
	amount=16777216
	while [ $amount -ge 1024 ]; do
		printf 'corporate give me 4 %d\r\n' $amount
		amount=$((amount / 2))
	done
	printf 'insolvency info me\r\n'
}

# spend_away: what the cash holds beyond the debts goes to company 4 (give_away), the rest buys shares of the
# other companies (halving numbers from 4,096; the server executes or refuses each); the shares bought the
# month before are pledged to Meridian Capital.
spend_away() {
	give_away
	for issuer in 1 2 3 4 5; do
		printf 'debt pledge me meridian %d max\r\n' $issuer
		shares=4096
		while [ $shares -ge 1 ]; do
			printf 'stock buy me %d %d\r\n' $issuer $shares
			shares=$((shares / 2))
		done
	done
	printf 'bank info me\r\n'
}

# pledge_bought: the shares bought last month are pledged too.
pledge_bought() {
	for issuer in 1 2 3 4 5; do printf 'debt pledge me meridian %d max\r\n' $issuer; done
	printf 'insolvency info me\r\n'
}

# Phase 3: a tender offer over the network (it closes in the third month), then the cash given away in the
# fifth and sixth: restructuring proceedings and their settlement.
month_court_restructure() {
	case "$1" in
		1) printf 'tender launch me 5 min+1000 max none\r\ntender info me\r\ninsolvency info me\r\n' ;;
		5|6|7) spend_away ;;
		8) pledge_bought ;;
		*) printf 'tender info me\r\ninsolvency info me\r\n' ;;
	esac
}
prepare_borrowing "$WORK/restructure_prep" "$COURT_SAVE"
YEARS_SAVED=$YEARS
YEARS=2
prepare_phase restructure "" "move 2 6\r\n"
YEARS=$YEARS_SAVED
write_client_chain "$WORK/restructure/client/scripts" 24 month_court_restructure
write_config "$WORK/restructure/server/openttd.cfg" "" "server_name = Magnate multiplayer check\r\n" ""
printf 'pause\r\nschedule on-next-calendar-month scripts/m1.scr\r\n' > "$WORK/restructure/server/scripts/game_start.scr"
run_phase restructure "$WORK/restructure_prep/borrowed.sav" 255
verdict "$WORK/restructure" restructure
C="$WORK/restructure/client/client.log"
grep -a -q "Tender: company 5 launches offer" "$C" || fail "restructure: the client's tender offer was not launched through the network"
grep -a -q "Tender: company 5 offer succeeded\|Tender: company 5 offer failed" "$C" || fail "restructure: the client's tender offer did not close"
grep -a -q "Insolvency: company 5 restructuring proceedings opened" "$C" || fail "restructure: the client's company did not go before the court"
grep -a -q "Insolvency: company 5 restructuring settled" "$C" || fail "restructure: the court did not settle the client's company"
echo "restructure: a tender offer, restructuring proceedings and their settlement of the client's company, in step"

# Phase 4: liquidation. A single-player run prepares it from the same save: the player's company borrows
# from the Crown, spends everything, files and is restructured at once, repays its restructured loan and
# waits out its probation; restructured less than a decade ago, its next default is liquidation. Then it
# borrows as in phase 3.
PREP="$WORK/court_prep"
rm -rf "$PREP"
mkdir -p "$PREP/scripts"
printf '[gui]\r\nautosave_on_exit = true\r\n' > "$PREP/openttd.cfg"
printf 'debug_level corporate=1\r\n' > "$PREP/scripts/autoexec.scr"
printf 'script prep_console.log\r\nschedule on-next-calendar-month scripts/p1.scr\r\n' > "$PREP/scripts/game_start.scr"
printf 'bank draw 6 crown max\r\ncorporate drain 6\r\nschedule on-next-calendar-month scripts/p2.scr\r\n' > "$PREP/scripts/p1.scr"
printf 'insolvency file 6\r\nschedule on-next-calendar-month scripts/p3.scr\r\n' > "$PREP/scripts/p2.scr"
printf 'insolvency file 6\r\nschedule on-next-calendar-month scripts/p4.scr\r\n' > "$PREP/scripts/p3.scr"
printf 'corporate money 6 5000000\r\ninsolvency repay 6 first all\r\ninsolvency info 6\r\n' > "$PREP/scripts/p4.scr"
cp "$COURT_SAVE" "$PREP/start.sav"
(cd "$PREP" && "$EXE" -vnull:ticks=$((41 * 31 * 74)) -snull -mnull -g start.sav -x -c "$PREP/openttd.cfg" 2> prep.log) || fail "the court's preparation exited with an error"
grep -a -q "Insolvency: company 5 restructuring settled" "$PREP/prep.log" || fail "the court's preparation did not restructure company 6 (see $PREP/prep.log)"
grep -a -q "Insolvency: company 5 probation ended" "$PREP/prep.log" || fail "the court's preparation did not end company 6's probation (see $PREP/prep.log)"
[ -f "$PREP/save/autosave/exit.sav" ] || fail "the court's preparation wrote no save"
prepare_borrowing "$WORK/liquidate_prep" "$PREP/save/autosave/exit.sav"

month_court_liquidate() {
	case "$1" in
		1|2|3) spend_away ;;
		4) pledge_bought ;;
		*) printf 'insolvency info me\r\n' ;;
	esac
}
YEARS_SAVED=$YEARS
YEARS=2
prepare_phase liquidate "" "move 2 6\r\n"
YEARS=$YEARS_SAVED
write_client_chain "$WORK/liquidate/client/scripts" 24 month_court_liquidate
write_config "$WORK/liquidate/server/openttd.cfg" "" "server_name = Magnate multiplayer check\r\n" ""
printf 'pause\r\nschedule on-next-calendar-month scripts/m1.scr\r\n' > "$WORK/liquidate/server/scripts/game_start.scr"
run_phase liquidate "$WORK/liquidate_prep/borrowed.sav" 255
verdict "$WORK/liquidate" liquidate
C="$WORK/liquidate/client/client.log"
grep -a -q "Insolvency: company 5 liquidation opened" "$C" || fail "liquidate: the client's company was not put into liquidation"
grep -a -q "Insolvency: company 5 wound up\|Insolvency: company 5 sold as a whole" "$C" || fail "liquidate: the client's company was neither sold nor wound up"
echo "liquidate: the liquidation of the client's company, its sale or auctions and its end, in step"

cleanup
for i in $(seq 1 10); do
	STRAYS=$(find_games multiplayer)
	if [ -z "$STRAYS" ]; then break; fi
	sleep 1
done
[ -z "$STRAYS" ] || fail "games of the check still run: $STRAYS"
echo "MULTIPLAYER CHECK OK"
