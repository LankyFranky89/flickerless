#!/bin/sh
# Builds Flickerless.exe with MinGW-w64.
# Modified for Flickerless (2026): new name, the game finder and window (games, ui), and their libraries.
#   Linux (cross-compile):  sh build.sh        needs g++-mingw-w64-x86-64
#   Windows (MSYS2 MinGW):  CROSS= sh build.sh
set -e
cd "$(dirname "$0")"
CROSS=${CROSS-x86_64-w64-mingw32-}
OUT=${OUT:-build}
EXE=${EXE:-Flickerless.exe}
DEFINES=${DEFINES:-}   # -DFLICKERLESS_TEST for the test build (tests/wine_test.sh)
WARN="-Wall -Wextra"
mkdir -p $OUT
${CROSS}windres res/app.rc -O coff -o $OUT/app.res.o
${CROSS}gcc -std=c11 -O2 $WARN $DEFINES -c src/amd.c -o $OUT/amd.o
for unit in main config nvidia lfc gpu util games overlay vsync ui flicker_test update; do
    ${CROSS}g++ -std=c++17 -O2 $WARN $DEFINES -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -c src/$unit.cpp -o $OUT/$unit.o
done
${CROSS}g++ -municode -mwindows -static -s -o "$EXE" \
    $OUT/main.o $OUT/config.o $OUT/nvidia.o $OUT/lfc.o $OUT/gpu.o $OUT/overlay.o $OUT/vsync.o $OUT/util.o $OUT/games.o $OUT/ui.o $OUT/flicker_test.o $OUT/update.o $OUT/amd.o $OUT/app.res.o \
    -lshell32 -luser32 -ladvapi32 -lsetupapi -lgdiplus -lgdi32 -ldwmapi -lole32 -luuid -ld3d11 -ldxgi -ld2d1 -ldwrite -lwinmm -lwinhttp -lbcrypt -lversion -lcfgmgr32 -ltdh
echo "built $EXE"
