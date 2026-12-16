#!/usr/bin/env bash
# Adversarial end-to-end tests for WheelLock, written by an independent test
# agent (not the app author). Runs the real dist/WheelLock.exe under Wine on a
# virtual X display, drives it with xdotool and SendInput, and checks what an
# ordinary app window (agent_probe.exe) receives.
#
#   PASS = behaviour matches the spec / expectation
#   FAIL = behaviour violates the spec / expectation
#   INFO = recorded behaviour with no hard expectation (design choices, Wine-only)
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
HERE=$ROOT/tests/agent
BIN=$HERE/bin
EXE=${EXE:-$ROOT/dist/WheelLock.exe}
W=/usr/lib/wine/wine64
export DISPLAY=${DISPLAY:-:99} WINEDEBUG=-all WINEPREFIX=${WINEPREFIX:-/root/.wine-wl5}
export XDG_RUNTIME_DIR=/run/user/0 WINESERVER=/usr/lib/wine/wineserver64

mkdir -p "$BIN"
x86_64-w64-mingw32-gcc -O2 -municode -mwindows -o "$BIN/agent_probe.exe" "$HERE/agent_probe.c" -lshell32 || exit 2
x86_64-w64-mingw32-gcc -O2 -mconsole -o "$BIN/agent_tool.exe" "$HERE/agent_tool.c" -lpsapi || exit 2
x86_64-w64-mingw32-gcc -O2 -municode -mwindows -o "$BIN/agent_llmon.exe" "$HERE/agent_llmon.c" -lshell32 || exit 2

LOGDIR=$(mktemp -d /tmp/wlagent.XXXX)
WLLOG=$LOGDIR/wheellock_debug.log
PASS=0; FAIL=0; INFO=0
pass() { echo "  PASS  $1"; PASS=$((PASS+1)); }
fail() { echo "  FAIL  $1"; [ -n "${2:-}" ] && echo "        got: $(echo "$2" | tr '\n' ' ')"; FAIL=$((FAIL+1)); }
info() { echo "  INFO  $1"; [ -n "${2:-}" ] && echo "        saw: $(echo "$2" | tr '\n' ' ')"; INFO=$((INFO+1)); }
check() { if [ "$2" == "$3" ]; then pass "$1"; else fail "$1" "$2"; fi; }   # <desc> <got> <want>

winpath() { echo "Z:${1//\//\\}"; }
lines()   { wc -l < "$1"; }
since()   { tail -n +"$(( $2 + 1 ))" "$1" | tr -d '\r' | cut -d' ' -f2- ; }
# mouse/app-visible events only (no low-level key log, no focus noise)
mev()     { since "$1" "$2" | grep -E '^(WHEEL|HWHEEL|RDOWN|RUP|RDBL|LDOWN|LUP|LDBL|MDOWN|MUP|XDOWN|XUP|CONTEXTMENU|MENU_|POPUP_|KEYDOWN)' ; }
esc_inj() { since "$1" "$2" | grep -c '^LLKEY vk=27 down inj=1' ; }
tool()    { "$W" "$BIN/agent_tool.exe" "$@" 2>/dev/null | tr -d '\r'; }
gap()     { sleep 0.7; }      # > double-click time, so tests never pair with each other

wl_lpid()    { ps -eo pid=,stat=,args= | awk '$2 !~ /^Z/ && /WheelLock\.exe/ && !/--quit/ && !/awk/ {print $1; exit}'; }
wl_running() { [ -n "$(wl_lpid)" ]; }
start_wl() {
    ( WHEELLOCK_LOG="$(winpath "$WLLOG")" "$W" "$EXE" >/dev/null 2>&1 & )
    for _ in $(seq 1 60); do tool info | grep -q 'wl=1' && break; sleep 0.1; done
    sleep 1.0
}
stop_wl() { "$W" "$EXE" --quit >/dev/null 2>&1; for _ in $(seq 1 60); do wl_running || break; sleep 0.1; done; }
refocus() { xdotool mousemove 640 700 click 1; sleep 0.4; }

PL=""
start_probe() {   # <name> <mode>
    pkill -f agent_probe.exe; sleep 0.5
    PL=$LOGDIR/probe_$1.log; rm -f "$PL"
    ( "$W" "$BIN/agent_probe.exe" "$(winpath "$PL")" "$2" ${3:-} >/dev/null 2>&1 & )
    for _ in $(seq 1 100); do grep -q READY "$PL" 2>/dev/null && break; sleep 0.1; done
    sleep 0.5; refocus
}

# what mode is WheelLock in? (one wheel-up + one wheel-down, see what passes)
mode_now() {
    local n; n=$(lines "$PL")
    xdotool click 4; sleep 0.05; xdotool click 5; sleep 0.5
    local got; got=$(mev "$PL" "$n" | grep WHEEL | tr '\n' ' ')
    case "$got" in
        "WHEEL 120 WHEEL -120 ") echo normal ;;
        "WHEEL -120 ") echo down ;;
        "WHEEL 120 ") echo up ;;
        *) echo "?($got)" ;;
    esac
}
since_start() { awk "BEGIN{printf \"%.1f\", $(date +%s.%N) - $1}"; }
cancel_seen() { since "$1" "$2" | grep -c '^CANCELMODE' ; }
wlsince() { tail -n +"$(( $1 + 1 ))" "$WLLOG" | tr -d '\r' | cut -d' ' -f2- ; }   # WheelLock debug log after line N
reset_normal() { tool cmd 101 >/dev/null; sleep 0.4; refocus; }
rbtn_state()   { tool keystate | sed -n 's/.*L=\([01]\) R=\([01]\) M=\([01]\).*/L=\1 R=\2 M=\3/p'; }
dbl_right()    { xdotool click --repeat 2 --delay 120 3; sleep 0.8; }

cleanup() {
    tool swap 0 >/dev/null 2>&1
    xdotool keyup ctrl shift alt 2>/dev/null; xdotool mouseup 1 2>/dev/null; xdotool mouseup 3 2>/dev/null
    "$W" "$EXE" --quit >/dev/null 2>&1
    pkill -f agent_probe.exe; pkill -f agent_llmon.exe; pkill -f 'WheelLock.exe' 2>/dev/null; true
}
trap cleanup EXIT

echo "== WheelLock adversarial tests (independent agent) =="
[ -f "$EXE" ] || { echo "missing $EXE"; exit 2; }
pgrep -x Xvfb >/dev/null || { Xvfb "$DISPLAY" -screen 0 1280x800x24 >/dev/null 2>&1 & sleep 2; }
"$W" "$EXE" --quit >/dev/null 2>&1; pkill -f agent_probe.exe; sleep 0.5

# =========================================================================
echo "-- A. calibration: how Wine itself treats clicks (WheelLock NOT running)"
start_probe base none
n=$(lines "$PL"); dbl_right
info "A1 plain double right-click, no WheelLock (system double-click msg)" "$(mev "$PL" "$n")"
gap
n=$(lines "$PL"); xdotool mousemove 500 300 click 3 sleep 0.08 click 1 sleep 0.08 click 3; sleep 0.8
info "A2 R,L,R quickly at one spot, no WheelLock (does the system call it a right double-click?)" "$(mev "$PL" "$n")"
gap

# =========================================================================
echo "-- B. startup"
n=$(lines "$PL")
start_wl
wl_running && pass "B1 WheelLock starts" || fail "B1 WheelLock starts" "not running"
osd=$(tool info | sed -n 's/.*osd_visible=\([-0-9]*\).*/\1/p')
check "B2 startup OSD visible ~1 s after start" "$osd" "1"
if since "$PL" "$n" | grep -q DEACTIVATED; then
    info "B3 probe lost focus at startup (isolated: Wine fallback tray window Shell_TrayWnd, see isolate_focus.c)" "$(tool info | grep -o 'fg_class=[^ ]*')"
else pass "B3 probe kept focus at startup"; fi
sleep 2.2
osd=$(tool info | sed -n 's/.*osd_visible=\([-0-9]*\).*/\1/p')
check "B4 startup OSD hides by itself (~2.5 s)" "$osd" "0"
refocus
check "B5 mode right after start is normal" "$(mode_now)" "normal"
gap

# =========================================================================
echo "-- C. right-button edge cases"
n=$(lines "$PL")
xdotool mousemove 300 300 mousedown 3 sleep 0.05 mousemove 450 300 sleep 0.05 mousemove 600 300 sleep 0.05 mouseup 3 sleep 0.1 click 3; sleep 0.8
got=$(mev "$PL" "$n" | sed 's/^RDBL$/RDOWN/')
check "C1 right-drag far, then quick click at release point: both clicks reach app" "$got" $'RDOWN\nRUP\nCONTEXTMENU\nRDOWN\nRUP\nCONTEXTMENU'
check "C1b ...mode still normal" "$(mode_now)" "normal"
check "C1c ...right button not stuck" "$(rbtn_state)" "L=0 R=0 M=0"
gap

n=$(lines "$PL")
xdotool mousemove 300 300 mousedown 3 sleep 0.05 mousemove 600 300 sleep 0.05 mousemove 300 300 sleep 0.05 mouseup 3 sleep 0.05 click 3; sleep 0.8
info "C2 right-drag out and back to start + quick click (press-to-press <500ms, same spot)" "$(mev "$PL" "$n" | tr '\n' ' ') mode=$(mode_now)"
reset_normal; gap

n=$(lines "$PL")
xdotool mousemove 500 300 mousedown 3 sleep 2 mouseup 3 sleep 0.1 click 3; sleep 0.8
got=$(mev "$PL" "$n" | sed 's/^RDBL$/RDOWN/')
check "C3 hold right 2 s, release, quick click: both reach app" "$got" $'RDOWN\nRUP\nCONTEXTMENU\nRDOWN\nRUP\nCONTEXTMENU'
check "C3b ...mode still normal" "$(mode_now)" "normal"
check "C3c ...right button not stuck" "$(rbtn_state)" "L=0 R=0 M=0"
gap

n=$(lines "$PL")
xdotool mousemove 500 300 mousedown 3 sleep 0.25 mouseup 3 sleep 0.05 click 3; sleep 0.8
got=$(mev "$PL" "$n")
check "C4 hold 250 ms + quick 2nd click (presses <500 ms apart) = double: app sees one click" "$got" $'RDOWN\nRUP\nCONTEXTMENU'
check "C4b ...mode DOWN" "$(mode_now)" "down"
reset_normal; gap

n=$(lines "$PL")
xdotool mousemove 500 300 mousedown 1 sleep 0.1; xdotool click --repeat 2 --delay 120 3; sleep 0.3; xdotool mouseup 1; sleep 0.6
got=$(mev "$PL" "$n")
check "C5 double right-click while LEFT held: left press/release intact, one right click" "$got" $'LDOWN\nRDOWN\nRUP\nCONTEXTMENU\nLUP'
check "C5b ...mode DOWN" "$(mode_now)" "down"
check "C5c ...no button stuck" "$(rbtn_state)" "L=0 R=0 M=0"
reset_normal; gap

n=$(lines "$PL")
xdotool mousemove 500 300; xdotool click --repeat 10 --delay 30 3; sleep 0.9
rd=$(mev "$PL" "$n" | grep -cE '^(RDOWN|RDBL)$'); ru=$(mev "$PL" "$n" | grep -c '^RUP$')
check "C6 10 right-clicks @30 ms: app sees exactly 5 presses / 5 releases" "$rd/$ru" "5/5"
check "C6b ...5 toggles -> DOWN" "$(mode_now)" "down"
check "C6c ...right button not stuck" "$(rbtn_state)" "L=0 R=0 M=0"
reset_normal; gap

n=$(lines "$PL")
xdotool mousemove 500 300; xdotool click --repeat 20 --delay 30 3; sleep 0.9
rd=$(mev "$PL" "$n" | grep -cE '^(RDOWN|RDBL)$'); ru=$(mev "$PL" "$n" | grep -c '^RUP$')
check "C7 20 right-clicks @30 ms: app sees 10 presses / 10 releases" "$rd/$ru" "10/10"
check "C7b ...10 toggles -> UP" "$(mode_now)" "up"
reset_normal; gap

n=$(lines "$PL")
xdotool mousemove 500 300 click 3 sleep 0.08 click 1 sleep 0.08 click 3; sleep 0.8
got=$(mev "$PL" "$n" | sed 's/^RDBL$/RDOWN/' | tr '\n' ' '); m=$(mode_now)
check "C8 R,L,R quickly at one spot: NOT a double (all 3 clicks reach app, mode normal)" "$got/$m" "RDOWN RUP CONTEXTMENU LDOWN LUP RDOWN RUP CONTEXTMENU /normal"
reset_normal; gap

n=$(lines "$PL")
xdotool mousemove 500 300 click 3; xdotool click --repeat 3 --delay 30 5; xdotool click 3; sleep 0.8
got=$(mev "$PL" "$n")
c=$(echo "$got" | grep -c 'WHEEL -120')
check "C9 right-click, 3 wheel-downs, right-click (<500 ms): all 3 wheel events pass" "$c" "3"
info "C9b ...that counted as a double right-click (wheel does not break the pair)" "mode=$(mode_now)"
reset_normal; gap

# =========================================================================
echo "-- D. timing / distance boundaries, wheel deltas, other buttons"
xdotool mousemove 500 300; sleep 0.2
T=$(( $(tail -1 "$PL" | tr -d '\r' | cut -d' ' -f1) + 200000 ))   # fake timestamps, well away from real ones
for g in 499 500 501; do
    n=$(lines "$PL")
    tool send rd:-1,-1,$T ru:$((T+40)) rd:-1,-1,$((T+g)) ru:$((T+g+40)) >/dev/null; sleep 0.8
    c=$(mev "$PL" "$n" | grep -cE '^(RDOWN|RDBL)$')
    m=$(mode_now)
    if [ $g -le 500 ]; then check "D1 presses ${g} ms apart (event timestamps): toggles, 1 click seen" "$c/$m" "1/down"
    else check "D1 presses ${g} ms apart (event timestamps): no toggle, 2 clicks seen" "$c/$m" "2/normal"; fi
    reset_normal; gap; xdotool mousemove 500 300; T=$((T+100000))
done
for dx in 4 5; do
    n=$(lines "$PL")
    xdotool mousemove 500 300 click 3 mousemove $((500+dx)) 300 click 3; sleep 0.8
    c=$(mev "$PL" "$n" | grep -cE '^(RDOWN|RDBL)$'); m=$(mode_now)
    if [ $dx -le 4 ]; then check "D2 2nd click ${dx}px away: toggles" "$c/$m" "1/down"
    else check "D2 2nd click ${dx}px away: no toggle" "$c/$m" "2/normal"; fi
    reset_normal; gap
done
n=$(lines "$PL"); xdotool mousemove 500 300 click 3 sleep 0.25 click 3; sleep 0.8
check "D3 real-time ~350 ms gap (xdotool adds ~100 ms): toggles" "$(mev "$PL" "$n" | grep -cE '^(RDOWN|RDBL)$')/$(mode_now)" "1/down"
reset_normal; gap
n=$(lines "$PL"); xdotool mousemove 500 300 click 3 sleep 0.55 click 3; sleep 0.8
check "D4 real-time ~650 ms gap: no toggle" "$(mev "$PL" "$n" | grep -cE '^(RDOWN|RDBL)$')/$(mode_now)" "2/normal"
gap

n=$(lines "$PL"); T=$((T+100000)); xdotool mousemove 500 300
tool send rd:-1,-1,$T rd:-1,-1,$((T+100)) ru:$((T+150)) >/dev/null; sleep 0.8
got=$(mev "$PL" "$n" | sed 's/^RDBL$/RDOWN/' | grep -E '^R' | tr '\n' ' ')
check "D1b press, press (1st release lost), release: NOT a double, nothing swallowed, mode normal, button up" "$got/$(mode_now)/$(rbtn_state)" "RDOWN RDOWN RUP /normal/L=0 R=0 M=0"
reset_normal; gap

# DOWN mode: small / large deltas
tool cmd 102 >/dev/null; sleep 0.4; refocus
n=$(lines "$PL")
tool send wheel:30 wheel:-30 wheel:1 wheel:0 wheel:-1200 wheel:1200 wheel:-1 >/dev/null; sleep 0.6
got=$(mev "$PL" "$n" | grep WHEEL)
check "D5 DOWN mode, hi-res deltas +30,-30,+1,0,-1200,+1200,-1 -> only -30,0,-1200,-1 pass" "$got" $'WHEEL -30\nWHEEL 0\nWHEEL -1200\nWHEEL -1'
n=$(lines "$PL"); xdotool click 6 click 7; tool send hwheel:120 hwheel:-120 >/dev/null; sleep 0.6
check "D6 DOWN mode: horizontal wheel (xdotool + SendInput) untouched" "$(mev "$PL" "$n")" $'HWHEEL -120\nHWHEEL 120\nHWHEEL 120\nHWHEEL -120'
n=$(lines "$PL"); xdotool mousemove 500 300 click 8 sleep 0.1 click 9 sleep 0.1 click 2 sleep 0.7 click --repeat 2 --delay 100 1; sleep 0.6
check "D7 DOWN mode: side buttons, middle, LEFT double-click all untouched" "$(mev "$PL" "$n")" $'XDOWN 1\nXUP 1\nXDOWN 2\nXUP 2\nMDOWN\nMUP\nLDOWN\nLUP\nLDBL\nLUP'
n=$(lines "$PL"); xdotool key a key Escape key ctrl+c; sleep 0.5
check "D8 DOWN mode: keyboard untouched" "$(mev "$PL" "$n" | grep KEYDOWN | tr '\n' ' ')" "KEYDOWN 65 KEYDOWN 27 KEYDOWN 17 KEYDOWN 67 "
tool cmd 103 >/dev/null; sleep 0.4; refocus
n=$(lines "$PL"); tool send wheel:-1 wheel:1 wheel:0 wheel:-240 wheel:240 >/dev/null; sleep 0.6
check "D9 UP mode, deltas -1,+1,0,-240,+240 -> only +1,0,+240 pass" "$(mev "$PL" "$n" | grep WHEEL)" $'WHEEL 1\nWHEEL 0\nWHEEL 240'
reset_normal; gap

c=$(esc_inj "$PL" 0)
check "D10 no Esc was ever injected while no menu was open (whole session so far)" "$c" "0"

# =========================================================================
echo "-- E. leftover context-menu handling (Esc logic)"
start_probe menu menu
xdotool mousemove 500 400; sleep 0.2
n=$(lines "$PL"); w=$(lines "$WLLOG"); dbl_right; sleep 0.4
check "E1 std Win32 menu: opens on 1st click, closed by WheelLock" "$(mev "$PL" "$n")" $'RDOWN\nRUP\nCONTEXTMENU\nMENU_OPEN\nMENU_CLOSED 0'
check "E1b ...closed with WM_CANCELMODE (WheelLock log), NO Esc injected" "$(wlsince "$w" | grep -c 'WM_CANCELMODE posted')/$(esc_inj "$PL" "$n")" "1/0"
refocus; check "E1c ...mode DOWN" "$(mode_now)" "down"
reset_normal; gap

xdotool mousemove 500 400; sleep 0.2
n=$(lines "$PL"); xdotool keydown ctrl; sleep 0.1; xdotool click --repeat 2 --delay 120 3; sleep 0.6; xdotool keyup ctrl; sleep 0.5
got=$(mev "$PL" "$n" | grep -c '^MENU_CLOSED'); e=$(esc_inj "$PL" "$n")
check "E2 Ctrl held + double right-click on a std menu: menu closed, no Esc (no Ctrl+Esc)" "$got/$e" "1/0"
xdotool key Escape; sleep 0.3; reset_normal; gap

# owner thread busy for 400 ms starting 150 ms after its menu opened: the posted
# WM_CANCELMODE waits in its queue (v3: no Esc fallback any more; cancel must still close it)
start_probe busytimer busytimer 150
for mod in ctrl alt shift; do
    xdotool mousemove 500 400; sleep 0.2
    n=$(lines "$PL"); w=$(lines "$WLLOG"); xdotool keydown $mod; sleep 0.1; xdotool click --repeat 2 --delay 120 3; sleep 1.3
    xdotool keyup $mod; sleep 0.3
    e=$(esc_inj "$PL" "$n"); cl=$(mev "$PL" "$n" | grep -c '^MENU_CLOSED'); g=$(wlsince "$w" | grep -c 'modifier held, no Esc')
    # (author's v3 removed the in-menu Esc fallback entirely, so the "suppressed" log line no longer exists)
    check "E2b owner busy, $mod held: 0 Esc injected, menu still closed by WM_CANCELMODE" "$e/$cl" "0/1"
    xdotool key Escape; sleep 0.4; reset_normal; gap
done
for r in 1 2; do
    xdotool mousemove 500 400; sleep 0.2
    n=$(lines "$PL"); xdotool click --repeat 2 --delay 120 3; sleep 1.3
    seq=$(since "$PL" "$n" | grep -E '^(MENU_CLOSED|KEYDOWN 27|BUSY_)' | cut -d' ' -f1-2 | tr '\n' ' ')
    k=$(since "$PL" "$n" | grep -c '^KEYDOWN 27')
    check "E2c [$r] owner busy, no modifier: no stray Esc reaches the app after its menu closed (seq: $seq)" "$k" "0"
    xdotool key Escape; sleep 0.4; reset_normal; gap
done
# Win11-style XAML popup class: Esc path, must respect modifiers
start_probe xaml xaml
for mod in none ctrl alt shift; do
    xdotool mousemove 500 400; sleep 0.2
    n=$(lines "$PL"); [ $mod != none ] && { xdotool keydown $mod; sleep 0.1; }
    xdotool click --repeat 2 --delay 120 3; sleep 1.0; [ $mod != none ] && xdotool keyup $mod; sleep 2.2
    e=$(esc_inj "$PL" "$n"); cl=$(mev "$PL" "$n" | grep -c 'POPUP_CLOSED_BY_ESC')
    if [ $mod == none ]; then check "E2d XAML-class popup, no modifier: 1 Esc injected, popup closed" "$e/$cl" "1/1"
    else check "E2d XAML-class popup, $mod held: 0 Esc injected (popup left open)" "$e/$cl" "0/0"; fi
    xdotool key Escape; sleep 0.4; reset_normal; gap
done

start_probe slowmenu slowmenu
xdotool mousemove 500 400; sleep 0.2
n=$(lines "$PL"); dbl_right; sleep 0.8
got=$(mev "$PL" "$n")
if echo "$got" | grep -q 'MENU_CLOSED'; then pass "E3 slow menu (opens 300 ms late) also closed"
else fail "E3 slow (Sleep-blocked) menu stays open" "$got"; fi
xdotool key Escape; sleep 0.5; reset_normal; gap
for d in 300 450; do
    start_probe timermenu$d timermenu $d
    xdotool mousemove 500 400; sleep 0.2
    n=$(lines "$PL"); dbl_right; sleep 0.8
    got=$(mev "$PL" "$n" | tr '\n' ' ')
    if echo "$got" | grep -q 'MENU_OPEN MENU_CLOSED'; then pass "E3b menu opening ${d} ms after the click (input not blocked) is still closed  [$(esc_inj "$PL" "$n") Esc]"
    else fail "E3b menu opening ${d} ms late is closed" "$got"; fi
    xdotool key Escape; sleep 0.4; reset_normal; gap
done
start_probe timermenu900 timermenu 900
xdotool mousemove 500 400; sleep 0.2
n=$(lines "$PL"); dbl_right; sleep 1.2
info "E3c menu opening 900 ms late (outside the ~600 ms window, by design)" "$(mev "$PL" "$n" | tr '\n' ' ')"
xdotool key Escape; sleep 0.4; reset_normal; gap

# the user opens a menu themselves right after toggling: it must stay open
start_probe leftmenu leftmenu
n=$(lines "$PL"); xdotool mousemove 500 400; xdotool click --repeat 2 --delay 120 3; sleep 0.12; xdotool mousemove 500 50 click 1; sleep 1.3
got=$(mev "$PL" "$n" | tr '\n' ' '); e=$(esc_inj "$PL" "$n"); c=$(cancel_seen "$PL" "$n")
if echo "$got" | grep -q 'MENU_OPEN' && ! echo "$got" | grep -q 'MENU_CLOSED' && [ "$e/$c" == "0/0" ]; then
    pass "E5 left-click opens a menu ~250 ms after the toggle: polling stopped, menu left open"
else fail "E5 user's own menu (left click right after toggle) left open" "$got esc=$e cancel=$c"; fi
xdotool key Escape; sleep 0.4; reset_normal; gap
start_probe menu2 menu
n=$(lines "$PL"); xdotool mousemove 500 400; xdotool click --repeat 2 --delay 120 3; sleep 0.3; xdotool click 3; sleep 1.3
got=$(mev "$PL" "$n" | sed 's/^RDBL$/RDOWN/' | tr '\n' ' ')
check "E6 menu from 1st click closed, then a new right-click ~400 ms later opens a menu that stays open" "$got" "RDOWN RUP CONTEXTMENU MENU_OPEN MENU_CLOSED 0 RDOWN RUP CONTEXTMENU MENU_OPEN "
xdotool key Escape; sleep 0.4; reset_normal; gap

start_probe custom custom
xdotool mousemove 500 400; sleep 0.2
n=$(lines "$PL"); dbl_right; sleep 0.5
got=$(mev "$PL" "$n"); e=$(esc_inj "$PL" "$n")
if echo "$got" | grep -q POPUP_CLOSED_BY_ESC; then pass "E4 non-Win32 popup menu closed"
else info "E4 non-Win32 popup menu (like Chrome/Edge/Firefox/VS Code menus) stays OPEN after double right-click; Esc injected=$e" "$got"; fi
xdotool key Escape; sleep 0.3
check "E4b ...but no stray Esc injected into a non-menu window" "$e" "0"
reset_normal; gap

# =========================================================================
echo "-- F. tray menu"
start_probe tray none
menu_top() { tool info | sed -n 's/.*menu_rect=[-0-9]*,\([-0-9]*\),.*/\1/p'; }
menu_left() { tool info | sed -n 's/.*menu_rect=\([-0-9]*\),.*/\1/p'; }
pick() {   # <offset from menu top>: Normal 38, Down 55, Up 72, Exit 97
    xdotool mousemove 900 500; tool tray rup >/dev/null; sleep 0.8
    local t l; t=$(menu_top); l=$(menu_left)
    [ -z "$t" ] && { echo "nomenu"; return; }
    xdotool mousemove $((l+60)) $((t+$1)) sleep 0.2 click 1; sleep 0.6; echo ok
}
r=$(pick 72); refocus
check "F1 tray menu 'Up only' -> UP mode" "$r/$(mode_now)" "ok/up"
gap; xdotool mousemove 500 300; dbl_right; refocus
check "F2 then double right-click continues the cycle UP -> DOWN" "$(mode_now)" "down"
r=$(pick 38); refocus
check "F3 tray menu 'Normal' -> normal" "$r/$(mode_now)" "ok/normal"
gap
# monitor A is installed BEFORE WheelLock (so it runs AFTER it: sees only what WheelLock passes),
# monitor B AFTER WheelLock (runs BEFORE it: sees everything that entered the hook chain)
MA=$LOGDIR/llmon_after_wl.log; MB=$LOGDIR/llmon_before_wl.log
stop_wl; ( "$W" "$BIN/agent_llmon.exe" "$(winpath "$MA")" >/dev/null 2>&1 & ); sleep 1.5
start_wl; ( "$W" "$BIN/agent_llmon.exe" "$(winpath "$MB")" >/dev/null 2>&1 & ); sleep 1.5; refocus
for rep in 1 2 3; do
    xdotool mousemove 900 500; tool tray rup >/dev/null; sleep 0.8
    mv=$(tool info | sed -n 's/.*menu_visible=\([01]\).*/\1/p')
    a=$(lines "$MA"); b=$(lines "$MB")
    xdotool mousemove 300 300; xdotool click --repeat 2 --delay 120 3; sleep 0.8
    mv2=$(tool info | sed -n 's/.*menu_visible=\([01]\).*/\1/p'); ks=$(rbtn_state)
    refocus; m=$(mode_now)
    bef=$(since "$MB" "$b" | grep -oE 'LL R(DOWN|UP)' | awk '{printf "%s ", $2}')
    aft=$(since "$MA" "$a" | grep -oE 'LL R(DOWN|UP)' | awk '{printf "%s ", $2}')
    if [ "$bef" == "RDOWN RUP RDOWN RUP " ]; then
        check "F4 [$rep] tray menu open, double right-click elsewhere: toggles, menu gone" "$mv/$mv2/$m" "1/0/down"
        check "F4b [$rep] WheelLock removed only the 2nd press + its release" "$aft" "RDOWN RUP "
    elif [ "$bef" == "RDOWN RDOWN RUP " ]; then
        check "F4 [$rep] 1st release lost (Wine): NOT treated as double, menu gone, mode normal" "$mv/$mv2/$m" "1/0/normal"
        check "F4b [$rep] 1st release lost: nothing swallowed" "$aft" "RDOWN RDOWN RUP "
        check "F4c [$rep] 1st release lost: right button not left 'held'" "$ks" "L=0 R=0 M=0"
    else info "F4 [$rep] unexpected chain-in" "$bef | after: $aft | $mv/$mv2/$m | $ks"; fi
    reset_normal; xdotool mousemove 200 200 click 3; sleep 0.8; refocus; gap
done
xdotool mousemove 900 500; tool tray rup >/dev/null; sleep 0.8; b=$(lines "$MB")
xdotool mousemove 300 300 click 3; sleep 0.8; ks=$(rbtn_state)
info "F4d control: SINGLE right-click dismissing the tray menu -> $ks, chain in: $(since "$MB" "$b" | grep -oE 'LL R(DOWN|UP)' | awk '{printf "%s ", $2}')"
xdotool mousemove 200 200 click 3; sleep 0.8; refocus
pkill -f agent_llmon.exe; reset_normal; gap
tool tray lup >/dev/null; sleep 0.4
check "F5 tray left-click shows the OSD" "$(tool info | sed -n 's/.*osd_visible=\([-0-9]*\).*/\1/p')" "1"
sleep 1.5
xdotool mousemove 900 500; tool tray rup >/dev/null; sleep 0.8
t0=$(date +%s%N); stop_wl; t1=$(date +%s%N)
if wl_running; then fail "F6 --quit while tray menu is open" "still running"; else pass "F6 --quit while tray menu is open stops it ($(( (t1-t0)/1000000 )) ms)"; fi
xdotool key Escape; refocus
check "F6b ...mouse normal afterwards" "$(mode_now)" "normal"
gap

# =========================================================================
echo "-- G. lifecycle"
start_wl; refocus
( "$W" "$EXE" >/dev/null 2>&1 & ); sleep 2.5
wid=$(xdotool search --onlyvisible --name '^WheelLock$' 2>/dev/null | head -1)
if [ -n "$wid" ]; then
    xdotool windowactivate --sync "$wid" 2>/dev/null; xdotool key --window "$wid" Tab; sleep 0.2; xdotool key --window "$wid" Return; sleep 1.5
    wl_running && pass "G1 second launch -> 'No' keeps it running" || fail "G1 second launch -> No" "stopped"
    for _ in $(seq 1 50); do n2=$(ps -eo stat=,args= | awk '$1 !~ /^Z/ && /WheelLock\.exe/ && !/awk/' | wc -l); [ "$n2" -le 1 ] && break; sleep 0.1; done
    check "G1b ...and only one WheelLock process left" "$n2" "1"
    refocus; xdotool mousemove 500 300; dbl_right; refocus
    check "G1c ...original still works (double right-click -> DOWN)" "$(mode_now)" "down"
else fail "G1 second-instance dialog" "not found"; fi
stop_wl; gap

for a in /quit -STOP --Quit; do
    start_wl; refocus; tool cmd 102 >/dev/null; sleep 0.4; refocus
    t0=$(date +%s%N); "$W" "$EXE" "$a" >/dev/null 2>&1; t1=$(date +%s%N)
    for _ in $(seq 1 50); do wl_running || break; sleep 0.1; done
    wl_running && fail "G2 '$a' stops it" "running" || pass "G2 '$a' (from DOWN mode) stops it, quitter returned in $(( (t1-t0)/1000000 )) ms"
    refocus; check "G2b ...hook gone (wheel up+down pass)" "$(mode_now)" "normal"
done

( "$W" "$EXE" >/dev/null 2>&1 & ); sleep 0.05; "$W" "$EXE" --quit >/dev/null 2>&1; sleep 3
wl_running && { fail "G3 start immediately followed by --quit leaves nothing running" "running"; pkill -f WheelLock.exe; } || pass "G3 start immediately followed by --quit leaves nothing running"
for i in $(seq 1 10); do ( "$W" "$EXE" >/dev/null 2>&1 & ); sleep 0.6; "$W" "$EXE" --quit >/dev/null 2>&1; done; sleep 2
wl_running && { fail "G4 10 quick start/quit cycles leave nothing running" "running"; pkill -f WheelLock.exe; } || pass "G4 10 quick start/quit cycles leave nothing running"
refocus; n=$(lines "$PL"); xdotool mousemove 500 300; dbl_right
check "G4b ...mouse normal (double right-click = 2 clicks)" "$(mev "$PL" "$n" | grep -cE '^(RDOWN|RDBL)$')/$(mode_now)" "2/normal"
gap

start_wl; refocus
r=$(tool taskbar); sleep 0.5
wl_running && echo "$r" | grep -q ok=1 && pass "G5 Explorer restart (TaskbarCreated) handled, still running" || fail "G5 TaskbarCreated" "$r"
xdotool mousemove 500 300; dbl_right; refocus
check "G5b ...still filtering after TaskbarCreated" "$(mode_now)" "down"
gap

# kill -9 in the middle of a swallowed double-click
xdotool mousemove 500 300
n=$(lines "$PL"); xdotool click 3 sleep 0.1 mousedown 3; sleep 0.3
kill -9 "$(wl_lpid)" 2>/dev/null; sleep 1.5; xdotool mouseup 3; sleep 0.6
wl_running && fail "G6 kill -9 stops it" "running" || pass "G6 kill -9 (mid double-click, 2nd press swallowed) stops it"
info "G6b ...app saw (orphan release expected: press was eaten, release arrived after hook died)" "$(mev "$PL" "$n")"
refocus
check "G6c ...mouse normal after kill" "$(mode_now)" "normal"
check "G6d ...right button not stuck" "$(rbtn_state)" "L=0 R=0 M=0"
gap; n=$(lines "$PL"); xdotool mousemove 500 300; dbl_right
check "G6e ...double right-click now = 2 normal clicks" "$(mev "$PL" "$n" | grep -cE '^(RDOWN|RDBL)$')" "2"
gap

for v in "" "/f"; do
    start_wl; refocus; xdotool mousemove 500 300; dbl_right
    "$W" taskkill $v /im WheelLock.exe >/dev/null 2>&1; for _ in $(seq 1 50); do wl_running || break; sleep 0.1; done
    wl_running && { fail "G7 taskkill $v stops it" "running"; pkill -9 -f WheelLock.exe; } || pass "G7 taskkill $v stops it"
    refocus; check "G7b ...mouse normal after taskkill $v" "$(mode_now)" "normal"; gap
done

start_wl; refocus; tool cmd 102 >/dev/null; sleep 0.4; refocus
r=$(pick 97); for _ in $(seq 1 50); do wl_running || break; sleep 0.1; done
wl_running && fail "G8 tray menu 'Exit' stops it" "$r running" || pass "G8 tray menu 'Exit' (from DOWN mode) stops it"
refocus; check "G8b ...hook gone, mouse normal after Exit" "$(mode_now)" "normal"
gap
start_wl; refocus
xdotool mousemove 900 500; tool tray rup >/dev/null; sleep 0.8; t=$(menu_top); l=$(menu_left)
xdotool mousemove $((l+60)) $((t+97)) sleep 0.2 click 1; ( WHEELLOCK_LOG="$(winpath "$WLLOG")" "$W" "$EXE" >/dev/null 2>&1 & ); sleep 5
dlg=$(xdotool search --onlyvisible --name '^WheelLock$' 2>/dev/null | head -1)
cntp=$(ps -eo stat=,args= | awk '$1 !~ /^Z/ && /WheelLock\.exe/ && !/awk/' | wc -l)
if [ -z "$dlg" ] && [ "$cntp" == 1 ] && tool info | grep -q 'wl=1'; then info "G9a relaunch ~0.2 s after tray Exit: new instance started"
else info "G9a relaunch ~0.2 s after tray Exit hit the old window during Wine's ~2 s teardown -> 'already running' dialog (answered No)" "dialog=${dlg:-none} procs=$cntp"
     [ -n "$dlg" ] && { xdotool key --window "$dlg" Tab; sleep 0.2; xdotool key --window "$dlg" Return; sleep 2.5; }; fi
stop_wl; sleep 0.5; start_wl; refocus
xdotool mousemove 900 500; tool tray rup >/dev/null; sleep 0.8; t=$(menu_top); l=$(menu_left)
xdotool mousemove $((l+60)) $((t+97)) sleep 0.2 click 1; sleep 2.3; ( WHEELLOCK_LOG="$(winpath "$WLLOG")" "$W" "$EXE" >/dev/null 2>&1 & ); sleep 5
dlg=$(xdotool search --onlyvisible --name '^WheelLock$' 2>/dev/null | head -1)
cntp=$(ps -eo stat=,args= | awk '$1 !~ /^Z/ && /WheelLock\.exe/ && !/awk/' | wc -l)
if [ -z "$dlg" ] && [ "$cntp" == 1 ] && tool info | grep -q 'wl=1'; then pass "G9 relaunch 2.3 s after tray Exit (old process still finishing): new instance starts, no dialog"
else fail "G9 relaunch 2.3 s after Exit" "dialog=${dlg:-none} procs=$cntp"; [ -n "$dlg" ] && { xdotool key --window "$dlg" Tab; sleep 0.2; xdotool key --window "$dlg" Return; sleep 2.5; }; fi
refocus; xdotool mousemove 500 300; dbl_right; refocus
check "G9b ...and the new instance works" "$(mode_now)" "down"
stop_wl; gap

# =========================================================================
echo "-- R. periodic re-hook (every 30 s)"
stop_wl; MR=$LOGDIR/llmon_rehook.log
t0=$(date +%s.%N); start_wl; tw=$(awk "BEGIN{printf \"%.1f\", $(date +%s.%N) - $t0 - 1.0}")   # hook installed within [0, tw] s
( "$W" "$BIN/agent_llmon.exe" "$(winpath "$MR")" >/dev/null 2>&1 & ); sleep 1.5
refocus; tool cmd 102 >/dev/null; sleep 0.4; refocus
b=$(lines "$MR"); n=$(lines "$PL"); xdotool mousemove 500 300; xdotool click --repeat 3 --delay 60 4; sleep 0.6
check "R1 at $(since_start $t0) s: DOWN mode blocks wheel-up; monitor (newer hook) still sees the 3 events" "$(mev "$PL" "$n" | grep -c 'WHEEL 120')/$(since "$MR" "$b" | grep -c 'LL WHEEL')" "0/3"
while [ "$(awk "BEGIN{print ($(date +%s.%N) - $t0 < 29.0)}")" == 1 ]; do sleep 0.1; done
n=$(lines "$PL"); s0=$(since_start $t0)
xdotool click --repeat 700 --delay 6 4; s1=$(since_start $t0); xdotool click --repeat 100 --delay 6 5; sleep 0.6
up=$(mev "$PL" "$n" | grep -c 'WHEEL 120'); dn=$(mev "$PL" "$n" | grep -c 'WHEEL -120')
check "R2 700 wheel-ups from ${s0} s to ${s1} s (re-hook due at 30..$(awk "BEGIN{print 30+$tw}") s): 0 leak; 100 downs after pass" "$up/$dn" "0/100"
while [ "$(awk "BEGIN{print ($(date +%s.%N) - $t0 < 36)}")" == 1 ]; do sleep 0.2; done
b=$(lines "$MR"); n=$(lines "$PL"); xdotool click --repeat 3 --delay 60 4; sleep 0.6
check "R3 at $(since_start $t0) s: re-hook happened (WheelLock now runs before the monitor) and still blocks" "$(mev "$PL" "$n" | grep -c 'WHEEL 120')/$(since "$MR" "$b" | grep -c 'LL WHEEL')" "0/0"
while [ "$(awk "BEGIN{print ($(date +%s.%N) - $t0 < 54)}")" == 1 ]; do sleep 0.2; done
want=down; bad=""; s0=$(since_start $t0)
for i in 1 2 3 4 5 6 7; do
    [ $want == down ] && want=up || want=down
    n=$(lines "$PL"); xdotool mousemove 500 300; xdotool click --repeat 2 --delay 120 3; sleep 0.7
    c=$(mev "$PL" "$n" | grep -cE '^(RDOWN|RDBL)$'); m=$(mode_now)
    [ "$c/$m" == "1/$want" ] || bad="$bad [#$i at $(since_start $t0)s: $c/$m want 1/$want]"
    sleep 0.6
done
check "R4 7 double right-clicks from ${s0} s to $(since_start $t0) s (span the 60 s re-hook): each toggles, 1 click seen" "${bad:-ok}" "ok"
check "R4b ...no button stuck" "$(rbtn_state)" "L=0 R=0 M=0"
check "R5 no 'rehook FAILED' in the debug log" "$(grep -c 'rehook FAILED' "$WLLOG")" "0"
pkill -f agent_llmon.exe; reset_normal; stop_wl; gap

# =========================================================================
echo "-- H. resources"
start_wl; refocus
P=$(wl_lpid)
cpu() { awk '{print $14+$15}' /proc/$P/stat; }
rss() { awk '/VmRSS/ {print $2}' /proc/$P/status; }
c0=$(cpu); sleep 10; c1=$(cpu)
[ $((c1-c0)) -le 2 ] && pass "H1 idle CPU over 10 s: $((c1-c0)) ticks (<=2 = ~0%)" || fail "H1 idle CPU" "$((c1-c0)) ticks / 10 s"
r0=$(rss)
xdotool mousemove 500 300
t0=$(date +%s%N); xdotool click --repeat 1500 --delay 2 4; xdotool click --repeat 1500 --delay 2 5; t1=$(date +%s%N)
args=(); for i in $(seq 1 200); do args+=(rd:-1,-1,0 ru:0 rd:-1,-1,0 ru:0); done
n=$(lines "$PL"); tool send "${args[@]}" >/dev/null; sleep 1.5
c2=$(cpu)
rd=$(mev "$PL" "$n" | grep -cE '^(RDOWN|RDBL)$')
refocus; m=$(mode_now)
check "H2 200 rapid double right-clicks: app saw 200 clicks, 200 toggles -> UP" "$rd/$m" "200/up"
sleep 2; r1=$(rss)
d=$((r1-r0))
[ $d -lt 2048 ] && pass "H3 RSS after 3000 wheel events + 200 toggles: ${r0} -> ${r1} kB (delta ${d} kB)" || fail "H3 memory growth" "${r0} -> ${r1} kB"
info "H4 CPU used by WheelLock during the 3000-event wheel flood + 200 toggles" "$((c2-c1)) ticks (1 tick = 10 ms)"
args=(); for i in $(seq 1 200); do args+=(rd:-1,-1,0 ru:0 rd:-1,-1,0 ru:0); done
tool send "${args[@]}" >/dev/null; sleep 2; r2=$(rss)
info "H5 RSS after another 200 toggles (looking for linear growth)" "${r1} -> ${r2} kB"
reset_normal; gap

# =========================================================================
echo "-- I. Wine-only / informative"
# hook thread stalled (SIGSTOP) - how is system input affected?
tool cmd 102 >/dev/null; sleep 0.4; refocus
n=$(lines "$PL"); kill -STOP "$P"; t0=$(date +%s%N)
xdotool click 5 click 5 click 4; xdotool mousemove 500 300 click 3; t1=$(date +%s%N)
sleep 2; kill -CONT "$P"; sleep 1
info "I1 WheelLock frozen (SIGSTOP 2 s) in DOWN mode, sent down,down,UP,right-click: xdotool took $(( (t1-t0)/1000000 )) ms; app received" "$(mev "$PL" "$n" | tr '\n' ' ')"
refocus; info "I1b ...after SIGCONT" "mode probe: $(mode_now) (down = hook still installed and filtering)"
reset_normal; xdotool mousemove 500 300; gap; dbl_right; refocus
info "I1c ...double right-click after the freeze -> mode" "$(mode_now) (down = hook still installed)"
reset_normal; gap

# left-handed (swapped buttons)
tool swap 1 >/dev/null; sleep 0.3
n=$(lines "$PL"); xdotool mousemove 500 300; xdotool click --repeat 2 --delay 120 1; sleep 0.8
a=$(mev "$PL" "$n" | tr '\n' ' '); tool swap 0 >/dev/null; refocus; ma=$(mode_now)
reset_normal; gap
tool swap 1 >/dev/null; sleep 0.3
n=$(lines "$PL"); xdotool mousemove 500 300; xdotool click --repeat 2 --delay 120 3; sleep 0.8
b=$(mev "$PL" "$n" | tr '\n' ' '); tool swap 0 >/dev/null; refocus; mb=$(mode_now)
info "I2 [INCONCLUSIVE: Wine sets SM_SWAPBUTTON=1 but does not swap X input] buttons swapped: PHYSICAL-LEFT double-click (= their secondary/context button)" "$a -> mode $ma"
info "I2b buttons swapped: PHYSICAL-RIGHT double-click (= their PRIMARY, e.g. opening a file)" "$b -> mode $mb"
tool swap 0 >/dev/null
reset_normal

stop_wl; pkill -f agent_probe.exe
echo
echo "RESULT: $PASS passed, $FAIL failed, $INFO info   (logs: $LOGDIR)"
[ $FAIL -eq 0 ]
