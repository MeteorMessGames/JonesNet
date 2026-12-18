#!/bin/sh
# Makes an .mp4 of an F10 recording (test builds): its frames/*.qoi at their recorded times.
#   tools/rec2video.sh recordings/rec-YYYYMMDD-HHMMSS [out.mp4]      (needs ffmpeg 5.1+ for QOI)
set -e
DIR=${1:?give the recording folder}
OUT=${2:-$DIR/video.mp4}
LIST=$(mktemp)
trap 'rm -f "$LIST"' EXIT
# frames.txt: "N ms" per picture, last line "end ms": each picture lasts until the next one
awk -v d="$(cd "$DIR" && pwd)" '
	$1 == "end" { if (have) printf "duration %.3f\n", ($2 - last) / 1000; exit }
	{ if (have) printf "duration %.3f\n", ($2 - last) / 1000; printf "file '\''%s/frames/%06d.qoi'\''\n", d, $1; last = $2; have = 1; lastN = $1 }
	END { if (have) printf "file '\''%s/frames/%06d.qoi'\''\n", d, lastN }' "$DIR/frames.txt" >"$LIST"
ffmpeg -hide_banner -loglevel error -y -f concat -safe 0 -i "$LIST" -vf "pad=ceil(iw/2)*2:ceil(ih/2)*2,format=yuv420p" -fps_mode vfr -c:v libx264 -crf 18 "$OUT"
echo "$OUT"
