#!/bin/bash
# Modified for Flickerless (2026): new names, experimental=1 in the test settings, scenarios 13 to 18.
# End-to-end test: runs the real Flickerless.exe under Wine against test doubles of the
# NVIDIA and AMD driver DLLs (tests/mock_*.c) and checks what it did to them.
# Needs: wine64, xvfb, x86_64-w64-mingw32-gcc. Run from anywhere: bash tests/wine_test.sh
# ONLY="<numbers>" runs only those scenarios.
set -u
if [ -z "${DISPLAY:-}" ]; then exec xvfb-run -a bash "$0" "$@"; fi
cd "$(dirname "$0")/.."
ROOT=$PWD
WORK=${WORK:-$(mktemp -d)}
WINE=${WINE:-$(command -v wine64 || command -v wine || echo /usr/lib/wine/wine64)}
CC=x86_64-w64-mingw32-gcc
T=$ROOT/build/tests
FAILED=0

mkdir -p "$T"
$CC -std=c11 -O1 -Wall -Wextra -shared -o "$T/nvapi64.dll" tests/mock_nvapi.c || exit 1
$CC -std=c11 -O1 -Wall -Wextra -shared -o "$T/amdadlx64.dll" tests/mock_adlx.c || exit 1
$CC -std=c11 -O1 -Wall -Wextra -mwindows -o "$T/test_window.exe" tests/test_window.c || exit 1

# Wine wants a clean, complete environment (it crashes without USER, for one).
run() { env -i HOME="$WORK" USER=tester LOGNAME=tester PATH=/usr/bin:/bin DISPLAY="$DISPLAY" \
        XAUTHORITY="${XAUTHORITY:-}" WINEPREFIX="$WORK/prefix" WINEDEBUG=-all "$@"; }
wine() { run "$WINE" "$@"; }

kill_wine() { run "$(dirname "$WINE")/wineserver" -k 2>/dev/null || run wineserver -k 2>/dev/null; }

echo "== setting up Wine prefix in $WORK"
wine wineboot -i >/dev/null 2>&1
SYS32=$WORK/prefix/drive_c/windows/system32
APPDATA=$WORK/prefix/drive_c/users/tester/AppData/Roaming/Flickerless
VT=$WORK/prefix/drive_c/vrrtest
BIN=$WORK/prefix/drive_c/bin
mkdir -p "$VT" "$BIN" "$APPDATA"
# the test build: the same app, plus the FLICKERLESS_TEST_* switches the tests drive it with
DEFINES=-DFLICKERLESS_TEST OUT="$WORK/build" EXE="$WORK/Flickerless.exe" sh build.sh >/dev/null
cp "$WORK/Flickerless.exe" "$BIN/"
for name in flickertest othertest tool; do cp "$T/test_window.exe" "$BIN/$name.exe"; done
LOG=$APPDATA/log.txt

check() {   # check "description" command...
    local what=$1; shift
    # something that has to show up gets a few seconds more on a busy machine
    if [ "$1" = has ]; then for _ in 1 2 3 4 5 6; do "$@" >/dev/null 2>&1 && break; sleep 0.5; done; fi
    if "$@" >/dev/null 2>&1; then echo "  ok    $what"; else echo "  FAIL  $what"; FAILED=$((FAILED + 1)); fi
}
scenario() { [ -z "${ONLY:-}" ] || [[ " $ONLY " == *" $1 "* ]]; }   # ONLY="2 5" bash tests/wine_test.sh runs those scenarios
has() { grep -qF -- "$2" "$1"; }
hasnt() { ! grep -qF -- "$2" "$1" 2>/dev/null; }
count() { [ "$(grep -cF -- "$2" "$1" 2>/dev/null)" = "$3" ]; }
lines() { local n; n=$(grep -cF -- "$1" "$LOG" 2>/dev/null); echo "${n:-0}"; }   # how many log lines contain the text
wait_for_more() {   # wait_for_more "text" <count before>: until the log has more such lines, at most 20 s
    for _ in $(seq 100); do [ "$(lines "$1")" -gt "$2" ] && return 0; sleep 0.2; done
    echo "  FAIL  timed out waiting for \"$1\" in the log"; FAILED=$((FAILED + 1))
}
# The log outlives restarts within a scenario, so starting and stopping wait for a new line.
tray_with() {   # tray_with [VARIABLE=value ...]: starts the tray app and waits until it is up
    local before; before=$(lines "started:")
    (cd "$BIN" && run FLICKERLESS_TEST_NVAPI_IDLE_MS=0 "$@" "$WINE" "C:\\bin\\Flickerless.exe" &)
    wait_for_more "started:" "$before"; sleep 1
}
start_tray() { tray_with; }
stop_tray() {   # asks the tray app to exit and waits until it has (removing the tray icon takes Wine about 2 s)
    local before; before=$(lines "stopped after")
    (cd "$BIN" && wine "C:\\bin\\tool.exe" quit)
    wait_for_more "stopped after" "$before"; sleep 1
}
focus() { local exe=$1; shift; (cd "$BIN" && wine "C:\\bin\\$exe" "$@"); }   # focus program.exe <seconds | Nms> [fullscreen] (blocks)
# experimental=1: the AMD and frame doubling fixes are hidden by default, and tested here all the same
settings() { printf '[settings]\r\nwelcomed=1\r\nexperimental=1\r\n%s\r\n' "$1" > "$APPDATA/settings.ini"; }
applist() { printf '%s\r\n' "$@" > "$APPDATA/apps.txt"; }
reset() { rm -f "$VT"/* "$LOG" "$APPDATA/apps.txt" "$APPDATA/settings.ini"; rm -f "$SYS32/nvapi64.dll" "$SYS32/amdadlx64.dll"; }
floor() { cat "$VT/nvfloor.txt" 2>/dev/null || echo 0; }   # the maximum frame interval the mock driver holds, us (0 = never set)
writes() { local n; n=$(grep -cF -- "interval=16750 us" "$VT/nvapi.log" 2>/dev/null); echo "${n:-0}"; }   # how often the 60 Hz floor was written
unloaded() { [ "$(grep -c Initialize "$VT/nvapi.log")" = "$(grep -c Unload "$VT/nvapi.log")" ]; }
loaded() { ! unloaded; }
displaychange() { (cd "$BIN" && wine "C:\\bin\\tool.exe" displaychange); }   # as Windows announces a mode change
resume() { (cd "$BIN" && wine "C:\\bin\\tool.exe" resume); }                 # as Windows announces waking from sleep
floor_near() { local f; f=$(floor); [ "$f" -ge "$1" ] && [ "$f" -le "$2" ]; }    # floor_near <low> <high> (us)
hotkey() { (cd "$BIN" && wine "C:\\bin\\tool.exe" hotkey); }

if scenario 1; then
echo "== 1. no NVIDIA or AMD driver: the list and the hotkey still work, and the app says why nothing is fixed"
reset; settings ""; applist flickertest.exe
start_tray
check "started without a driver" has "$LOG" "nvidia 0 (refresh floor on), amd 0"
focus flickertest.exe 3
check "the log says why nothing is done for a listed program" has "$LOG" "focus: flickertest.exe: listed, but no NVIDIA or AMD driver was found"
focus othertest.exe 6 &
sleep 2; hotkey; sleep 2
check "hotkey added the focused program to the list" has "$APPDATA/apps.txt" "othertest.exe"
check "and said that there is nothing to fix it with" has "$LOG" "notify: othertest.exe added, but no NVIDIA or AMD driver was found"
hotkey; sleep 2
wait
check "second hotkey removed it from the list" hasnt "$APPDATA/apps.txt" "othertest.exe"
printf 'flickertest.exe\r\nchrome.exe\r\nedited.exe\r\n' > "$APPDATA/apps.txt"; sleep 4
check "edit to apps.txt was picked up without a restart" has "$LOG" "app list reloaded, 3 programs"
check "default hotkey was written to the settings" has "$APPDATA/settings.ini" "hotkey=Ctrl+Alt+Shift+V"
stop_tray
check "clean exit, with what the run cost" has "$LOG" "stopped after"
fi

if scenario 2; then
echo "== 2. NVIDIA: refresh floor while a listed program has focus"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
start_tray
check "started and found the driver" has "$LOG" "nvidia 1 (refresh floor on), amd 0"
check "what the driver says about the display is in the log" has "$LOG" "(id 80061082, refresh rate unknown, 60 Hz assumed): adaptive sync on, at most 20833 us between refreshes"
check "driver library is not kept loaded while nothing is held" unloaded
focus flickertest.exe 6 &
sleep 2.5
check "the floor went on: one 60 Hz frame (plus 0.5 %) at most between refreshes" has "$VT/nvapi.log" "SetAdaptiveSyncData(80061082, off=0, interval=16750 us, revision 2)"
check "owed display recorded on disk while held" has "$APPDATA/settings.ini" "nvidiaFloorHeld=2147881090"
check "the log says what is being done for the program" has "$LOG" "focus: flickertest.exe: refresh rate held steady"
check "the tray icon shows a green dot while it works" has "$LOG" "tray icon: working (green dot)"
check "the log has what the driver read back" has "$LOG" "the driver reads 16750 us (before: 20833 us)"
sleep 2.5
check "a held floor is not written again and again" [ "$(writes)" = 1 ]
wait; sleep 3
check "the display's own interval was noted before the floor went on" has "$APPDATA/settings.ini" "nvidiaOwnInterval=2147881090:20833"
check "the floor came off after the program lost focus: the display's own interval was written back" has "$VT/nvapi.log" "SetAdaptiveSyncData(80061082, off=0, interval=20833 us, revision 2)"
check "and the driver confirms it" has "$LOG" "(back to its own 20833 us between refreshes): done, code 0; the driver reads 20833 us"
check "nothing owed any more" hasnt "$APPDATA/settings.ini" "nvidiaFloorHeld=2147881090"
check "driver library released again after the hold" unloaded
check "and the tray icon is back to normal" has "$LOG" "tray icon: idle"
before=$(writes)
focus flickertest.exe 600ms; sleep 0.5
check "a 0.6 s visit is caught through the focus event, not the slow timer" [ "$(writes)" -gt "$before" ]
sleep 3
before=$(writes)
focus othertest.exe 3
check "a program that is not listed leaves the display alone" [ "$(writes)" = "$before" ]
focus othertest.exe 8 &
sleep 2; hotkey; sleep 2
check "hotkey added the focused program to the list" has "$APPDATA/apps.txt" "othertest.exe"
check "and the floor went on for it at once" [ "$(writes)" -gt "$before" ]
check "its status says so" has "$LOG" "focus: othertest.exe: refresh rate held steady"
check "and so does the notification" has "$LOG" "notify: othertest.exe added. Its flicker is fixed while it has focus."
hotkey; sleep 3
check "second hotkey removed it from the list" hasnt "$APPDATA/apps.txt" "othertest.exe"
check "and the floor came off although the program still has focus" [ "$(floor)" = "20833" ]
wait
focus flickertest.exe 6 &
sleep 3
check "holding again" [ "$(floor)" = "16750" ]
stop_tray
wait
check "exit while holding gives the display its own range back" [ "$(floor)" = "20833" ]
check "G-SYNC itself was never switched off" hasnt "$VT/nvapi.log" "off=1"
check "driver library released at exit" unloaded
fi

if scenario 3; then
echo "== 3. NVIDIA: killed while holding the floor, next start repairs it"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
start_tray
focus flickertest.exe 4 &
sleep 2
check "holding" [ "$(floor)" = "16750" ]
kill_wine; wait; sleep 2
check "still held after the kill" [ "$(floor)" = "16750" ]
start_tray
check "restart noticed the leftover" has "$LOG" "previous run ended while holding the refresh floor"
check "the display has its own range back" [ "$(floor)" = "20833" ]
stop_tray
fi

if scenario 4; then
echo "== 4. NVIDIA: older drivers, a driver that turns short intervals down, G-SYNC off, the fix switched off"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
tray_with MOCK_NV_SYNC_REVISION_1=1
focus flickertest.exe 3
check "fell back to revision 1 of the struct (microseconds only)" has "$VT/nvapi.log" "SetAdaptiveSyncData(80061082, off=0, interval=16750 us, revision 1)"
stop_tray
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
tray_with MOCK_NV_NO_DISPLAY_API=1
focus flickertest.exe 3; sleep 1
check "no display control in the driver: said so once" count "$LOG" "has no per-display adaptive sync control" 1
check "and the driver counts as not usable" has "$LOG" "nvidia 0 ("
stop_tray
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
tray_with MOCK_NV_FLOOR_MIN_US=18000
focus flickertest.exe 3
check "the shortest interval was turned down" has "$VT/nvapi.log" "interval=16750 us, revision 2) -> refused"
check "so was the next" has "$VT/nvapi.log" "interval=17167 us, revision 2) -> refused"
check "the third was taken" has "$VT/nvapi.log" "SetAdaptiveSyncData(80061082, off=0, interval=18334 us, revision 2)"
check "and noted in the log" has "$LOG" "at most 18334 us between refreshes (54.5 Hz), revision 2: done"
stop_tray
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
printf 0 > "$VT/nvsync.txt"
start_tray
focus flickertest.exe 3
check "G-SYNC off on the display: the program is left alone" has "$LOG" "flickertest.exe: listed, but its screen has no G-SYNC, so it is left alone"
check "and the display is not touched" hasnt "$VT/nvapi.log" "SetAdaptiveSyncData"
check "and the tray icon stays plain" hasnt "$LOG" "orange dot"
check "the status says why" has "$LOG" "focus: flickertest.exe: listed, but its screen has no G-SYNC"
stop_tray
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings "nvidiaFloor=0"; applist flickertest.exe
start_tray
focus flickertest.exe 3
check "fix switched off in the menu: the display is not touched" hasnt "$VT/nvapi.log" "SetAdaptiveSyncData"
check "and the status says so" has "$LOG" "focus: flickertest.exe: listed, but the fix is switched off"
stop_tray
fi

if scenario 5; then
echo "== 5. NVIDIA: the driver drops the floor while it is held"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
start_tray
focus flickertest.exe 9 &
sleep 2
check "holding" [ "$(floor)" = "16750" ]
rm -f "$VT/nvfloor.txt"   # what a driver that forgot it would report
sleep 4
check "noticed" has "$LOG" "reads 20833 us between refreshes instead of 16750 us; the driver dropped the floor"
check "and set it again" [ "$(floor)" = "16750" ]
check "in the log" has "$LOG" "refresh floor set again on"
wait
stop_tray
fi

if scenario 6; then
echo "== 6. NVIDIA: a floor left on the display without a note of the display's own interval"
reset; cp "$T/nvapi64.dll" "$SYS32/"
printf 16750 > "$VT/nvfloor.txt"   # the driver ignores a request for "the default", so only the noted interval takes it off
settings ""; applist flickertest.exe
start_tray
focus flickertest.exe 3; sleep 4
check "the leftover floor is not taken for the display's own interval" hasnt "$APPDATA/settings.ini" "2147881090:16750"
check "without the display's own interval the log says the floor stayed" has "$LOG" "the display's own value is not known and the driver kept the floor"
stop_tray
settings "nvidiaOwnInterval=2147881090:20833"
start_tray
focus flickertest.exe 3; sleep 4
check "with the interval known, the leftover floor comes off" [ "$(floor)" = "20833" ]
stop_tray
fi

if scenario 7; then
echo "== 7. AMD: FreeSync held off while a listed program has focus"
reset; cp "$T/amdadlx64.dll" "$SYS32/"
settings $'amd=1\r\nhotkey=Shift+V'; applist flickertest.exe
start_tray
check "started and found the driver" has "$LOG" "nvidia 0 (refresh floor on), amd 1 (FreeSync switch on)"
check "unusable hotkey setting is reported and replaced" has "$LOG" "\"Shift+V\" is not a usable hotkey"
focus flickertest.exe 300ms; sleep 4
check "a visit shorter than the delay does not touch FreeSync" hasnt "$VT/adlx.log" "SetEnabled"
focus flickertest.exe 4
check "FreeSync switched off on the FreeSync display" has "$VT/adlx.log" "SetEnabled(1001, 0)"
check "display without FreeSync left alone" hasnt "$VT/adlx.log" "SetEnabled(1002"
check "owed display recorded on disk while held" has "$APPDATA/settings.ini" "amdOff=1001"
check "the log says what is being done for the program" has "$LOG" "focus: flickertest.exe: FreeSync held off"
sleep 5
check "FreeSync switched back on after focus left" has "$VT/adlx.log" "SetEnabled(1001, 1)"
check "nothing owed any more" hasnt "$APPDATA/settings.ini" "amdOff=1001"
focus flickertest.exe 3
stop_tray
check "exit while holding gives FreeSync back" count "$VT/adlx.log" "SetEnabled(1001, 1)" 2
check "no ADLX objects leaked" has "$VT/adlx.log" "leaked objects: 0"
echo "-- the fix is opt-in"
reset; cp "$T/amdadlx64.dll" "$SYS32/"
settings ""; applist flickertest.exe
start_tray
check "driver found, fix not switched on" has "$LOG" "amd 1 (FreeSync switch off)"
check "the driver library is closed again while the fix is not in use" has "$VT/adlx.log" "ADLXTerminate"
focus flickertest.exe 4
check "FreeSync is not touched" hasnt "$VT/adlx.log" "SetEnabled"
check "and the status says so" has "$LOG" "focus: flickertest.exe: listed, but the fix is switched off"
stop_tray
fi

if scenario 8; then
echo "== 8. AMD: killed while holding FreeSync off, next start repairs it"
reset; cp "$T/amdadlx64.dll" "$SYS32/"
settings "amd=1"; applist flickertest.exe
start_tray
focus flickertest.exe 3
check "holding" has "$VT/adlx_state.txt" "0"
kill_wine; sleep 2
check "still off after the kill" has "$VT/adlx_state.txt" "0"
start_tray
check "restart noticed the leftover" has "$LOG" "previous run ended while holding FreeSync off"
check "FreeSync is back on" has "$VT/adlx_state.txt" "1"
stop_tray
fi

if scenario 9; then
echo "== 9. AMD: old driver that turns down the current SDK version"
reset; cp "$T/amdadlx64.dll" "$SYS32/"
settings "amd=1"; applist flickertest.exe
tray_with MOCK_ADLX_MIN_VERSION_FAIL=1
focus flickertest.exe 3
check "fell back to the first SDK version" has "$VT/adlx.log" "ADLXInitialize(first)"
check "and still switched FreeSync off" has "$VT/adlx.log" "SetEnabled(1001, 0)"
stop_tray
fi

if scenario 10; then
echo "== 10. both drivers (a laptop with two graphics chips): each looks after its own displays"
reset; cp "$T/nvapi64.dll" "$T/amdadlx64.dll" "$SYS32/"
settings "amd=1"; applist flickertest.exe
start_tray
focus flickertest.exe 5 &
sleep 3
check "the NVIDIA display holds the floor" [ "$(floor)" = "16750" ]
check "the AMD display has FreeSync off" has "$VT/adlx_state.txt" "0"
check "the status names both" has "$LOG" "focus: flickertest.exe: refresh rate held steady, FreeSync held off"
wait; sleep 5
check "the floor came off" [ "$(floor)" = "20833" ]
check "FreeSync is back on" has "$VT/adlx_state.txt" "1"
stop_tray
fi

if scenario 11; then
echo "== 11. NVIDIA: a floor per program"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist "flickertest.exe 55" othertest.exe
start_tray
focus flickertest.exe 9 &
sleep 2.5
check "a program with its own floor of 55 Hz gets that" has "$VT/nvapi.log" "SetAdaptiveSyncData(80061082, off=0, interval=18182 us, revision 2)"
check "its status names the floor" has "$LOG" "focus: flickertest.exe: refresh rate kept at 55 Hz or more"
focus othertest.exe 5   # takes the focus while the first program still runs
wait
check "the next program wants a steady rate" has "$VT/nvapi.log" "interval=16750 us"
sleep 3
changed=$(grep -n "interval=16750 us" "$VT/nvapi.log" | head -1 | cut -d: -f1)
released=$(grep -n "interval=20833 us" "$VT/nvapi.log" | head -1 | cut -d: -f1)
check "the floor changed straight from one to the other, without a release in between" [ "${changed:-99}" -lt "${released:-0}" ]
focus flickertest.exe 8 &
sleep 2
printf 'flickertest.exe 50\r\nothertest.exe\r\n' > "$APPDATA/apps.txt"; sleep 4
check "a floor changed while the program has focus is applied at once" has "$VT/nvapi.log" "interval=20000 us"
wait
stop_tray
check "the display has its own range back" [ "$(floor)" = "20833" ]
echo "-- games: a display that goes down to 24 Hz by itself (60 Hz assumed as its full rate)"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist "flickertest.exe strong"
tray_with MOCK_NV_OWN_US=41667
focus flickertest.exe 3
check "\"strong\" holds three quarters of the full rate: 45 Hz" has "$VT/nvapi.log" "interval=22223 us"
focus othertest.exe 8 fullscreen &
sleep 2; hotkey; sleep 2
check "a program added while it runs fullscreen is taken for a game" has "$APPDATA/apps.txt" "othertest.exe game"
check "and gets half the full rate as its floor: 30 Hz" has "$VT/nvapi.log" "interval=33334 us"
check "the notification says what was chosen" has "$LOG" "notify: othertest.exe added as a game: while it has focus the refresh rate never drops below 30 Hz"
check "the list file explains the range of this display" has "$APPDATA/apps.txt" "between 25 and 60"
wait
stop_tray
check "the display has its own range back" [ "$(floor)" = "41667" ]
echo "-- games: a display whose range is too narrow for a game floor (48 to 60 Hz)"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
start_tray
focus othertest.exe 6 fullscreen &
sleep 2; hotkey; sleep 2
check "a fullscreen program is added" has "$APPDATA/apps.txt" "othertest.exe"
check "but with a steady rate, because a game floor would change nothing here" hasnt "$APPDATA/apps.txt" "othertest.exe game"
wait
stop_tray
fi

if scenario 12; then
echo "== 12. NVIDIA: the frame doubling driver setting (\"Reduce flicker in games near 60 fps\")"
# Wine's emulated display adapter has vendor id 0000; the app is told to take it for NVIDIA's.
CLASSKEY='HKLM\System\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}\0000'
value() { wine reg query "$CLASSKEY" /v vrrFrameSplitBehavior 2>/dev/null | tr -d '\r' | awk '/vrrFrameSplitBehavior/ {print $3}'; }
lfc_cmd() { (cd "$BIN" && wine "C:\\bin\\tool.exe" command 104); }   # the menu item
helper_done() { local before=$1; wait_for_more "driver setting: helper finished" "$before"; sleep 1; }
reset; cp "$T/nvapi64.dll" "$SYS32/"
wine reg delete "$CLASSKEY" /v vrrFrameSplitBehavior /f >/dev/null 2>&1
settings ""; applist chrome.exe "flickertest.exe 55"
tray_with FLICKERLESS_TEST_VENDOR=0000 FLICKERLESS_TEST_ANSWER=no
check "the adapter and its driver version are in the log" has "$LOG" "frame doubling setting absent (the driver's own)"
lfc_cmd; sleep 2
check "the menu item explains first, with what happens to the screen" has "$LOG" "all screens go black for a few seconds"
check "answering no changes nothing" [ -z "$(value)" ]
check "and starts no helper" hasnt "$LOG" "helper started"
stop_tray

tray_with FLICKERLESS_TEST_VENDOR=0000 FLICKERLESS_TEST_ANSWER=yes
n=$(lines "driver setting: helper finished"); lfc_cmd; helper_done "$n"
check "the helper ran with administrator rights" has "$LOG" "helper started with administrator rights: --lfc-set 80010055"
check "it wrote the value" [ "$(value)" = "0x80010055" ]
check "and restarted the driver, or said a restart of Windows is needed" grep -qE "helper: .*driver restart (done|not possible)" "$LOG"
check "the app knows the setting is wanted, and that there was none before" grep -q "lfcFix=1" "$APPDATA/settings.ini"
check "the value before is noted for the undo" has "$APPDATA/settings.ini" "lfcBefore=none"
check "a program with a floor was offered to be taken off the list" has "$LOG" "flickertest.exe (never below 55 Hz)"
check "and was, after a yes" hasnt "$APPDATA/apps.txt" "flickertest.exe"
check "a program without a floor stays" has "$APPDATA/apps.txt" "chrome.exe"
focus othertest.exe 5 fullscreen &
sleep 2; hotkey; sleep 2
check "the hotkey does not add a game while the setting covers games" hasnt "$APPDATA/apps.txt" "othertest.exe"
check "and says why" has "$LOG" "othertest.exe was not added"
wait
stop_tray

echo "-- a driver update removed the value"
wine reg delete "$CLASSKEY" /v vrrFrameSplitBehavior /f >/dev/null 2>&1
tray_with FLICKERLESS_TEST_VENDOR=0000 FLICKERLESS_TEST_ANSWER=no
check "noticed, and offered to set it again" count "$LOG" "that reset \"Reduce flicker in games near 60 fps\"" 1
stop_tray
tray_with FLICKERLESS_TEST_VENDOR=0000 FLICKERLESS_TEST_ANSWER=no
check "but only once for that driver version" count "$LOG" "that reset \"Reduce flicker in games near 60 fps\"" 1
stop_tray

echo "-- undo puts back what was there before"
# (Wine rebuilds the adapter's key when its desktop starts, so values go in after the start.)
settings ""; applist chrome.exe
tray_with FLICKERLESS_TEST_VENDOR=0000 FLICKERLESS_TEST_ANSWER=yes
wine reg add "$CLASSKEY" /v vrrFrameSplitBehavior /t REG_DWORD /d 2147483698 /f >/dev/null 2>&1
n=$(lines "driver setting: helper finished"); lfc_cmd; helper_done "$n"
check "set over someone's own value" [ "$(value)" = "0x80010055" ]
check "which is noted" has "$APPDATA/settings.ini" "lfcBefore=80000032"
n=$(lines "driver setting: helper finished"); lfc_cmd; helper_done "$n"
check "the undo asked first" has "$LOG" "Go back to the NVIDIA driver's own frame doubling?"
check "and wrote the earlier value back" [ "$(value)" = "0x80000032" ]
check "the setting is no longer wanted" grep -q "lfcFix=0" "$APPDATA/settings.ini"
stop_tray
wine reg delete "$CLASSKEY" /v vrrFrameSplitBehavior /f >/dev/null 2>&1
settings "lfcFix=1"; applist chrome.exe
tray_with FLICKERLESS_TEST_VENDOR=0000 FLICKERLESS_TEST_ANSWER=yes
wine reg add "$CLASSKEY" /v vrrFrameSplitBehavior /t REG_DWORD /d 2147549269 /f >/dev/null 2>&1
sleep 1
n=$(lines "driver setting: helper finished"); lfc_cmd; helper_done "$n"
check "undo of a value set before the app noted one: deleted, back to the driver's own" [ -z "$(value)" ]
stop_tray
fi

if scenario 13; then
echo "== 13. Flickerless: the fixes not yet tested on hardware stay hidden unless experimental=1"
CLASSKEY='HKLM\System\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}\0000'
reset; cp "$T/nvapi64.dll" "$T/amdadlx64.dll" "$SYS32/"
wine reg delete "$CLASSKEY" /v vrrFrameSplitBehavior /f >/dev/null 2>&1
printf '[settings]\r\nwelcomed=1\r\namd=1\r\n' > "$APPDATA/settings.ini"; applist flickertest.exe
tray_with FLICKERLESS_TEST_VENDOR=0000 FLICKERLESS_TEST_ANSWER=yes
check "the AMD driver is not used, even with amd=1 in the settings" has "$LOG" "nvidia 1 (refresh floor on), amd 0"
check "the AMD driver library was never loaded" hasnt "$VT/adlx.log" "ADLXInitialize"
check "the frame doubling setting is not even read" hasnt "$LOG" "driver setting:"
(cd "$BIN" && wine "C:\\bin\\tool.exe" command 104); sleep 2   # its tray menu item, sent all the same
check "and its menu command does nothing" hasnt "$LOG" "question:"
check "nothing was written to the driver's settings" [ -z "$(wine reg query "$CLASSKEY" /v vrrFrameSplitBehavior 2>/dev/null | grep vrrFrame)" ]
(cd "$BIN" && wine "C:\\bin\\tool.exe" command 103); sleep 1   # the AMD menu item
check "the AMD menu command does nothing either" hasnt "$VT/adlx.log" "SetEnabled"
focus flickertest.exe 3
check "the NVIDIA refresh floor works as before" has "$LOG" "focus: flickertest.exe: refresh rate held steady"
stop_tray
check "experimental is not written to the settings when off" hasnt "$APPDATA/settings.ini" "experimental"
fi

if scenario 14; then
echo "== 14. Flickerless: the games window finds installed games and the ones added by exe, all switched off"
C=$WORK/prefix/drive_c
mkfile() { mkdir -p "$(dirname "$1")"; head -c "${2:-1000}" /dev/zero > "$1"; }
rm -rf "$C/Steam" "$C/MyGames"
mkdir -p "$C/Steam/steamapps"
printf '"libraryfolders"\n{\n\t"0"\n\t{\n\t\t"path"\t\t"C:\\\\Steam"\n\t}\n}\n' > "$C/Steam/steamapps/libraryfolders.vdf"
printf '"AppState"\n{\n\t"appid"\t\t"1332010"\n\t"name"\t\t"Stray"\n\t"installdir"\t\t"Stray"\n}\n' > "$C/Steam/steamapps/appmanifest_1332010.acf"
mkfile "$C/Steam/steamapps/common/Stray/Stray.exe" 300000
mkfile "$C/Steam/steamapps/common/Stray/Hk_project/Binaries/Win64/Stray-Win64-Shipping.exe" 9000000
printf '"AppState"\n{\n\t"appid"\t\t"228980"\n\t"name"\t\t"Steamworks Common Redistributables"\n\t"installdir"\t\t"Shared"\n}\n' > "$C/Steam/steamapps/appmanifest_228980.acf"
mkfile "$C/Steam/steamapps/common/Shared/_CommonRedist/vcredist_x64.exe"
wine reg add 'HKCU\Software\Valve\Steam' /v SteamPath /t REG_SZ /d 'c:/steam' /f >/dev/null 2>&1
# games the user added by their exe; the last one has been deleted since
mkfile "$C/MyGames/WoW Forever/Wow.exe" 30000000
mkfile "$C/MyGames/WoW Forever/Launcher.exe" 4000000
mkfile "$C/MyGames/Hades/Hades.exe" 20000000
# one the user also added from Steam's own folder: theirs wins, no second row
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings 'gameExes=C:\MyGames\WoW Forever\Wow.exe|C:\MyGames\Hades\Hades.exe|C:\Steam\steamapps\common\Stray\Stray.exe|C:\Gone\gone.exe
gameFolders=C:\MyGames'; applist chrome.exe
start_tray
wait_for_more "game(s) found in" 0   # the games are looked up at start, for notifications
scans=$(lines "game(s) found in")
(cd "$BIN" && wine "C:\\bin\\tool.exe" command 108)   # "Open Flickerless" in the tray menu
wait_for_more "window opened" 0
wait_for_more "game(s) found in" "$scans"   # and the window looks again
check "the window opened" has "$LOG" "window opened"
check "Steam's library was read, without its runtime package" has "$LOG" "games: Steam, 1 library, 1 game(s)"
check "a game the user added is listed" has "$LOG" "games: added WoW Forever (wow.exe)"
check "each added exe is one game" has "$LOG" "games: added Hades (hades.exe)"
check "an added exe that was deleted since is skipped" has "$LOG" "games: added C:\\Gone\\gone.exe is not there any more"
check "the user's pick wins over Steam's for the same game: one row each" has "$LOG" "games: 3 game(s) found"
check "folders are not looked through any more" hasnt "$LOG" "games: folder"
check "games start switched off: nothing was added to the list" [ "$(grep -vc '^#' "$APPDATA/apps.txt")" = 1 ]
check "the added games are kept in the settings" has "$APPDATA/settings.ini" "gameExes=C:\\MyGames\\WoW Forever\\Wow.exe|"
check "and the old folder setting is gone" hasnt "$APPDATA/settings.ini" "gameFolders"
before=$(lines "started:")
(cd "$BIN" && run "$WINE" "C:\\bin\\Flickerless.exe"); sleep 2   # started again, from the Start menu say
check "a second start does not run a second copy" [ "$(lines "started:")" = "$before" ]
check "it brings the running one's window to the front instead" has "$LOG" "window brought to the front"
stop_tray
check "closing the app with the window open is clean" has "$LOG" "stopped after"
fi

if scenario 15; then
echo "== 15. Flickerless: the flicker test holds the floor while it has focus, and Space switches it"
testkey() { (cd "$BIN" && wine "C:\\bin\\tool.exe" testkey "$1"); }
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist chrome.exe
start_tray
n=$(lines "flicker test: started")
(cd "$BIN" && wine "C:\\bin\\tool.exe" command 109)   # "Flicker test..." in the tray menu
wait_for_more "flicker test: started" "$n"; sleep 2
check "the test runs with tearing allowed, so VRR follows each frame" has "$LOG" "tearing allowed"
check "with the test in front, the refresh floor goes on" has "$LOG" "focus: flicker test: refresh rate held steady"
check "the driver holds it" [ "$(floor)" = "16750" ]
testkey 32; sleep 3
check "Space switches the fix off for the test" has "$LOG" "focus: flicker test: fix off, VRR follows the frame rate"
check "and the display gets its own range back" [ "$(floor)" = "20833" ]
testkey 32; sleep 1.5
check "Space again puts it back" [ "$(floor)" = "16750" ]
testkey 50; sleep 0.5
check "the number keys change the pattern" has "$LOG" "flicker test: pattern Loading-screen bursts"
testkey 27; sleep 3.5
check "Esc ends the test" has "$LOG" "flicker test: ended"
check "and the floor comes off after it" [ "$(floor)" = "20833" ]
check "the list was never touched by the test" [ "$(grep -vc '^#' "$APPDATA/apps.txt")" = 1 ]
stop_tray
fi

if scenario 16; then
echo "== 16. Flickerless: updates from GitHub releases (with a fake release instead of the network)"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist chrome.exe
REL=$WORK/prefix/drive_c/release
mkdir -p "$REL"
cp "$BIN/Flickerless.exe" "$REL/new.exe"
SUM=$(sha256sum "$REL/new.exe" | cut -d' ' -f1)
release() {   # release <tag> <sha256>: GitHub's answer about the latest release
    printf '{"tag_name":"%s","draft":false,"prerelease":false,"assets":[{"name":"Flickerless.exe","digest":"sha256:%s","browser_download_url":"https://github.com/LankyFranky89/flickerless/releases/download/%s/Flickerless.exe"}]}' \
        "$1" "$2" "$1" > "$REL/latest.json"
}
# a release with a wrong checksum: refused, nothing changes
release v9.9.0 0000000000000000000000000000000000000000000000000000000000000000
cp "$BIN/Flickerless.exe" "$REL/before.exe"
tray_with FLICKERLESS_TEST_RELEASE='C:\release\latest.json' FLICKERLESS_TEST_DOWNLOAD='C:\release\new.exe'
n=$(lines "update: latest release")
wait_for_more "update: latest release" "$n"; wait_for_more "update: latest release" "$n"   # the first look is 20 s after start
check "the check found the newer release" has "$LOG" "update: latest release v9.9.0, this is 1.2.0: newer"
check "one notification says so" [ "$(lines "notify: Flickerless 9.9.0 is available")" = 1 ]
(cd "$BIN" && wine "C:\\bin\\tool.exe" command 110); sleep 3   # "Update to v9.9.0" in the tray menu
check "a download that does not match the checksum is refused" has "$LOG" "does not match GitHub's checksum"
check "and the exe is untouched" cmp -s "$BIN/Flickerless.exe" "$REL/before.exe"
check "no leftovers next to it" [ ! -e "$BIN/Flickerless.new.exe" ] && [ ! -e "$BIN/Flickerless.old.exe" ]
stop_tray
# the right checksum: installed, and the new copy takes over
release v9.9.0 "$SUM"
printf 'MZ not really a program' > "$REL/bogus.exe"
tray_with FLICKERLESS_TEST_RELEASE='C:\release\latest.json' FLICKERLESS_TEST_DOWNLOAD='C:\release\new.exe'
n=$(lines "update: latest release"); wait_for_more "update: latest release" "$n"; wait_for_more "update: latest release" "$n"
check "no second notification for the same version" [ "$(lines "notify: Flickerless 9.9.0 is available")" = 1 ]
started=$(lines "started:"); stopped=$(lines "stopped after")
(cd "$BIN" && wine "C:\\bin\\tool.exe" command 110)
wait_for_more "stopped after" "$stopped"
check "the update was checked and installed" has "$LOG" "update: checksum matches"
check "the old copy exited to make way" [ "$(lines "stopped after")" -gt "$stopped" ]
wait_for_more "started:" "$started"; sleep 2
check "the new copy started by itself" [ "$(lines "started:")" -gt "$started" ]
check "the old exe was removed once the new one ran" [ ! -e "$BIN/Flickerless.old.exe" ]
check "the new exe is in place" cmp -s "$BIN/Flickerless.exe" "$REL/new.exe"
stop_tray
# a download that is not a Windows program: refused
cp "$BIN/Flickerless.exe" "$REL/before.exe"
rm -f "$APPDATA/settings.ini"; settings ""
release v9.9.1 ""
sed -i 's/"digest":"sha256:",//' "$REL/latest.json"   # no checksum given, so only the file itself can be checked
tray_with FLICKERLESS_TEST_RELEASE='C:\release\latest.json' FLICKERLESS_TEST_DOWNLOAD='C:\release\bogus.exe'
n=$(lines "update: latest release"); wait_for_more "update: latest release" "$n"; wait_for_more "update: latest release" "$n"
(cd "$BIN" && wine "C:\\bin\\tool.exe" command 110); sleep 3
check "a download that is not a 64-bit Windows program is refused" has "$LOG" "is not a 64-bit Windows program; nothing was changed"
check "and the exe is untouched" cmp -s "$BIN/Flickerless.exe" "$REL/before.exe"
stop_tray
fi

if scenario 17; then
echo "== 17. Flickerless: a notification when the fix starts and stops, by the game's name"
C=$WORK/prefix/drive_c
rm -rf "$C/MyGames"; mkdir -p "$C/MyGames/Flicker Test Game"
head -c 2000000 /dev/zero > "$C/MyGames/Flicker Test Game/flickertest.exe"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings 'gameExes=C:\MyGames\Flicker Test Game\flickertest.exe'; applist flickertest.exe
start_tray
n=$(lines "games: "); wait_for_more "game(s) found in" 0; sleep 1   # the games are looked up at start, for their names
focus flickertest.exe 3
sleep 2.5
check "a notification when the fix starts, with the game's name" has "$LOG" "notify: Fix on for Flicker Test Game:"
check "and one when it stops" has "$LOG" "notify: Fix off: Flicker Test Game no longer has focus."
focus flickertest.exe 2
sleep 2.5
check "not again for the same game within a minute (alt-tabbing)" [ "$(lines "notify: Fix on for Flicker Test Game")" = 1 ]
stop_tray
settings 'gameExes=C:\MyGames\Flicker Test Game\flickertest.exe
notifyFix=0'; applist othertest.exe
start_tray
focus othertest.exe 3; sleep 2.5
check "none when switched off in Settings" hasnt "$LOG" "notify: Fix on for othertest.exe"
stop_tray
fi

if scenario 18; then
echo "== 18. Flickerless: a game's own name, given by the user, is kept and used"
C=$WORK/prefix/drive_c
rm -rf "$C/MyGames"; mkdir -p "$C/MyGames/_forever_"
head -c 2000000 /dev/zero > "$C/MyGames/_forever_/flickertest.exe"
reset; cp "$T/nvapi64.dll" "$SYS32/"
printf '[settings]\r\nwelcomed=1\r\ngameExes=C:\\MyGames\\_forever_\\flickertest.exe\r\n[names]\r\nc:\\mygames\\_forever_=My Own Name\r\n' > "$APPDATA/settings.ini"
applist flickertest.exe
start_tray
wait_for_more "game(s) found in" 0; sleep 1
focus flickertest.exe 3; sleep 2.5
check "the notification uses the name the user gave" has "$LOG" "notify: Fix on for My Own Name:"
stop_tray
check "saving the settings keeps the names" has "$APPDATA/settings.ini" "c:\\mygames\\_forever_=My Own Name"
printf '[settings]\r\nwelcomed=1\r\ngameExes=C:\\MyGames\\_forever_\\flickertest.exe\r\n' > "$APPDATA/settings.ini"
start_tray
wait_for_more "game(s) found in" 1; sleep 1
focus flickertest.exe 3; sleep 2.5
check "without one, a folder like _forever_ is named after the folder it is in" has "$LOG" "notify: Fix on for MyGames (forever):"
stop_tray
fi

# ---- from upstream 1.2.0 (their scenarios 14 to 18)
if scenario 19; then
echo "== 19. NVIDIA: the driver library stays loaded for a while after use, not loaded anew for every visit"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
tray_with FLICKERLESS_TEST_NVAPI_IDLE_MS=6000
focus flickertest.exe 2; sleep 3
check "the floor came off" [ "$(floor)" = "20833" ]
check "but the driver library is still loaded" loaded
focus flickertest.exe 2; sleep 3
check "the next visit did not load and start the driver again" count "$VT/nvapi.log" "Initialize" 1
sleep 14
check "unloaded once nothing used it for a while" unloaded
stop_tray
fi

if scenario 20; then
echo "== 20. NVIDIA: what a display is owed is given back when the displays change or the PC wakes up"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
start_tray
focus flickertest.exe 3 &
sleep 2
check "holding" [ "$(floor)" = "16750" ]
printf 0 > "$VT/nvsync.txt"   # G-SYNC switched off while the floor is held
wait; sleep 3
check "with G-SYNC off the floor cannot come off: the display is still owed" has "$APPDATA/settings.ini" "nvidiaFloorHeld=2147881090"
printf 1 > "$VT/nvsync.txt"
displaychange; sleep 2
check "after the display change it came off" [ "$(floor)" = "20833" ]
check "and nothing is owed any more" hasnt "$APPDATA/settings.ini" "nvidiaFloorHeld=2147881090"
focus flickertest.exe 3 &
sleep 2
printf 0 > "$VT/nvsync.txt"
wait; sleep 3
check "owed again" has "$APPDATA/settings.ini" "nvidiaFloorHeld=2147881090"
printf 1 > "$VT/nvsync.txt"
resume; sleep 2
check "waking from sleep is noticed" has "$LOG" "resumed from sleep"
check "and the floor came off then" [ "$(floor)" = "20833" ]
echo "-- G-SYNC switched on while a listed program has focus"
printf 0 > "$VT/nvsync.txt"
focus flickertest.exe 8 &
sleep 2
check "G-SYNC off: nothing held" [ "$(floor)" = "20833" ]
printf 1 > "$VT/nvsync.txt"
displaychange; sleep 2
check "G-SYNC on: the floor goes on without a focus change" [ "$(floor)" = "16750" ]
wait
stop_tray
check "and comes off at exit" [ "$(floor)" = "20833" ]
fi

if scenario 21; then
echo "== 21. NVIDIA: a driver that does not answer at first (at logon, or while it restarts)"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings "overlay=1"; applist flickertest.exe
printf x > "$VT/nvinitfail.txt"
start_tray
check "the driver did not start" has "$LOG" "NvAPI_Initialize returned -1"
check "so there is no fix for now" has "$LOG" "nvidia 0 ("
focus flickertest.exe 2
check "a listed game while the driver does not answer: orange dot" has "$LOG" "tray icon: cannot work now (orange dot)"
check "and in the overlay" has "$LOG" "overlay: orange dot, not reducing flicker"
rm -f "$VT/nvinitfail.txt"
sleep 17   # asked again 10 seconds after the start, on the next 5 second tick
check "it was asked again later and answers" has "$LOG" "nvidia: the driver answers again"
focus flickertest.exe 3
check "and the floor works" has "$VT/nvapi.log" "interval=16750 us"
stop_tray
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
printf x > "$VT/nvinitfail.txt"
start_tray
rm -f "$VT/nvinitfail.txt"
displaychange; sleep 2
check "a display change (as when the driver restarts) asks at once" has "$LOG" "nvidia: the driver answers"
stop_tray
fi

if scenario 22; then
echo "== 22. NVIDIA: a display that keeps refusing the floor is not asked forever"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
start_tray
focus flickertest.exe 40 &
sleep 2
check "holding" [ "$(floor)" = "16750" ]
printf x > "$VT/nvrefuse.txt"; rm -f "$VT/nvfloor.txt"   # the driver dropped the floor and refuses it now
sleep 25
check "it tried to put the floor back" has "$LOG" "the driver dropped the floor"
check "and gave up after three tries" has "$LOG" "did not take the floor back 3 times in a row"
n=$(lines "the driver dropped the floor")
sleep 8
check "it does not keep trying" [ "$(lines "the driver dropped the floor")" = "$n" ]
rm -f "$VT/nvrefuse.txt"
wait; sleep 3
check "the display is still given its own range back" [ "$(floor)" = "20833" ]
stop_tray
fi

if scenario 23; then
echo "== 23. NVIDIA: a noted range the display no longer has (changed with CRU, or another monitor)"
reset; cp "$T/nvapi64.dll" "$SYS32/"
printf 16750 > "$VT/nvfloor.txt"
settings $'nvidiaFloorHeld=2147881090\r\nnvidiaOwnInterval=2147881090:33334'; applist flickertest.exe
start_tray
check "the noted interval was refused" has "$LOG" "no longer accepts its noted 33334 us"
check "the longest one the driver accepts was found" grep -qE "it accepts at most 208(2[3-9]|3[0-5]) us" "$LOG"
check "and the floor came off" floor_near 20823 20835
check "nothing owed any more" hasnt "$APPDATA/settings.ini" "nvidiaFloorHeld=2147881090"
stop_tray
echo "-- a display seen without a floor of ours replaces a stale note"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings "nvidiaOwnInterval=2147881090:33334"; applist flickertest.exe
start_tray
check "the note now has what the display reports" has "$APPDATA/settings.ini" "nvidiaOwnInterval=2147881090:20833"
stop_tray
fi


if scenario 24; then
echo "== 24. Monitors: a screen switched off gets no floor"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings "screensOff=2147881090"; applist flickertest.exe
start_tray
focus flickertest.exe 3
check "a listed program on a screen switched off: the log says why" has "$LOG" "flickertest.exe: listed, but its screen is switched off in Monitors"
check "and the display was not touched" hasnt "$VT/nvapi.log" "SetAdaptiveSyncData"
check "the tray icon stays plain (it was switched off on purpose)" hasnt "$LOG" "orange dot"
stop_tray
check "the setting is kept" has "$APPDATA/settings.ini" "screensOff=2147881090"
settings ""; applist flickertest.exe
start_tray
focus flickertest.exe 3
check "with the screen on again the floor goes on" has "$VT/nvapi.log" "SetAdaptiveSyncData(80061082, off=0, interval=16750 us, revision 2)"
stop_tray
fi

if scenario 25; then
echo "== 25. In-game overlay: the live refresh rate over a listed game"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings "overlayExes=flickertest.exe"; applist flickertest.exe
tray_with FLICKERLESS_TEST_VSYNC=187
focus flickertest.exe 3
check "the overlay showed on the game's screen with the live rate" has "$LOG" "overlay: shown on \\\\.\\DISPLAY1: 187 Hz"
check "with a green dot and the setting while flicker is reduced" has "$LOG" "overlay: green dot, steady 60 Hz"
check "the vsync events were read while it showed" has "$LOG" "overlay: reading vsync events (test: 187 Hz)"
sleep 1.5
check "and it was hidden when the game lost focus" has "$LOG" "overlay: hidden"
stop_tray
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings "overlayExes=flickertest.exe"; applist flickertest.exe
tray_with FLICKERLESS_TEST_VSYNC=denied
focus flickertest.exe 3
check "without permission it says so in the overlay" has "$LOG" "overlay: shown on \\\\.\\DISPLAY1: -- Hz"
check "and the log says why" has "$LOG" "not an administrator or Performance Log User"
stop_tray
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
start_tray
focus flickertest.exe 3
check "with the overlay switched off for it (the default) nothing shows" hasnt "$LOG" "overlay: shown"
check "and no vsync events are read" hasnt "$LOG" "reading vsync events"
stop_tray
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings "overlayExes=othertest.exe"; applist flickertest.exe
tray_with FLICKERLESS_TEST_VSYNC=187
focus flickertest.exe 3
check "on for another program only: not over this one" hasnt "$LOG" "overlay: shown"
focus othertest.exe 3
check "over a program whose fix is off it shows, and says so" has "$LOG" "overlay: no dot, flicker reduction off"
stop_tray
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings "overlay=1"; applist flickertest.exe chrome.exe
start_tray; stop_tray
check "the old switch for all becomes one per listed game, not for browsers" grep -qE "^overlayExes=flickertest.exe.?$" "$APPDATA/settings.ini"
fi

if scenario 26; then
echo "== 26. What must not get lost or stuck (code review, December 2026)"
# names and paths with letters outside ASCII survive a load and a save
reset; applist flickertest.exe
printf '[settings]\r\nwelcomed=1\r\ngameExes=C:\\Spill\\Bl\303\245b\303\246r\\sj\303\270.exe\r\n[names]\r\nc:\\spill\\bl\303\245b\303\246r=Bl\303\245b\303\246r\r\n' > "$APPDATA/settings.ini"
start_tray; stop_tray
check "a game's name with Norwegian letters survives" has "$APPDATA/settings.ini" "=Blåbær"
check "and so does its path" has "$APPDATA/settings.ini" "\\Blåbær\\sjø.exe"
printf '[settings]\r\nwelcomed=1\r\n[names]\r\nc:\\spill\\gr\370t=Gr\370t\r\n' > "$APPDATA/settings.ini"   # as 1.1.0 wrote it
start_tray; stop_tray
check "a file from 1.1.0, in the Windows code page, is read right too" has "$APPDATA/settings.ini" "=Grøt"
# an editor that saves by deleting and renaming: apps.txt is gone for a moment
reset; settings ""; applist flickertest.exe mygame.exe
start_tray
rm -f "$APPDATA/apps.txt"; sleep 7
check "a missing apps.txt is not replaced by the default list" [ ! -e "$APPDATA/apps.txt" ]
applist flickertest.exe mygame.exe third.exe; sleep 7
check "and the list is read when it is back" has "$LOG" "app list reloaded, 3 programs"
stop_tray
# G-SYNC that comes on without Windows announcing a display change
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
printf 0 > "$VT/nvsync.txt"
start_tray
focus flickertest.exe 3
check "G-SYNC off: left alone" hasnt "$VT/nvapi.log" "SetAdaptiveSyncData"
printf 1 > "$VT/nvsync.txt"
focus flickertest.exe 4
check "G-SYNC on since: the game gets the floor the next time it is in front" has "$VT/nvapi.log" "interval=16750 us"
stop_tray
fi

if scenario 27; then
echo "== 27. Updates: a repository without a release is not \"no connection\""
reset; settings ""; applist flickertest.exe
tray_with FLICKERLESS_TEST_RELEASE=none
sleep 22   # the first check comes 20 seconds after the start
check "it says that there is no release yet" has "$LOG" "update: No release has been published on GitHub yet."
stop_tray
fi

kill_wine
echo
if [ $FAILED -eq 0 ]; then echo "all end-to-end checks passed"; else echo "$FAILED check(s) FAILED (work dir kept: $WORK)"; exit 1; fi
