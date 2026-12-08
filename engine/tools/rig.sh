#!/bin/sh
# Persistent headless game session for driving the engine by commands.
#   tools/rig.sh start <game folder> [second folder]   start a session (state in $RIG_DIR, default /tmp/jones-rig)
#   tools/rig.sh cmd "click 160 70" "run 3000" "shot a.png"   run commands, print their output
#   tools/rig.sh stop
D=${RIG_DIR:-/tmp/jones-rig}
BIN=$(dirname "$0")/../build/jonesctl
case "$1" in
start)
	shift
	"$0" stop >/dev/null 2>&1
	ARGS=""; for a in "$@"; do ARGS="$ARGS $(realpath "$a")"; done
	BINABS=$(realpath "$BIN")
	mkdir -p "$D/work"; rm -f "$D/in" "$D/out"; mkfifo "$D/in"
	(cd "$D/work" && tail -f /dev/null > "$D/in" & echo $! > "$D/holder")
	(cd "$D/work" && "$BINABS" $ARGS < "$D/in" > "$D/out" 2>&1 & echo $! > "$D/pid")
	for i in $(seq 1 100); do grep -q '^ready' "$D/out" 2>/dev/null && { echo started; exit 0; }; sleep 0.2; done
	echo "did not become ready"; cat "$D/out"; exit 1 ;;
cmd)
	shift
	[ -p "$D/in" ] || { echo "no session; run start first"; exit 1; }
	n=$(grep -c '^ready' "$D/out")
	: > "$D/mark"; cp "$D/out" "$D/before"
	for c in "$@"; do
		n=$(grep -c '^ready' "$D/out")
		echo "$c" > "$D/in"
		for i in $(seq 1 3000); do [ "$(grep -c '^ready' "$D/out")" -gt "$n" ] && break; kill -0 "$(cat "$D/pid")" 2>/dev/null || break; sleep 0.1; done
	done
	diff "$D/before" "$D/out" | sed -n 's/^> //p' | grep -v '^ready$'
	kill -0 "$(cat "$D/pid")" 2>/dev/null || echo "(session ended)" ;;
stop)
	[ -f "$D/pid" ] && kill "$(cat "$D/pid")" 2>/dev/null
	[ -f "$D/holder" ] && kill "$(cat "$D/holder")" 2>/dev/null
	rm -f "$D/pid" "$D/holder" ;;
*) sed -n 2,5p "$0" ;;
esac
