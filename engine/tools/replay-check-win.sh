#!/bin/sh
# The replay check (tools/replay-check.sh) for the Windows build, run on a Windows machine with Git Bash and Python 3:
# stages jones.exe, SDL2.dll, the server code and ../server/golden there over ssh, runs the check, cleans up.
#   tools/replay-check-win.sh [build-win-release]      (folder holding jones.exe and SDL2.dll)
# Settings, from the environment or engine/release.conf (git-ignored, shell syntax):
#   WIN_CHECK_HOST    ssh name of the Windows machine
#   WIN_CHECK_CD      the CD game files there, as Git Bash sees them (e.g. /c/Games/jones/jonescd)
#   WIN_CHECK_PYTHON  its Python 3 (default python)
# REPLAY_CFG is passed on.
cd "$(dirname "$0")/.." || exit 2
[ -f release.conf ] && . ./release.conf
OUT=${1:-build-win-release}
[ -n "$WIN_CHECK_HOST" ] && [ -n "$WIN_CHECK_CD" ] || { echo "Windows replay check: set WIN_CHECK_HOST and WIN_CHECK_CD (engine/release.conf)"; exit 2; }
[ -f "$OUT/jones.exe" ] && [ -f "$OUT/SDL2.dll" ] || { echo "Windows replay check: no jones.exe / SDL2.dll in $OUT"; exit 2; }
STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT
mkdir -p "$STAGE/r/engine/tools" "$STAGE/r/server"
cp tools/replay-check.sh "$STAGE/r/engine/tools/"
cp "$OUT/jones.exe" "$OUT/SDL2.dll" "$STAGE/r/engine/"
cp ../server/*.py ../server/schema.sql "$STAGE/r/server/"
cp -r ../server/golden "$STAGE/r/server/"
DIR=jones-replaycheck
ssh "$WIN_CHECK_HOST" "rm -rf $DIR" && scp -qr "$STAGE/r" "$WIN_CHECK_HOST:$DIR" || { echo "Windows replay check: cannot reach $WIN_CHECK_HOST"; exit 2; }
q() { printf "'%s'" "$(printf '%s' "$1" | sed "s/'/'\\\\''/g")"; }   # quoted for the remote shell
ssh "$WIN_CHECK_HOST" "cd $DIR/engine && PYTHON=$(q "${WIN_CHECK_PYTHON:-python}") JONES_CD=$(q "$WIN_CHECK_CD") REPLAY_CFG=$(q "$REPLAY_CFG") sh tools/replay-check.sh jones.exe"
rc=$?
ssh "$WIN_CHECK_HOST" "rm -rf $DIR" 2>/dev/null
exit $rc
