#!/bin/sh
# Builds a release and (with --deploy) publishes it to the update server.
#   tools/release.sh [--deploy] [--force-online] [--linux] [--no-win-check]
# Reads the version from src/version.h and the notes from ../release-notes/<version>.txt ("- " lines).
#   --force-online  online play needs this build from now on (older copies get "out of date")
#   --linux         also publish the Linux binary (build-release/jones)
#   --no-win-check  skip the replay check of jones.exe on the Windows machine (tools/replay-check-win.sh)
# Needs SDL2_DIR for the Windows build (see build-win.sh) and engine/server.url.
set -e
cd "$(dirname "$0")/.."
DEPLOY=; FORCE=; LINUX=; NOWIN=
for a in "$@"; do case "$a" in --deploy) DEPLOY=1;; --force-online) FORCE=1;; --linux) LINUX=1;; --no-win-check) NOWIN=1;; *) echo "unknown option $a"; exit 2;; esac; done
# Where releases go: RELEASE_HOST (ssh name) and RELEASE_DIR (the server's releases folder), from the environment or
# engine/release.conf (git-ignored, shell syntax).
[ -f release.conf ] && . ./release.conf
if [ -n "$DEPLOY" ] && { [ -z "$RELEASE_HOST" ] || [ -z "$RELEASE_DIR" ]; }; then echo "set RELEASE_HOST and RELEASE_DIR (engine/release.conf)"; exit 1; fi
v() { sed -n "s/^#define JONES_VERSION_$1 \([0-9]*\).*/\1/p" src/version.h; }
MAJ=$(v MAJOR); MIN=$(v MINOR); PAT=$(v PATCH); TWK=$(v TWEAK); TWK=${TWK:-0}
VERSION=$MAJ.$MIN.$PAT; [ "$TWK" -gt 0 ] && VERSION=$VERSION.$TWK
BUILD=$(((MAJ * 10000 + MIN * 100 + PAT) * 10 + TWK))   # as JONES_BUILD in src/version.h
REV=$(sed -n 's/^#define JONES_REPLAY_REV \([0-9]*\).*/\1/p' src/version.h)
NOTES=../release-notes/$VERSION.txt
[ -f "$NOTES" ] || { echo "write $NOTES first (one '- ' line per change)"; exit 1; }
[ -f server.url ] || { echo "engine/server.url is missing: the build would not know the server"; exit 1; }
echo "== release $VERSION (build $BUILD, replay rules $REV)"

echo "== checks"
T=$(cd ../server && python3 -m unittest tests.test_server 2>&1) && echo "$T" | grep -E "^(Ran|OK)" | tr '\n' ' ' && echo || { echo "$T" | tail -20; echo "server tests failed: not releasing"; exit 1; }
# Players get normal builds: the test builds (F10 recorder, "[TEST BUILD]") stay in build/ and build-win/.
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=RelWithDebInfo -DJONES_TEST_BUILD=OFF >/dev/null && cmake --build build-release -j8 >/dev/null || { echo "build failed: not releasing"; exit 1; }
echo "== replay check (online games kept in ../server/golden)"
tools/replay-check.sh build-release/jones || { echo "a kept online game no longer replays the same way: not releasing"; exit 1; }
REPLAY_CFG=speech=dac-sb tools/replay-check.sh build-release/jones || { echo "online games replay differently with Sound Blaster speech: not releasing"; exit 1; }

echo "== Windows build"
OUT=build-win-release RELEASE=1 tools/build-win.sh >/dev/null
if [ -n "$NOWIN" ]; then echo "== Windows replay check SKIPPED (--no-win-check)"
else
	echo "== Windows replay check (on the Windows machine in release.conf)"
	tools/replay-check-win.sh build-win-release || { echo "the Windows build does not replay the kept online games (or the check could not run): not releasing (--no-win-check skips it)"; exit 1; }
	REPLAY_CFG=speech=dac-sb tools/replay-check-win.sh build-win-release || { echo "the Windows build replays differently with Sound Blaster speech: not releasing"; exit 1; }
fi
STAGE=release-out/$BUILD
rm -rf "$STAGE"; mkdir -p "$STAGE/win64"
cp build-win-release/jones.exe build-win-release/SDL2.dll "$STAGE/win64/"
if [ -n "$LINUX" ]; then mkdir -p "$STAGE/linux64"; cp build-release/jones "$STAGE/linux64/"; fi
if grep -a -l "TEST BUILD" "$STAGE"/*/jones* ; then echo "a test build is staged: not releasing"; exit 1; fi

echo "== manifest"
PREV=release-out/manifest.prev.json
rm -f "$PREV"
if [ -n "$DEPLOY" ]; then scp -q "$RELEASE_HOST:$RELEASE_DIR/manifest.json" "$PREV" 2>/dev/null || true; fi
[ -f "$PREV" ] || { [ -f release-out/manifest.json ] && cp release-out/manifest.json "$PREV"; } || true
python3 - "$STAGE" "$VERSION" "$BUILD" "$REV" "$NOTES" "$PREV" "$FORCE" <<'PY'
import hashlib, json, os, sys, datetime
stage, version, build, rev, notes_path, prev_path, force = sys.argv[1:8]
build, rev = int(build), int(rev)
prev = {}
if os.path.exists(prev_path):
    try: prev = json.load(open(prev_path))
    except ValueError: prev = {}
items = [l[2:].strip() for l in open(notes_path) if l.startswith("- ")]
notes = [n for n in prev.get("notes", []) if n.get("version") != version]
notes.insert(0, {"version": version, "date": datetime.date.today().strftime("%B %Y"), "items": items})
plats = {}
for plat in sorted(os.listdir(stage)):
    files = []
    for name in sorted(os.listdir(os.path.join(stage, plat))):
        data = open(os.path.join(stage, plat, name), "rb").read()
        files.append({"path": name, "size": len(data), "sha256": hashlib.sha256(data).hexdigest(), "exec": name == "jones"})
    plats[plat] = {"files": files}
m = {"latest": {"version": version, "build": build, "replay_rev": rev},
     "min_online_build": build if force else int(prev.get("min_online_build", 0) or 0),
     "platforms": plats, "notes": notes[:20]}
json.dump(m, open(os.path.join(os.path.dirname(stage), "manifest.json"), "w"), indent=1)
print("   %s: %s; online needs build %d" % (version, ", ".join("%s %d files" % (p, len(v["files"])) for p, v in plats.items()), m["min_online_build"]))
PY

if [ -z "$DEPLOY" ]; then echo "== staged in engine/release-out (not published; add --deploy)"; exit 0; fi
echo "== publishing to $RELEASE_HOST"
ssh "$RELEASE_HOST" "mkdir -p $RELEASE_DIR/$BUILD"
scp -qr "$STAGE"/* "$RELEASE_HOST:$RELEASE_DIR/$BUILD/"
scp -q release-out/manifest.json "$RELEASE_HOST:$RELEASE_DIR/manifest.json.new"
ssh "$RELEASE_HOST" "mv $RELEASE_DIR/manifest.json.new $RELEASE_DIR/manifest.json"   # the files are there before the manifest points at them
echo "== published $VERSION"
