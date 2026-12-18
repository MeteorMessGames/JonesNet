#!/bin/sh
# Cross-compiles jones.exe for 64-bit Windows with mingw-w64. Needs the SDL2 mingw devel package:
#   SDL2_DIR=/path/to/SDL2-2.30.x  tools/build-win.sh
set -e
SDL2_DIR=${SDL2_DIR:?set SDL2_DIR to the extracted SDL2-devel-*-mingw directory}
CXX=x86_64-w64-mingw32-g++
CC=x86_64-w64-mingw32-gcc
SDL=$SDL2_DIR/x86_64-w64-mingw32
OUT=${OUT:-build-win}
mkdir -p "$OUT"
cd "$(dirname "$0")/.."
$CC -std=gnu11 -O2 -DCYC_WITH_SDL -Isrc/crt -I"$SDL/include/SDL2" -c src/crt/crt_filter.c -o "$OUT/crt_filter.o"
$CC -std=gnu11 -O2 -DCYC_WITH_SDL -Isrc/crt -I"$SDL/include/SDL2" -c src/crt/crt_gpu.c -o "$OUT/crt_gpu.o"
# Test build (F10 gameplay recorder) unless RELEASE=1
TESTDEF=-DJONES_TEST_BUILD; [ -n "$RELEASE" ] && TESTDEF=
# The server address comes from engine/server.url (git-ignored), never from the source.
SERVERDEF=; [ -f server.url ] && SERVERDEF="-DJONES_DEFAULT_SERVER=\"$(head -n1 server.url | tr -d '\r\n ')\""
# Munt's MT-32 emulation (third_party/mt32emu, LGPL 2.1+), compiled once into its own archive.
if [ ! -f "$OUT/libmt32emu.a" ] || [ -n "$(find third_party/mt32emu -newer "$OUT/libmt32emu.a" -name '*.cpp' -o -newer "$OUT/libmt32emu.a" -name '*.h' | head -1)" ]; then
  mkdir -p "$OUT/mt32emu"; rm -f "$OUT"/mt32emu/*.o
  for f in $(find third_party/mt32emu -name '*.cpp'); do
    $CXX -std=gnu++17 -O2 -c "$f" -o "$OUT/mt32emu/$(echo "$f" | tr / _ | sed 's/\.cpp$/.o/')" &
  done; wait
  x86_64-w64-mingw32-ar rcs "$OUT/libmt32emu.a" "$OUT"/mt32emu/*.o
fi
# Version information and manifest (win/jones.rc): Windows and virus scanners judge an unsigned program by them.
x86_64-w64-mingw32-windres win/jones.rc -O coff -o "$OUT/jones_res.o"
$CXX -std=gnu++17 -O2 $TESTDEF ${SERVERDEF:+"$SERVERDEF"} -Isrc -I"$SDL/include/SDL2" \
  src/resource.cpp src/decompress.cpp src/script.cpp src/vocab.cpp src/opcodes.cpp src/vm.cpp src/vm_state.cpp \
  src/kernels.cpp src/kernels_core.cpp src/gfx.cpp src/graphics.cpp src/gfx_kernels.cpp src/kernels_motion.cpp \
  src/sound.cpp src/audio.cpp src/square_synth.cpp src/adlib_synth.cpp src/mt32_synth.cpp src/opl2.cpp src/sound_kernels.cpp src/kernels_save.cpp src/rules.cpp src/determinism.cpp src/log.cpp src/http.cpp src/netclient.cpp src/sha256.cpp src/audio_sdl.cpp src/sdl_frontend.cpp src/sdl_ctl.cpp tools/jones_main.cpp tools/online_ui.cpp tools/skin.cpp tools/updater.cpp tools/update_ui.cpp "$OUT/crt_filter.o" "$OUT/crt_gpu.o" "$OUT/libmt32emu.a" "$OUT/jones_res.o" \
  -L"$SDL/lib" -lmingw32 -lSDL2main -lSDL2 -lwinhttp -static-libgcc -static-libstdc++ -o "$OUT/jones.exe"
cp "$SDL/bin/SDL2.dll" "$OUT/"
