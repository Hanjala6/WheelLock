#!/usr/bin/env bash
# End-to-end test: runs the real WheelLock.exe under Wine on a virtual X display,
# sends real mouse input with xdotool, and checks what a normal app window
# (wheel_probe.exe) actually receives.
#
# Needs: wine (64-bit), Xvfb, xdotool, mingw (to build the probe).
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
EXE=${EXE:-$ROOT/dist/WheelLock.exe}
PROBE=${PROBE:-$ROOT/build/wheel_probe.exe}
WINE=${WINE:-/usr/lib/wine/wine64}
export DISPLAY=${DISPLAY:-:99}
export WINEDEBUG=${WINEDEBUG:--all}
export WINEPREFIX=${WINEPREFIX:-/root/.wine-wl5}
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/0}
[ -x /usr/lib/wine/wineserver64 ] && export WINESERVER=${WINESERVER:-/usr/lib/wine/wineserver64}

LOGDIR=$(mktemp -d /tmp/wltest.XXXX)
PASS=0; FAIL=0
pass() { echo "  PASS  $1"; PASS=$((PASS+1)); }
fail() { echo "  FAIL  $1"; echo "        got: $(echo "$2" | tr '\n' ' ')"; FAIL=$((FAIL+1)); }

winpath() { echo "Z:${1//\//\\}"; }
lines()   { wc -l < "$1"; }
since()   { tail -n +"$(( $2 + 1 ))" "$1" | tr -d '\r' | cut -d' ' -f2- ; }   # events after line N, no timestamps
settle()  { sleep "${1:-0.6}"; }

# expect <description> <log> <from-line> <expected events, one per line>
expect() {
    local desc=$1 log=$2 from=$3 want=$4 got
    settle 0.5
    got=$(since "$log" "$from")
    if [ "$got" == "$want" ]; then pass "$desc"; else fail "$desc" "$got"; fi
}

wl_count()   { ps -eo stat=,args= | awk '$1 !~ /^Z/ && /WheelLock\.exe/ && !/awk/' | wc -l; }   # ignores zombies
wl_running() { [ "$(wl_count)" -gt 0 ]; }
start_wl()   { ( "$WINE" "$EXE" >/dev/null 2>&1 & ); for _ in $(seq 1 50); do wl_running && break; sleep 0.1; done; sleep 1.5; }
stop_wl()    { "$WINE" "$EXE" --quit >/dev/null 2>&1; for _ in $(seq 1 50); do wl_running || break; sleep 0.1; done; }

start_probe() {   # <log> [menu]
    rm -f "$1"
    ( "$WINE" "$PROBE" "$(winpath "$1")" ${2:-} >/dev/null 2>&1 & )
    for _ in $(seq 1 100); do grep -q READY "$1" 2>/dev/null && break; sleep 0.1; done
    sleep 0.5
    xdotool mousemove 400 300 click 1; settle 0.4     # focus it like a user would
}
stop_probe() { pkill -f wheel_probe.exe; sleep 0.5; }

wheel() {  # <up|down> <count>
    local b=4; [ "$1" == down ] && b=5
    xdotool click --repeat "$2" --delay 40 $b
}
dbl_right() { xdotool click --repeat 2 --delay 120 3; settle 0.7; }

rep() { local s=""; for _ in $(seq 1 "$2"); do s+="$1"$'\n'; done; printf '%s' "${s%$'\n'}"; }
U=$'WHEEL 120'; D=$'WHEEL -120'

# ------------------------------------------------------------------------
echo "== WheelLock integration test =="
[ -f "$EXE" ] || { echo "missing $EXE"; exit 2; }
pgrep -x Xvfb >/dev/null || { Xvfb "$DISPLAY" -screen 0 1280x800x24 >/dev/null 2>&1 & sleep 2; }
pkill -f WheelLock.exe; stop_probe; sleep 0.5

L=$LOGDIR/probe.log
start_probe "$L"
grep -q READY "$L" || { echo "probe did not start"; exit 2; }

echo "-- baseline (WheelLock not running)"
n=$(lines "$L"); wheel up 2; wheel down 2
expect "baseline: wheel up and down both reach the app" "$L" "$n" "$(rep "$U" 2)"$'\n'"$(rep "$D" 2)"

echo "-- start WheelLock"
start_wl
if wl_running; then pass "WheelLock.exe starts and keeps running"; else fail "WheelLock.exe starts" "not running"; fi
xdotool mousemove 400 300; settle 0.3

echo "-- right after start: everything normal"
n=$(lines "$L"); wheel up 2; wheel down 2
expect "normal mode: up and down both pass" "$L" "$n" "$(rep "$U" 2)"$'\n'"$(rep "$D" 2)"
n=$(lines "$L"); xdotool click 1; settle 0.3; xdotool click 2
expect "left and middle clicks pass" "$L" "$n" $'LDOWN\nLUP\nMDOWN\nMUP'
n=$(lines "$L"); xdotool click 3; settle 0.8
expect "single right-click passes (with context menu event)" "$L" "$n" $'RDOWN\nRUP\nCONTEXTMENU'
n=$(lines "$L"); xdotool key a
expect "keyboard untouched" "$L" "$n" "KEYDOWN 65"

echo "-- double right-click #1 -> DOWN only"
n=$(lines "$L"); dbl_right
expect "only ONE right-click reaches the app (2nd is consumed, no Esc sent)" "$L" "$n" $'RDOWN\nRUP\nCONTEXTMENU'
n=$(lines "$L"); wheel up 3; wheel down 3; wheel up 2
expect "DOWN only: up blocked, down passes" "$L" "$n" "$(rep "$D" 3)"
n=$(lines "$L")
for p in d d u d d u d u d d; do [ $p == d ] && xdotool click 5 || xdotool click 4; sleep 0.02; done
expect "DOWN only: flickery sequence -> only the 7 downs get through" "$L" "$n" "$(rep "$D" 7)"
n=$(lines "$L"); xdotool click --repeat 60 --delay 8 5
settle 0.6
got=$(since "$L" "$n" | grep -c -- "-120")
[ "$got" == 60 ] && pass "DOWN only: 60 fast down-scrolls all pass" || fail "60 fast down-scrolls" "$got"
n=$(lines "$L"); xdotool click 6; xdotool click 7
expect "horizontal wheel untouched" "$L" "$n" $'HWHEEL -120\nHWHEEL 120'

echo "-- double right-click #2 -> UP only"
n=$(lines "$L"); dbl_right
expect "one right-click reaches the app" "$L" "$n" $'RDOWN\nRUP\nCONTEXTMENU'
n=$(lines "$L"); wheel down 3; wheel up 3; wheel down 2
expect "UP only: down blocked, up passes" "$L" "$n" "$(rep "$U" 3)"

echo "-- clicks that must NOT toggle"
n=$(lines "$L"); xdotool click 3; sleep 0.9; xdotool click 3; settle 0.8
expect "two slow right-clicks: both pass" "$L" "$n" $'RDOWN\nRUP\nCONTEXTMENU\nRDOWN\nRUP\nCONTEXTMENU'
n=$(lines "$L"); wheel down 1; wheel up 1
expect "  ...still UP only" "$L" "$n" "$U"
sleep 0.6
n=$(lines "$L"); xdotool mousemove 300 300 click 3 sleep 0.1 mousemove 600 300 click 3; settle 0.8
expect "two quick right-clicks far apart: both pass" "$L" "$n" $'RDOWN\nRUP\nCONTEXTMENU\nRDOWN\nRUP\nCONTEXTMENU'
n=$(lines "$L"); wheel down 1; wheel up 1
expect "  ...still UP only" "$L" "$n" "$U"
sleep 0.6

echo "-- double right-click #3 -> back to DOWN only"
n=$(lines "$L"); dbl_right; wheel up 2; wheel down 2
expect "DOWN only again" "$L" "$n" $'RDOWN\nRUP\nCONTEXTMENU\n'"$(rep "$D" 2)"

echo "-- triple right-click toggles once (3rd click is a normal click)"
sleep 0.6
n=$(lines "$L"); xdotool click --repeat 3 --delay 120 3; settle 0.8; wheel down 1; wheel up 1
expect "triple: 2 clicks reach app, mode DOWN->UP" "$L" "$n" $'RDOWN\nRUP\nCONTEXTMENU\nRDOWN\nRUP\nCONTEXTMENU\n'"$U"

echo "-- stop with --quit: mouse fully normal again"
stop_wl
if wl_running; then fail "--quit stops WheelLock" "still running"; else pass "--quit stops WheelLock"; fi
n=$(lines "$L"); wheel up 2; wheel down 2
expect "after exit: up and down both pass" "$L" "$n" "$(rep "$U" 2)"$'\n'"$(rep "$D" 2)"
sleep 0.6
n=$(lines "$L"); dbl_right
expect "after exit: double right-click is just two normal clicks" "$L" "$n" $'RDOWN\nRUP\nCONTEXTMENU\nRDOWN\nRUP\nCONTEXTMENU'
t0=$(date +%s%N); "$WINE" "$EXE" --quit >/dev/null 2>&1; rc=$?; t1=$(date +%s%N)
ms=$(( (t1 - t0) / 1000000 ))
if [ $rc -eq 0 ] && ! wl_running; then pass "--quit when not running is a harmless no-op (${ms} ms)"; else fail "--quit no-op" "rc=$rc"; fi

echo "-- single instance"
start_wl
( "$WINE" "$EXE" >/dev/null 2>&1 & ); sleep 2.5
# 2nd process must only be showing the "already running - stop it?" box
wid=$(xdotool search --onlyvisible --name '^WheelLock$' 2>/dev/null | head -1)
[ -n "$wid" ] && pass "second launch shows 'already running - stop it?' instead of a 2nd hook" || fail "single instance dialog" "no dialog window"
# answer Yes (Enter = default button)
if [ -n "$wid" ]; then xdotool windowactivate --sync "$wid" 2>/dev/null; xdotool key --window "$wid" Return; fi
for _ in $(seq 1 60); do wl_running || break; sleep 0.1; done
if wl_running; then fail "second launch -> Yes stops it" "still running"; stop_wl; else pass "second launch -> Yes stops it"; fi
stop_probe

echo "-- context menu left open by the 1st click is closed automatically"
L2=$LOGDIR/probe_menu.log
start_probe "$L2" menu
start_wl
xdotool mousemove 500 400; settle 0.3
n=$(lines "$L2"); xdotool click 3; settle 0.6; xdotool key Escape; settle 0.6
expect "single right-click opens a real menu; Esc closes it" "$L2" "$n" $'RDOWN\nRUP\nCONTEXTMENU\nMENU_OPEN\nMENU_CLOSED 0'
sleep 0.6
n=$(lines "$L2"); dbl_right; settle 0.8
expect "double right-click: menu opens then closes by itself, no 2nd click" "$L2" "$n" $'RDOWN\nRUP\nCONTEXTMENU\nMENU_OPEN\nMENU_CLOSED 0'
n=$(lines "$L2"); wheel up 2; wheel down 2
expect "  ...and mode is DOWN only" "$L2" "$n" "$(rep "$D" 2)"
stop_wl; stop_probe

echo
echo "RESULT: $PASS passed, $FAIL failed   (logs: $LOGDIR)"
[ $FAIL -eq 0 ]
