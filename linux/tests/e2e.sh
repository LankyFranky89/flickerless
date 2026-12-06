#!/bin/bash
# Flickerless for Linux: end-to-end test. Runs the real program on its own D-Bus session,
# with no screen (Qt's offscreen platform), a stand-in kscreen-doctor that keeps each
# screen's VRR policy in a file, and fake games: a native one, and a "Proton" one whose
# process is wine64-preloader with the Windows exe in its command line. Focus changes are
# sent the way the KWin script sends them.
#   bash linux/tests/e2e.sh        (after building linux/build)
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
APP=$ROOT/build/flickerless
[ -x "$APP" ] || { echo "build linux/build first"; exit 1; }
if [ -z "${DBUS_SESSION_BUS_ADDRESS:-}" ] || [ -z "${FLK_INNER:-}" ]; then
    exec env FLK_INNER=1 dbus-run-session -- bash "$0" "$@"
fi

WORK=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null; rm -rf "$WORK"' EXIT
export FLICKERLESS_CONFIG=$WORK/config HOME=$WORK/home QT_QPA_PLATFORM=offscreen XDG_CONFIG_HOME=$WORK/home/.config
mkdir -p "$FLICKERLESS_CONFIG" "$HOME" "$WORK/bin"
LOG=$FLICKERLESS_CONFIG/log.txt
FAILED=0
check() { local what=$1; shift; if "$@"; then echo "  ok    $what"; else echo "  FAIL  $what"; FAILED=1; fi; }
has() { grep -qF -- "$2" "$1" 2>/dev/null; }
hasnt() { ! grep -qF -- "$2" "$1" 2>/dev/null; }
lines() { local n; n=$(grep -cF -- "$1" "$LOG" 2>/dev/null); echo "${n:-0}"; }
policy() { cat "$WORK/policy-$1"; }
wait_for() { for _ in $(seq 1 50); do [ "$(lines "$1")" -gt "${2:-0}" ] && return 0; sleep 0.1; done; return 1; }

# kscreen-doctor: two screens; DP-1 can do VRR (policy automatic), HDMI-A-1 cannot
echo 2 > "$WORK/policy-DP-1"; echo 0 > "$WORK/policy-HDMI-A-1"
cat > "$WORK/bin/kscreen-doctor" <<EOF
#!/bin/bash
if [ "\$1" = -j ]; then
  printf '{"outputs":[{"name":"DP-1","enabled":true,"capabilities":3,"vrrPolicy":%s,"currentModeId":"1","modes":[{"id":"1","refreshRate":240.0}]},' "\$(cat $WORK/policy-DP-1)"
  printf '{"name":"HDMI-A-1","enabled":true,"capabilities":1,"vrrPolicy":%s,"currentModeId":"2","modes":[{"id":"2","refreshRate":60.0}]}]}\n' "\$(cat $WORK/policy-HDMI-A-1)"
  exit 0
fi
IFS=. read -r _ screen _ word <<< "\$1"
case "\$word" in never) n=0;; always) n=1;; automatic) n=2;; *) exit 1;; esac
echo \$n > "$WORK/policy-\$screen"; echo "\$1" >> "$WORK/calls"
EOF
chmod +x "$WORK/bin/kscreen-doctor"
export PATH=$WORK/bin:$PATH

# fake games: a program that only waits, under the names games run as
cat > "$WORK/wait.c" <<'EOF'
#include <unistd.h>
int main(void) { for (;;) pause(); }
EOF
cc -o "$WORK/bin/celeste" "$WORK/wait.c" && cp "$WORK/bin/celeste" "$WORK/bin/wine64-preloader" && cp "$WORK/bin/celeste" "$WORK/bin/firefox"
"$WORK/bin/celeste" & CELESTE=$!
"$WORK/bin/wine64-preloader" 'Z:\home\u\Games\ELDEN RING\Game\eldenring.exe' & ELDEN=$!
"$WORK/bin/firefox" & DESKTOP=$!

focus() { dbus-send --session --type=method_call --dest=io.github.lankyfranky89.Flickerless /Flickerless io.github.lankyfranky89.Flickerless.Focus int32:$1 string:"$2"; }
start() { ("$APP" --tray > "$WORK/out.txt" 2>&1 &) ; wait_for "started:" "${1:-0}"; sleep 0.5; }

printf 'celeste\neldenring.exe\n' > "$FLICKERLESS_CONFIG/apps.txt"
printf '[settings]\nwelcomed=true\n' > "$FLICKERLESS_CONFIG/settings.ini"

echo "== 1. a listed native game in front: VRR off on its screen, back on after it"
start
check "it started" has "$LOG" "started: Flickerless for Linux"
focus $CELESTE DP-1; sleep 0.5
check "the native game is recognised by its program" has "$LOG" "focus: celeste: VRR off while it has focus"
check "VRR is off on its screen" [ "$(policy DP-1)" = 0 ]
check "the screen's own policy is kept in the settings" has "$FLICKERLESS_CONFIG/settings.ini" "DP-1=2"
check "a notification says so" has "$LOG" "notify: VRR off for celeste while it has focus."
focus $DESKTOP DP-1; sleep 0.5
check "not at once after it loses focus (alt-tab)" [ "$(policy DP-1)" = 0 ]
sleep 1.6
check "1.5 s later, the screen's own policy is back" [ "$(policy DP-1)" = 2 ]
check "and nothing is owed any more" hasnt "$FLICKERLESS_CONFIG/settings.ini" "DP-1=2"

echo "== 2. a Proton game is recognised by its Windows exe"
focus $ELDEN DP-1; sleep 0.5
check "wine64-preloader with eldenring.exe counts as eldenring.exe" has "$LOG" "focus: eldenring.exe: VRR off while it has focus"
check "VRR off" [ "$(policy DP-1)" = 0 ]
focus $DESKTOP DP-1; sleep 2

echo "== 3. a screen without VRR is left alone; a program not on the list changes nothing"
focus $CELESTE HDMI-A-1; sleep 0.5
check "nothing is done on a screen that cannot do VRR" [ "$(policy HDMI-A-1)" = 0 ]
check "not even asked" hasnt "$WORK/calls" "HDMI-A-1"
focus $DESKTOP DP-1; sleep 2
n=$(wc -l < "$WORK/calls")
focus $DESKTOP DP-1; sleep 0.5
check "firefox is not on the list: no change" [ "$(wc -l < "$WORK/calls")" = "$n" ]
check "and the log says what had focus" has "$LOG" "focus: firefox"

echo "== 4. quitting while the fix is on puts VRR back"
focus $CELESTE DP-1; sleep 0.5
check "VRR off" [ "$(policy DP-1)" = 0 ]
"$APP" --quit; sleep 1.5
check "quit cleanly" has "$LOG" "stopped"
check "VRR back as it was" [ "$(policy DP-1)" = 2 ]

echo "== 5. after a crash, the next start puts VRR back"
start 1
focus $CELESTE DP-1; sleep 0.5
check "VRR off" [ "$(policy DP-1)" = 0 ]
pkill -9 -f "$APP"; sleep 0.5
check "after the crash it stays off (nobody to put it back)" [ "$(policy DP-1)" = 0 ]
start 2
check "the next start puts it back" [ "$(policy DP-1)" = 2 ]
check "and says why" has "$LOG" "left over from a run that did not end cleanly"

echo "== 6. a second start shows the running one's window; the fix can be switched off"
opened=$(lines "window opened")
"$APP"; sleep 1
check "the running one opened its window" [ "$(lines "window opened")" -gt "$opened" ]
check "only one copy runs" [ "$(pgrep -fc "$APP")" = 1 ]
sed -i 's/^fixOn=.*//' "$FLICKERLESS_CONFIG/settings.ini"
"$APP" --quit; sleep 1
printf '[settings]\nwelcomed=true\nfixOn=false\n' > "$FLICKERLESS_CONFIG/settings.ini"
start 3
focus $CELESTE DP-1; sleep 0.5
check "with the fix switched off, VRR stays on" [ "$(policy DP-1)" = 2 ]
"$APP" --quit; sleep 1

echo
[ $FAILED = 0 ] && echo "all Linux end-to-end checks passed" || echo "some Linux end-to-end checks FAILED"
exit $FAILED
