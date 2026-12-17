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

set_cfg() {   # <trigger_right 0|1> <fixed 0|1> <notches> <delay_ms>   (read at WheelLock start)
    local k='HKCU\Software\WheelLock'
    "$WINE" reg add "$k" /v TriggerRight /t REG_DWORD /d "$1" /f >/dev/null 2>&1
    "$WINE" reg add "$k" /v FixedStep    /t REG_DWORD /d "$2" /f >/dev/null 2>&1
    "$WINE" reg add "$k" /v StepNotches  /t REG_DWORD /d "$3" /f >/dev/null 2>&1
    "$WINE" reg add "$k" /v DelayMs      /t REG_DWORD /d "$4" /f >/dev/null 2>&1
}
reg_val() { local v; v=$("$WINE" reg query 'HKCU\Software\WheelLock' /v "$1" 2>/dev/null | tr -d '\r' | awk -v n="$1" '$1==n {print $3}'); [ -n "$v" ] && echo $((v)); }
settings_wid() { xdotool search --onlyvisible --name '^WheelLock settings$' 2>/dev/null | head -1; }
dbl_left() { xdotool click --repeat 2 --delay 120 1; settle 0.7; }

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

echo "-- start WheelLock (classic setup: double RIGHT-click, no fixed step, no delay)"
set_cfg 1 0 6 0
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

echo "-- single instance: running it again opens Settings of the running copy"
start_wl
[ -z "$(settings_wid)" ] && pass "no settings window on a normal start (not first run)" || fail "no settings on normal start" "window open"
( "$WINE" "$EXE" >/dev/null 2>&1 & ); sleep 3
[ "$(wl_count)" == 1 ] && pass "second launch exits, still exactly one WheelLock running" || fail "single instance" "count=$(wl_count)"
[ -n "$(settings_wid)" ] && pass "second launch opened the settings window" || fail "second launch opens settings" "no window"
stop_wl
wl_running && fail "--quit with settings open stops it" "still running" || pass "--quit with settings open stops it"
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

# ============================================================ v1.1 features
echo "-- first run: settings window opens by itself, defaults saved"
"$WINE" reg delete 'HKCU\Software\WheelLock' /f >/dev/null 2>&1
L3=$LOGDIR/probe_v11.log
start_probe "$L3"
start_wl; sleep 1
[ -n "$(settings_wid)" ] && pass "first run opens settings" || fail "first run opens settings" "no window"
[ "$(reg_val TriggerRight)" == 0 ] && [ "$(reg_val FixedStep)" == 1 ] && [ "$(reg_val DelayMs)" == 250 ] \
  && pass "defaults saved: double LEFT-click, fixed step on, delay 250 ms (notches=$(reg_val StepNotches))" \
  || fail "defaults saved" "$(reg_val TriggerRight)/$(reg_val FixedStep)/$(reg_val DelayMs)"
stop_wl

echo "-- double LEFT-click switches, and apps still get both clicks"
set_cfg 0 1 3 250
start_wl
xdotool mousemove 400 300; settle 0.3
n=$(lines "$L3"); wheel up 2; wheel down 2
expect "normal mode untouched by fixed-step/delay settings" "$L3" "$n" "$(rep "$U" 2)"$'\n'"$(rep "$D" 2)"
sleep 0.6
n=$(lines "$L3"); dbl_left
expect "double left-click: BOTH clicks reach the app (double-click still works)" "$L3" "$n" $'LDOWN\nLUP\nLDOWN\nLUP'
n=$(lines "$L3"); xdotool click 3; settle 0.6
expect "right-click untouched with the left trigger" "$L3" "$n" $'RDOWN\nRUP\nCONTEXTMENU'

echo "-- fixed step (3 notches) + delay 250 ms in DOWN mode"
sleep 0.4
n=$(lines "$L3"); xdotool click 5; settle 0.6
expect "one wheel notch -> one fixed step of exactly 3 notches" "$L3" "$n" "$(rep "$D" 3)"
n=$(lines "$L3"); xdotool click 4; settle 0.4
expect "wheel up blocked in DOWN mode" "$L3" "$n" ""
n=$(lines "$L3"); xdotool click --repeat 4 --delay 25 5; settle 0.6
expect "burst of 4 quick notches (flicker) -> still ONE step" "$L3" "$n" "$(rep "$D" 3)"
n=$(lines "$L3"); for _ in $(seq 1 4); do xdotool click 5; sleep 0.33; done; settle 0.4
expect "4 notches spaced 330 ms -> 4 equal steps" "$L3" "$n" "$(rep "$D" 12)"
n=$(lines "$L3"); xdotool click --repeat 30 --delay 33 5; settle 0.6
c=$(since "$L3" "$n" | grep -c -- '-120'); steps=$(( c / 3 ))
if [ $(( c % 3 )) -eq 0 ] && [ $steps -ge 3 ] && [ $steps -le 6 ]; then pass "steady 1 s roll -> $steps equal steps (constant speed)"; else fail "steady roll" "$c lines"; fi
n=$(lines "$L3"); xdotool click 6 click 7; settle 0.4
expect "horizontal wheel untouched" "$L3" "$n" $'HWHEEL -120\nHWHEEL 120'
sleep 0.3
n=$(lines "$L3"); xdotool keydown ctrl; sleep 0.1; xdotool click 5; sleep 0.3; xdotool click 4; sleep 0.1; xdotool keyup ctrl; settle 0.5
got=$(since "$L3" "$n" | grep WHEEL)
[ "$got" == $'WHEEL -120\nWHEEL 120' ] && pass "Ctrl+wheel (zoom) passes untouched: 1 notch each way, not multiplied or blocked" || fail "Ctrl+wheel untouched" "$got"

echo "-- switching again, cooldown"
sleep 1.1
n=$(lines "$L3"); dbl_left; xdotool click 4; settle 0.6
expect "2nd double left-click -> UP only (one 3-notch up step)" "$L3" "$n" $'LDOWN\nLUP\nLDOWN\nLUP\n'"$(rep "$U" 3)"
sleep 1.1
n=$(lines "$L3"); xdotool click --repeat 4 --delay 110 1; settle 0.7; xdotool click 5; settle 0.4; xdotool click 4; settle 0.5
expect "4 quick left-clicks switch only ONCE (cooldown): UP->DOWN" "$L3" "$n" $'LDOWN\nLUP\nLDOWN\nLUP\nLDOWN\nLUP\nLDOWN\nLUP\n'"$(rep "$D" 3)"
sleep 1.1
n=$(lines "$L3"); xdotool click 1; sleep 0.15; xdotool click 3; sleep 0.15; xdotool click 1; settle 0.7; xdotool click 5; settle 0.4
expect "left, right, left is not a double-click (still DOWN)" "$L3" "$n" $'LDOWN\nLUP\nRDOWN\nRUP\nCONTEXTMENU\nLDOWN\nLUP\n'"$(rep "$D" 3)"
stop_wl

echo "-- flicker burst (down/up mixed) inside the delay -> one clean step"
# xdotool needs ~100 ms per chained click, so use a 1000 ms delay for a 6-event burst
set_cfg 0 1 3 1000
start_wl
xdotool mousemove 400 300; settle 0.3; sleep 0.6
dbl_left; sleep 0.3
n=$(lines "$L3"); xdotool click 5 click 4 click 5 click 5 click 4 click 5; settle 0.6
expect "flickery d,u,d,d,u,d burst (~0.6 s) -> exactly one 3-notch down step" "$L3" "$n" "$(rep "$D" 3)"
stop_wl

echo "-- fixed step OFF, delay 250 ms: raw notches, but bursts merged"
set_cfg 0 0 3 250
start_wl
xdotool mousemove 400 300; settle 0.3; sleep 0.6
dbl_left; sleep 0.3
n=$(lines "$L3"); xdotool click --repeat 4 --delay 25 5; settle 0.6
expect "burst -> only the first raw notch passes" "$L3" "$n" "$D"
stop_wl

echo "-- delay OFF, fixed step ON: every notch is a fixed step"
set_cfg 0 1 2 0
start_wl
xdotool mousemove 400 300; settle 0.3; sleep 0.6
dbl_left; sleep 0.3
n=$(lines "$L3"); xdotool click --repeat 3 --delay 60 5; settle 0.6
expect "3 notches -> 3 steps of 2" "$L3" "$n" "$(rep "$D" 6)"

echo "-- settings window changes apply live and are saved"
( "$WINE" "$EXE" >/dev/null 2>&1 & ); sleep 3
wid=$(settings_wid)
if [ -n "$wid" ]; then
    eval "$(xdotool getwindowgeometry --shell "$wid")"   # X Y = client origin (no window manager)
    xdotool mousemove $((X+40)) $((Y+124)) click 1; settle 0.6           # "Fixed scroll amount" checkbox -> off
    [ "$(reg_val FixedStep)" == 0 ] && pass "unticking 'Fixed scroll amount' saves FixedStep=0" || fail "fixed checkbox" "$(reg_val FixedStep)"
    sleep 0.6; xdotool mousemove $((X+40)) $((Y+124)) click 1; settle 0.6  # back on
    sleep 0.6; xdotool mousemove $((X+120)) $((Y+214)) click 1; settle 0.6 # "Standard" button
    std=$(reg_val StepNotches)
    [ "$std" == 6 ] && pass "'Standard' sets about 4/5 screen = 6 notches on this 800 px screen" || fail "standard button" "$std"
    sleep 0.6; xdotool mousemove $((X+40)) $((Y+64)) click 1; settle 0.6   # "Double RIGHT-click" radio
    [ "$(reg_val TriggerRight)" == 1 ] && pass "choosing 'Double RIGHT-click' saves TriggerRight=1" || fail "trigger radio" "$(reg_val TriggerRight)"
    sleep 0.6; xdotool mousemove 200 300 click 1; sleep 0.7   # back to the app (settings window is in the middle)
    n=$(lines "$L3"); dbl_right; xdotool click 4; settle 0.5
    expect "...and takes effect at once: double right-click -> UP, step is now 6 notches" "$L3" "$n" $'RDOWN\nRUP\nCONTEXTMENU\n'"$(rep "$U" 6)"
else
    fail "settings window for UI test" "not found"
fi
stop_wl; stop_probe

echo
echo "RESULT: $PASS passed, $FAIL failed   (logs: $LOGDIR)"
[ $FAIL -eq 0 ]
