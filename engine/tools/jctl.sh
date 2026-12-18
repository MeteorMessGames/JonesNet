#!/bin/sh
# Drives a real client (build/jones) through its test control channel (JONES_CTL, see src/sdl_ctl.cpp).
# Every client lives in its own folder (its jones.cfg, jones.log, saves); several can run at once.
#   tools/jctl.sh start DIR [game folder]     start the client in DIR, no window or sound (env such as JONES_PLAY_GID passes through)
#   tools/jctl.sh cmd DIR "click 160 70" "key Return" "shot a.png" ...    run commands, print their output
#   tools/jctl.sh wait DIR REGEX [SECONDS]    until the "status" line matches (prints it; exit 1 on timeout)
#   tools/jctl.sh waitlog DIR REGEX [SECONDS] until a line of DIR/jones.log matches
#   tools/jctl.sh status DIR | menu DIR       shorthands
#   tools/jctl.sh stop DIR                    quit the client (killed if it does not close)
#   tools/jctl.sh kill DIR                    kill it at once (SIGKILL: as a crash or a lost connection looks to the server)
# Commands: click/down/up/move X Y [r|m] (game coordinates), key NAME (Return, Escape, Up, F2, ctrl+s ...), text STRING,
# pad a|b|start|dpup..., pad hold|release BUTTON, pad axis leftx|lefty VALUE, menu, pick TEXT|N, status, shot FILE.png, quit.
# JCTL_VIDEO=x11 shows a real window instead (needs DISPLAY).
BIN=$(realpath "${JCTL_BIN:-$(dirname "$0")/../build/jones}")   # JCTL_BIN: another client build
GAME=$(realpath "$(dirname "$0")/../../jonescd")
what=$1; shift
D=$(realpath -m "$1"); shift
done_count() { c=$(grep -c '^done ' "$D/ctl.out" 2>/dev/null); echo "${c:-0}"; }
running() { [ -f "$D/pid" ] && kill -0 "$(cat "$D/pid")" 2>/dev/null; }
send() {   # one command, waits for its "done" (or the client's end)
	n=$(done_count)
	start=$(wc -l < "$D/ctl.out")
	echo "$1" > "$D/ctl"
	for i in $(seq 1 600); do
		[ "$(done_count)" -gt "$n" ] && break
		running || { echo "(client ended)"; return 1; }
		sleep 0.05
	done
	tail -n +"$((start + 1))" "$D/ctl.out" | grep -v '^done '
}
case "$what" in
start)
	[ -n "$1" ] && GAME=$(realpath "$1")
	mkdir -p "$D"
	running && { echo "already running"; exit 1; }
	rm -f "$D/ctl" "$D/ctl.out"; mkfifo "$D/ctl"; : > "$D/ctl.out"
	(tail -f /dev/null > "$D/ctl" & echo $! > "$D/holder")
	(cd "$D" && JONES_CTL="$D/ctl" JONES_NO_UPDATE=${JONES_NO_UPDATE-1} SDL_VIDEODRIVER=${JCTL_VIDEO:-dummy} SDL_AUDIODRIVER=dummy \
		"$BIN" "$GAME" > "$D/stdout.txt" 2>&1 & echo $! > "$D/pid")
	for i in $(seq 1 200); do grep -q '^ready' "$D/ctl.out" 2>/dev/null && { echo "started (pid $(cat "$D/pid"))"; exit 0; }; running || break; sleep 0.1; done
	echo "did not start"; tail -5 "$D/stdout.txt"; exit 1 ;;
cmd)
	running || { echo "not running"; exit 1; }
	for c in "$@"; do send "$c" || exit 1; done ;;
status|menu)
	running || { echo "not running"; exit 1; }
	send "$what" ;;
wait)
	re=$1; secs=${2:-120}
	end=$(( $(date +%s) + secs ))
	while :; do
		running || { echo "(client ended)"; exit 1; }
		s=$(send status)
		echo "$s" | grep -Eq -- "$re" && { echo "$s"; exit 0; }
		[ "$(date +%s)" -ge "$end" ] && { echo "timeout: $s"; exit 1; }
		sleep 0.25
	done ;;
waitlog)
	re=$1; secs=${2:-120}
	end=$(( $(date +%s) + secs ))
	while :; do
		l=$(grep -E -- "$re" "$D/jones.log" 2>/dev/null | tail -1)
		[ -n "$l" ] && { echo "$l"; exit 0; }
		running || { echo "(client ended)"; exit 1; }
		[ "$(date +%s)" -ge "$end" ] && { echo "timeout"; exit 1; }
		sleep 0.25
	done ;;
kill)   # a crash or a cut cable: no goodbye to the server
	running && kill -9 "$(cat "$D/pid")"
	[ -f "$D/holder" ] && kill "$(cat "$D/holder")" 2>/dev/null
	rm -f "$D/pid" "$D/holder"
	echo killed ;;
stop)
	if running; then
		pid=$(cat "$D/pid")
		echo quit > "$D/ctl"
		for i in $(seq 1 50); do kill -0 "$pid" 2>/dev/null || break; sleep 0.1; done
		kill -0 "$pid" 2>/dev/null && kill "$pid"
	fi
	[ -f "$D/holder" ] && kill "$(cat "$D/holder")" 2>/dev/null
	rm -f "$D/pid" "$D/holder"
	echo stopped ;;
*) sed -n 2,13p "$0" ;;
esac
