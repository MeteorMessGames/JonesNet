#!/bin/sh
# Release check: real online games, kept as test data in ../server/golden/*.db (one game each, accounts renamed),
# must still replay exactly. For each one: a local server on a copy of it, a session for the seat whose turn is
# next, and the client (dummy video and audio) told to replay every turn unseen and stop at that seat's turn
# (JONES_VERIFY_REPLAY, see TurnPlay::verifyRun). Any turn ending at another poll or state fails the check.
#   tools/replay-check.sh [path/to/jones]      (default build/jones; game files from JONES_CD, default ../jonescd;
#   REPLAY_CFG adds jones.cfg lines, e.g. 'speech=dac-sb'; PYTHON names the Python 3 to use, default python3)
# Runs under Git Bash on Windows too, for jones.exe (tools/replay-check-win.sh stages it on a Windows machine).
cd "$(dirname "$0")/.." || exit 2
PY=${PYTHON:-python3}
winpath() { if command -v cygpath >/dev/null 2>&1; then cygpath -m "$1"; else echo "$1"; fi; }   # jones.exe reads C:/..
BIN=$(realpath "${1:-build/jones}")
CD=$(realpath "${JONES_CD:-../jonescd}")
GOLDEN=$(realpath "${REPLAY_GOLDEN:-../server/golden}")
[ -x "$BIN" ] || { echo "replay check: no client at $BIN"; exit 2; }
WORK=$(mktemp -d)
[ -n "$REPLAY_KEEP" ] && echo "work folder: $WORK" || trap 'rm -rf "$WORK"' EXIT
status=0
for db in "$GOLDEN"/*.db; do
	name=$(basename "$db" .db)
	dir="$WORK/$name"; mkdir -p "$dir"
	cp "$db" "$dir/server.db"
	# a session for the seat whose turn is next; prints "<game id> <user name> <token> <turns>"
	set -- $("$PY" - "$dir/server.db" <<'PY'
import hashlib, secrets, sqlite3, sys, time
c = sqlite3.connect(sys.argv[1])
gid, seat = c.execute("SELECT id, turn_seat FROM games").fetchone()
uid, uname = c.execute("SELECT u.id, u.name FROM seats s JOIN users u ON u.id = s.user_id WHERE s.game_id=? AND s.seat=?", (gid, seat)).fetchone()
tok = secrets.token_hex(16)
c.execute("INSERT INTO sessions(token_hash, user_id, expires_at) VALUES (?,?,?)", (hashlib.sha256(tok.encode()).digest(), uid, int(time.time()) + 86400))
c.commit()
print(gid, uname, tok, c.execute("SELECT count(*) FROM turns WHERE game_id=?", (gid,)).fetchone()[0])
PY
)
	gid=$1; user=$2; token=$3; turns=$4
	port=$("$PY" -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])')
	"$PY" ../server/jonesd.py --db "$dir/server.db" --port "$port" --summary-every 0 >"$dir/server.txt" 2>&1 &
	spid=$!
	printf 'cd=%s\nserver=http://127.0.0.1:%s\nnetname=%s\nnettoken=%s\n' "$(winpath "$CD")" "$port" "$user" "$token" >"$dir/jones.cfg"
	[ -n "$REPLAY_CFG" ] && printf '%s\n' "$REPLAY_CFG" >>"$dir/jones.cfg"   # e.g. REPLAY_CFG=speech=dac-sb: other players' settings
	sleep 1
	(cd "$dir" && JONES_PLAY_GID=$gid JONES_VERIFY_REPLAY=1 JONES_NO_UPDATE=1 SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
		timeout 1200 "$BIN" "$(winpath "$CD")" >"$dir/out.txt" 2>&1)
	rc=$?
	kill "$spid" 2>/dev/null; wait "$spid" 2>/dev/null
	line=$(grep "^replay check:" "$dir/out.txt" | tail -1)
	[ -z "$line" ] && line=$(grep -o "replay check: .*" "$dir/jones.log" 2>/dev/null | tail -1 | tr -d '\r')   # a Windows GUI program's printf may go nowhere
	if [ $rc -eq 0 ] && [ -n "$line" ]; then echo "$name (game $gid, $turns turns): ${line#replay check: }"
	else
		echo "$name (game $gid, $turns turns): FAILED (exit $rc) ${line#replay check: }"
		grep -E "WARN|ERROR|mismatch" "$dir/jones.log" 2>/dev/null | tail -5
		status=1
	fi
done
exit $status
