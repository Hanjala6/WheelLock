#!/usr/bin/env bash
# Adversarial tests for the WheelLock v1.1 features (independent test agent):
# left-click trigger, toggle cooldown, input delay, fixed-size steps, settings
# window, saved settings. Same Wine/Xvfb setup as run_agent_tests.sh.
#   PASS / FAIL = spec expectation met / violated, INFO = recorded behaviour.
source "$(dirname "$0")/agent_lib.sh"

restart()    { stop_wl; start_wl; refocus; }          # uses $CFG
toggles()    { wlsince "$1" | grep -c '^toggle:'; }    # switches logged since WL log line N
show_set()   { tool tray lup >/dev/null; sleep 0.9; }  # open / raise the settings window
nwheel()     { mev "$PL" "$1" | grep -c "^WHEEL $2\$"; }
allwheel()   { mev "$PL" "$1" | grep -c '^WHEEL'; }
# mode from one wheel-up + one wheel-down (works with fixed steps too)
mode2() {
    local n; n=$(lines "$PL")
    xdotool click 4; sleep 0.25; xdotool click 5; sleep 0.6
    local u d; u=$(mev "$PL" "$n" | grep -c '^WHEEL [1-9]'); d=$(mev "$PL" "$n" | grep -c '^WHEEL -')
    if [ "$u" -gt 0 ] && [ "$d" -gt 0 ]; then echo normal; elif [ "$d" -gt 0 ]; then echo down
    elif [ "$u" -gt 0 ]; then echo up; else echo "none"; fi
}
cool() { sleep 1.2; }   # > 1 s toggle cooldown
# settings windows that exist / are visible (Windows-side; Wine needs ~2 s to finish closing one without a WM)
set_count() { tool setlist | sed -n 's/^settings_windows=//p'; }
set_gone()  { for _ in $(seq 1 40); do [ "$(set_count)" == 0 ] && { echo gone; return; }; sleep 0.1; done; echo "still there"; }
set_raw() { printf 'Windows Registry Editor Version 5.00\r\n\r\n[HKEY_CURRENT_USER\\Software\\WheelLock]\r\n%s' "$1" > "$LOGDIR/raw.reg"
            "$W" reg import "$(winpath "$LOGDIR/raw.reg")" >/dev/null 2>&1; }
del_key() { "$W" reg delete 'HKCU\Software\WheelLock' /f >/dev/null 2>&1; }

echo "== WheelLock v1.1 adversarial tests (independent agent) =="
[ -f "$EXE" ] || { echo "missing $EXE"; exit 2; }
pgrep -x Xvfb >/dev/null || { Xvfb "$DISPLAY" -screen 0 1280x800x24 >/dev/null 2>&1 & sleep 2; }
"$W" "$EXE" --quit >/dev/null 2>&1; pkill -f agent_probe.exe; sleep 0.5
start_probe v11 none

# =========================================================================
echo "-- L. double LEFT-click trigger (no fixed step, no delay)"
CFG="0 0 6 0" restart
check "L0 starts in normal mode" "$(mode2)" "normal"
n=$(lines "$PL"); w=$(lines "$WLLOG")
xdotool mousemove 500 300 click --repeat 2 --delay 120 1; sleep 0.8
check "L1 double left-click: app gets BOTH clicks incl. its own double-click message" "$(mev "$PL" "$n" | tr '\n' ' ')" "LDOWN LUP LDBL LUP "
check "L1b ...switched exactly once -> DOWN" "$(toggles "$w")/$(mode2)" "1/down"
tool cmd 101 >/dev/null; cool
n=$(lines "$PL"); w=$(lines "$WLLOG")
xdotool mousemove 520 320 click --repeat 3 --delay 120 1; sleep 0.8
check "L2 triple-click (paragraph select): all 3 clicks reach the app, 1 switch" "$(mev "$PL" "$n" | grep -cE '^(LDOWN|LDBL)$')/$(toggles "$w")" "3/1"
tool cmd 101 >/dev/null; cool
n=$(lines "$PL"); w=$(lines "$WLLOG")
xdotool mousemove 540 340 click --repeat 4 --delay 120 1; sleep 0.8
check "L3 quad-click within ~0.6 s: all 4 clicks reach the app, 1 switch (cooldown)" "$(mev "$PL" "$n" | grep -cE '^(LDOWN|LDBL)$')/$(toggles "$w")" "4/1"
tool cmd 101 >/dev/null; cool
n=$(lines "$PL"); w=$(lines "$WLLOG")
xdotool mousemove 300 300 click 1 sleep 0.1 mousedown 1 sleep 0.05 mousemove 400 300 sleep 0.05 mousemove 600 320 sleep 0.05 mouseup 1; sleep 0.8
check "L4 double-click-and-drag (word-wise select): press/drag/release reach the app, 1 switch" "$(mev "$PL" "$n" | tr '\n' ' ')/$(toggles "$w")" "LDOWN LUP LDBL LUP /1"
check "L4b ...no button stuck" "$(rbtn_state)" "L=0 R=0 M=0"
tool cmd 101 >/dev/null; cool
n=$(lines "$PL"); w=$(lines "$WLLOG")
xdotool mousemove 300 300 mousedown 1 sleep 0.05 mousemove 450 300 sleep 0.05 mousemove 600 300 sleep 0.05 mouseup 1 sleep 0.1 click 1; sleep 0.8
check "L5 left-drag, then quick click at the drop point: 2 normal clicks, no switch" "$(mev "$PL" "$n" | grep -cE '^(LDOWN|LDBL)$')/$(toggles "$w")" "2/0"
cool
n=$(lines "$PL"); w=$(lines "$WLLOG")
xdotool mousemove 500 300; xdotool click --repeat 2 --delay 120 3; sleep 0.8
check "L6 double RIGHT-click while trigger is LEFT: both right clicks reach the app, no switch" "$(mev "$PL" "$n" | grep -cE '^(RDOWN|RDBL)$')/$(toggles "$w")" "2/0"
cool
n=$(lines "$PL"); w=$(lines "$WLLOG")
xdotool mousemove 500 300 click 1 sleep 0.08 click 3 sleep 0.08 click 1; sleep 0.8
check "L7 L,R,L quickly at one spot: not a double, no switch" "$(toggles "$w")" "0"
cool
n=$(lines "$PL"); w=$(lines "$WLLOG")
xdotool mousemove 500 300 click 1 sleep 0.08 click 2 sleep 0.08 click 1 sleep 0.08 click 8 sleep 0.08 click 1; sleep 0.8
check "L8 L,M,L,X1,L quickly: no switch" "$(toggles "$w")" "0"
cool
n=$(lines "$PL"); w=$(lines "$WLLOG")
xdotool mousemove 560 300; xdotool click --repeat 10 --delay 30 1; sleep 0.8
check "L9 10 rapid left clicks (~0.6 s): none swallowed, 1 switch" "$(mev "$PL" "$n" | grep -cE '^(LDOWN|LDBL)$')/$(mev "$PL" "$n" | grep -c '^LUP$')/$(toggles "$w")" "10/10/1"
tool cmd 101 >/dev/null; cool
# timing with event timestamps (SendInput): double-click window and 1 s cooldown
xdotool mousemove 500 300
T=$(( $(tail -1 "$PL" | tr -d '\r' | cut -d' ' -f1) + 400000 ))
for g in 500 501; do
    w=$(lines "$WLLOG"); tool send ld:-1,-1,$T lu:$((T+20)) ld:-1,-1,$((T+g)) lu:$((T+g+20)) >/dev/null; sleep 0.6
    check "L10 left presses ${g} ms apart (event time): switches=$([ $g -le 500 ] && echo 1 || echo 0)" "$(toggles "$w")" "$([ $g -le 500 ] && echo 1 || echo 0)"
    tool cmd 101 >/dev/null; sleep 0.4; T=$((T+100000))
done
for x in 999 1000; do
    w=$(lines "$WLLOG")
    tool send ld:-1,-1,$T lu:$((T+20)) ld:-1,-1,$((T+100)) lu:$((T+120)) \
              ld:-1,-1,$((T+x)) lu:$((T+x+20)) ld:-1,-1,$((T+x+100)) lu:$((T+x+120)) >/dev/null; sleep 0.6
    want=$([ $x -ge 1000 ] && echo 2/up || echo 1/down)
    check "L11 2nd double-click ${x} ms after a switch (event time): cooldown -> $want" "$(toggles "$w")/$(mode2)" "$want"
    tool cmd 101 >/dev/null; sleep 0.4; T=$((T+100000))
done
check "L12 LEFT trigger never runs the context-menu fixer and never injects Esc" "$(grep -c 'menu-fix' "$WLLOG")/$(esc_inj "$PL" 0)" "0/0"
check "L13 no button stuck after the L section" "$(rbtn_state)" "L=0 R=0 M=0"
info "L14 design note: with the LEFT trigger every ordinary double-click (open a file, select a word) also flips DOWN/UP"

# =========================================================================
echo "-- F. fixed step size (right trigger, delay 0)"
for N in 6 1 40; do
    CFG="1 1 $N 0" restart; tool cmd 102 >/dev/null; sleep 0.4; refocus
    n=$(lines "$PL"); xdotool mousemove 500 300; xdotool click --repeat 5 --delay 200 5; sleep 1.2
    check "F1 N=$N, DOWN: 5 wheel-down notches -> exactly $((5*N)) x 'WHEEL -120', nothing else" "$(nwheel "$n" -120)/$(allwheel "$n")" "$((5*N))/$((5*N))"
    n=$(lines "$PL"); xdotool click --repeat 3 --delay 200 4; sleep 1.0
    check "F1b N=$N, DOWN: 3 wheel-up notches blocked" "$(allwheel "$n")" "0"
    n=$(lines "$PL"); sleep 2
    check "F1c N=$N: no extra scrolling afterwards (no feedback loop)" "$(allwheel "$n")" "0"
done
CFG="1 1 6 0" restart; tool cmd 103 >/dev/null; sleep 0.4; refocus
n=$(lines "$PL"); xdotool click --repeat 3 --delay 200 4; xdotool click --repeat 3 --delay 200 5; sleep 1.0
check "F2 UP mode, N=6: 3 up notches -> 18 x +120, downs blocked" "$(nwheel "$n" 120)/$(allwheel "$n")" "18/18"
tool cmd 102 >/dev/null; sleep 0.4; refocus
n=$(lines "$PL"); tool send wheel:-1 wheel:-30 wheel:-119 wheel:-240 wheel:30 wheel:1 >/dev/null; sleep 1.0
check "F3 DOWN N=6, delay 0: hi-res -1,-30,-119,-240 (=390 travel) -> 2 steps (12 x -120); +30,+1 blocked" "$(nwheel "$n" -120)/$(allwheel "$n")" "12/12"
tool cmd 103 >/dev/null; sleep 0.3; tool cmd 102 >/dev/null; sleep 0.4      # mode change clears the leftover travel
n=$(lines "$PL"); tool send wheel:-40 wheel:-40 wheel:-40 >/dev/null; sleep 0.8
check "F3b delay 0: 3 x -40 in one roll -> one step (6)" "$(nwheel "$n" -120)" "6"
n=$(lines "$PL"); tool send wheel:-40 wheel:-40 >/dev/null; sleep 0.6; tool send wheel:-40 >/dev/null; sleep 0.8
check "F3c delay 0: 2 x -40, pause 0.6 s, -40 -> no step (old travel forgotten after 300 ms)" "$(allwheel "$n")" "0"
n=$(lines "$PL"); xdotool click 6 click 7; tool send hwheel:120 hwheel:-30 >/dev/null; sleep 0.6
check "F4 DOWN N=6: horizontal wheel untouched (1:1, original deltas)" "$(mev "$PL" "$n" | tr '\n' ' ')" "HWHEEL -120 HWHEEL 120 HWHEEL 120 HWHEEL -30 "
n=$(lines "$PL"); xdotool keydown ctrl; sleep 0.1; xdotool click 5; sleep 0.4; xdotool click 4; sleep 0.6; xdotool keyup ctrl; sleep 0.3
check "F5 Ctrl+wheel in DOWN N=6 (zoom) passes untouched: 1 down + 1 up, both with Ctrl" "$(nwheel "$n" -120)/$(nwheel "$n" 120)/$(mev "$PL" "$n" | grep -c 'WHEEL_MK ctrl=1')" "1/1/2"
tool cmd 101 >/dev/null; sleep 0.4; refocus
n=$(lines "$PL"); xdotool click --repeat 4 --delay 40 5; xdotool click --repeat 4 --delay 40 4; tool send wheel:-30 wheel:15 >/dev/null; sleep 0.8
check "F6 NORMAL mode with fixed step on: untouched (4 down, 4 up 1:1, -30/+15 unchanged)" "$(mev "$PL" "$n" | tr '\n' ' ')" "WHEEL -120 WHEEL -120 WHEEL -120 WHEEL -120 WHEEL 120 WHEEL 120 WHEEL 120 WHEEL 120 WHEEL -30 WHEEL 15 "

CFG="1 1 6 250" restart; tool cmd 102 >/dev/null; sleep 0.4; refocus
n=$(lines "$PL"); tool send wheel:-2 >/dev/null; sleep 0.8
check "F7 delay 250: a single tiny event (-2) gives one full step (6)" "$(nwheel "$n" -120)" "6"

# =========================================================================
echo "-- D. input delay (event timestamps)"
CFG="1 0 6 250" restart; tool cmd 102 >/dev/null; sleep 0.4; refocus
T=$(( $(tail -1 "$PL" | tr -d '\r' | cut -d' ' -f1) + 500000 ))
n=$(lines "$PL"); tool send wheelt:-120,$T wheelt:-120,$((T+249)) wheelt:-120,$((T+250)) wheelt:-120,$((T+499)) wheelt:-120,$((T+500)) >/dev/null; sleep 0.6
check "D1 delay 250, events at +0,+249,+250,+499,+500 ms -> accepted +0,+250,+500 (3)" "$(nwheel "$n" -120)" "3"
T=$((T+100000))
n=$(lines "$PL"); tool send wheelt:-120,$T wheelt:-120,$((T+10)) >/dev/null; sleep 0.5
check "D2 control: 2nd event 10 ms later is dropped" "$(nwheel "$n" -120)" "1"
T=$((T+100000))
n=$(lines "$PL"); tool send wheelt:-120,$T >/dev/null; tool cmd 103 >/dev/null; sleep 0.3; tool cmd 102 >/dev/null; sleep 0.3
tool send wheelt:-120,$((T+10)) >/dev/null; sleep 0.5
check "D3 mode switch (tray) resets the delay: event 10 ms later accepted" "$(nwheel "$n" -120)" "2"
T=$((T+100000))
n=$(lines "$PL"); tool send wheelt:-120,$T rd:-1,-1,$((T+2)) ru:$((T+4)) rd:-1,-1,$((T+6)) ru:$((T+8)) wheelt:120,$((T+12)) >/dev/null; sleep 0.6
check "D4 double right-click switch DOWN->UP resets the delay: up event 12 ms later accepted" "$(nwheel "$n" -120)/$(nwheel "$n" 120)" "1/1"
tool cmd 102 >/dev/null; sleep 0.4; T=$((T+100000))
n=$(lines "$PL"); tool send wheelt:-120,$T wheelt:120,$((T+260)) wheelt:-120,$((T+270)) >/dev/null; sleep 0.6
check "D5 a blocked wrong-way event does not restart the delay (+270 accepted)" "$(nwheel "$n" -120)/$(nwheel "$n" 120)" "2/0"
info "D6 note: events from other software (SendInput without WheelLock's tag) are filtered and delayed like real wheel input, by design"
# steady roll: constant step rate
CFG="1 1 2 250" restart; tool cmd 102 >/dev/null; sleep 0.4; refocus
n=$(lines "$PL"); t0=$(date +%s%N); xdotool mousemove 500 300; xdotool click --repeat 80 --delay 20 5; t1=$(date +%s%N); sleep 1
ts=$(tail -n +$((n+1)) "$PL" | tr -d '\r' | awk '$2=="WHEEL" && $3=="-120" {print $1}')
steps=$(echo "$ts" | awk 'NR==1{s=$1; c=1; next} {if ($1-s>60) {print c; s=$1; c=1} else c++} END{print c}')
starts=$(echo "$ts" | awk 'NR==1{s=$1; print s; next} {if ($1-s>60) {s=$1; print s}}')
iv=$(echo "$starts" | awk 'NR>1{printf "%d ", $1-p} {p=$1}')
roll=$(( (t1-t0)/1000000 ))
okiv=$(echo "$iv" | awk '{ok=1; for(i=1;i<=NF;i++) if ($i<230 || $i>340) ok=0; print ok}')
check "D7 steady roll for ${roll} ms (N=2, delay 250): every step exactly 2 notches" "$(echo "$steps" | sort -u | tr '\n' ' ')" "2 "
check "D7b ...steps 230-340 ms apart (constant rate). intervals: $iv" "$okiv" "1"

# =========================================================================
echo "-- X. flooding: 40 notches per step, no delay"
CFG="1 1 40 0" restart; tool cmd 102 >/dev/null; sleep 0.4; refocus
P=$(wl_lpid); cpu() { awk '{print $14+$15}' /proc/$P/stat; }
for k in 50 150; do
    n=$(lines "$PL"); w=$(lines "$WLLOG"); c0=$(cpu); t0=$(date +%s%N)
    xdotool mousemove 500 300; xdotool click --repeat $k --delay 3 5; t1=$(date +%s%N)
    prev=-1; for _ in $(seq 1 60); do cur=$(nwheel "$n" -120); [ "$cur" == "$prev" ] && break; prev=$cur; sleep 0.7; done
    t2=$(date +%s%N); c1=$(cpu); dr=$(wlsince "$w" | grep -c 'step dropped')
    first=$(tail -n +$((n+1)) "$PL" | tr -d '\r' | awk '$2=="WHEEL"{print $1; exit}'); last=$(tail -n +$((n+1)) "$PL" | tr -d '\r' | awk '$2=="WHEEL"{l=$1} END{print l}')
    check "X1 fast roll of $k notches: every step sent whole or dropped as stale ($dr dropped) -> $((40*(k-dr))) events" "$(nwheel "$n" -120)/$(allwheel "$n")" "$((40*(k-dr)))/$((40*(k-dr)))"
    info "X1b ...roll took $(( (t1-t0)/1000000 )) ms, app received them over $((last-first)) ms, all done $(( (t2-t1)/1000000 )) ms after the roll; WheelLock CPU $((c1-c0)) ticks"
    n=$(lines "$PL"); sleep 2
    check "X1c ...nothing more arrives afterwards (no runaway)" "$(allwheel "$n")" "0"
    n=$(lines "$PL"); xdotool click 4; sleep 0.4; xdotool click 5; sleep 1.0
    check "X1d ...hook still alive: up blocked, 1 down -> 40" "$(nwheel "$n" 120)/$(nwheel "$n" -120)" "0/40"
done
tool cmd 103 >/dev/null; sleep 0.3; tool cmd 102 >/dev/null; sleep 0.4
n=$(lines "$PL"); args=(); for i in $(seq 1 60); do args+=(wheel:-2); done; tool send "${args[@]}" >/dev/null; sleep 2
check "X2 hi-res: 60 tiny events (delta -2 each = 1 notch of travel), N=40, delay 0 -> exactly 1 step (40)" "$(nwheel "$n" -120)" "40"
check "X3 quit after flooding is clean" "$(stop_wl; wl_running && echo running || echo stopped)" "stopped"

# =========================================================================
echo "-- B. scrolling while WheelLock's UI thread is blocked (Explorer hung)"
EXP=$(ps -eo pid=,args= | awk '/explorer\.exe \/desktop/ && !/awk/ {print $1; exit}')
trap 'cleanup; [ -n "${EXP:-}" ] && kill -CONT $EXP 2>/dev/null' EXIT
if [ -n "$EXP" ]; then
    for fx in 1 0; do
        CFG="1 $fx 3 0" restart; tool cmd 102 >/dev/null; sleep 0.4; refocus
        n=$(lines "$PL"); xdotool mousemove 500 300 click 5; sleep 0.8; ctl=$(allwheel "$n")
        kill -STOP $EXP; tool cmd 102 >/dev/null; sleep 1.0          # mode confirm -> tray_set -> Shell_NotifyIcon blocks
        n=$(lines "$PL"); xdotool click --repeat 3 --delay 200 5; xdotool click 4; sleep 2.0
        during=$(mev "$PL" "$n" | grep '^WHEEL' | tr '\n' ' ')
        kill -CONT $EXP; sleep 2.0; after=$(mev "$PL" "$n" | grep -c '^WHEEL -120')
        if [ $fx == 1 ]; then
            check "B1 fixed step on, Explorer frozen: 3 notches still scroll while frozen (control: 1 notch=$ctl events)" "$(echo "$during" | grep -o 'WHEEL -120' | wc -l)" "9"
            info "B1b ...after Explorer resumed, total delivered: $after (queued steps arrive late as a burst)"
        else
            check "B2 fixed step off, Explorer frozen: 3 notches pass while frozen (hook thread independent)" "$(echo "$during" | grep -o 'WHEEL -120' | wc -l)" "3"
        fi
    done
else info "B0 Wine explorer process not found; skipped"; fi

# =========================================================================
echo "-- A. a step that can't be sent within 500 ms is dropped (no late burst)"
# A passive mouse hook installed BEFORE WheelLock runs after it, so it sees only the
# injected (tagged) steps. Frozen, it makes SendInput in the step thread wait (Wine
# waits for every hook), so the steps queued meanwhile get older than 500 ms.
stop_wl; MA=$LOGDIR/llmon_age.log
( "$W" "$BIN/agent_llmon.exe" "$(winpath "$MA")" >/dev/null 2>&1 & ); sleep 1.5
LLM=$(ps -eo pid=,args= | awk '/agent_llmon\.exe/ && !/awk/ {print $1; exit}')
trap 'cleanup; [ -n "${EXP:-}" ] && kill -CONT $EXP 2>/dev/null; [ -n "${LLM:-}" ] && kill -CONT $LLM 2>/dev/null' EXIT
CFG="1 1 3 0" start_wl; refocus; tool cmd 102 >/dev/null; sleep 0.4; refocus
n=$(lines "$PL"); xdotool mousemove 500 300 click 5; sleep 0.8; ctl=$(allwheel "$n")
if [ -n "$LLM" ]; then
    w=$(lines "$WLLOG"); n=$(lines "$PL"); kill -STOP $LLM
    xdotool click --repeat 6 --delay 60 5; sleep 3; kill -CONT $LLM; sleep 3
    dr=$(wlsince "$w" | grep -c 'step dropped'); got=$(nwheel "$n" -120)
    info "A1 hook frozen 3 s, 6 notches rolled (control 1 notch=$ctl): delivered $got events, WheelLock log: $dr 'step dropped: too late'"
    if [ "$dr" -ge 1 ]; then check "A1b ...every queued step was either sent or dropped (delivered = 3 x (6 - dropped))" "$got" "$((3*(6-dr)))"
    else info "A1b ...could not provoke a step older than 500 ms here (SendInput did not wait)"; fi
fi
pkill -f agent_llmon.exe; LLM=""; stop_wl

# =========================================================================
echo "-- S. settings window"
CFG="1 0 6 0" restart
show_set
check "S1 tray left-click opens Settings (foreground)" "$(tool settings | head -1 | grep -o 'visible=1 iconic=0 fg=1')" "visible=1 iconic=0 fg=1"
check "S1b ...shows the saved config (left=0,right=1,fixed=0,amount=6 disabled,delay=0 'off',Normal)" \
      "$(setv 201),$(setv 202),$(setv 203),$(setv 204)/$(seten 204),$(setv 208)/$(sett 209),$(setv 210)" "0,1,0,6/0,0/off,1"
( "$W" "$EXE" >/dev/null 2>&1 & ); sleep 2.5
check "S2 2nd launch while open: still one settings window, one process" \
      "$(xdotool search --name '^WheelLock settings$' 2>/dev/null | wc -l)/$(ps -eo stat=,args= | awk '$1 !~ /^Z/ && /WheelLock\.exe/ && !/awk/' | wc -l)" "1/1"
# trigger radios, live
xdotool mousemove $(setxy 201) click 1; sleep 0.6
check "S3 click 'Double LEFT-click': saved at once" "$(reg_val TriggerRight)/$(setv 201)" "0/1"
refocus; cool; w=$(lines "$WLLOG"); xdotool mousemove 150 300 click --repeat 2 --delay 120 1; sleep 0.8
check "S3b ...works live without restart (double left-click switches)" "$(toggles "$w")/$(mode2)" "1/down"
tool cmd 101 >/dev/null; sleep 0.3; show_set
xdotool mousemove $(setxy 202) click 1; sleep 0.6
check "S3c click 'Double RIGHT-click': saved" "$(reg_val TriggerRight)" "1"
refocus; cool; w=$(lines "$WLLOG"); xdotool mousemove 150 300 click --repeat 2 --delay 120 1; sleep 0.8
c1=$(toggles "$w"); cool; xdotool mousemove 150 300; xdotool click --repeat 2 --delay 120 3; sleep 0.8
check "S3d ...live: double left-click no longer switches, double right-click does" "$c1/$(toggles "$w")" "0/1"
tool cmd 101 >/dev/null; sleep 0.3; show_set
# fixed checkbox, live
xdotool mousemove $(setxy 203) click 1; sleep 0.6
check "S4 tick 'Fixed scroll amount': saved, Amount enabled" "$(reg_val FixedStep)/$(seten 204)/$(seten 207)" "1/1/1"
tool cmd 102 >/dev/null; sleep 0.3; refocus; n=$(lines "$PL"); xdotool mousemove 150 300 click 5; sleep 0.8
check "S4b ...live: 1 notch -> 6 events" "$(nwheel "$n" -120)" "6"
show_set
# keyboard on the Amount trackbar
xdotool mousemove $(setxy 203) click 1; sleep 0.4; xdotool mousemove $(setxy 203) click 1; sleep 0.4   # untick + tick: focus on checkbox, fixed=1
xdotool key Tab; sleep 0.3; f=$(setfocus)
check "S5 Tab from the checkbox moves focus to the Amount slider" "$f" "204"
xdotool key End; sleep 0.4
check "S5b End -> 40 notches, saved, labels updated" "$(setv 204)/$(reg_val StepNotches)/$(sett 205)" "40/40/40 notches"
info "S5c hint label at 40 notches" "$(sett 206)"
xdotool key Home; sleep 0.3; a=$(setv 204); xdotool key Right; sleep 0.3; b=$(setv 204); xdotool key Next; sleep 0.3; c=$(setv 204)
check "S5d Home / Right / PgDn -> 1 / 2 / 7, saved" "$a/$b/$c/$(reg_val StepNotches)" "1/2/7/7"
refocus; n=$(lines "$PL"); xdotool mousemove 150 300 click 5; sleep 0.8
check "S5e ...live: 1 notch -> 7 events" "$(nwheel "$n" -120)" "7"
show_set
xdotool mousemove $(setxy 207) click 1; sleep 0.5
check "S6 'Standard' button -> 6 notches (~4/5 of 800 px at 100 px/notch), saved" "$(setv 204)/$(reg_val StepNotches)" "6/6"
info "S6b hint label for Standard" "$(sett 206)"
# Enter on a focused push button
xdotool mousemove $(setxy 204) click 1; sleep 0.3; xdotool key End; sleep 0.3      # amount 40, focus on slider
xdotool key Tab; sleep 0.3; f=$(setfocus); xdotool key Return; sleep 0.6
s_open=$(tool setlist | grep -c 'visible=1' | grep -v '^0$'); s_n=$(reg_val StepNotches)
if [ "$f" == 207 ] && [ -n "$s_open" ] && [ "$s_n" == 6 ]; then pass "S7 Enter on the focused 'Standard' button applies Standard"
else fail "S7 Enter on the focused 'Standard' button applies Standard" "focus=$f window_open=$([ -n "$s_open" ] && echo yes || echo no) StepNotches=$s_n"; fi
[ -z "$s_open" ] && show_set
xdotool mousemove $(setxy 204) click 1; sleep 0.3; xdotool key End; sleep 0.3      # amount 40 again
xdotool key Tab; sleep 0.3; xdotool key space; sleep 0.5
check "S7b Space on the focused 'Standard' button applies it, window stays open" "$(tool setlist | grep -c 'visible=1')/$(reg_val StepNotches)" "1/6"
# delay slider
xdotool key Tab; sleep 0.3; f=$(setfocus); xdotool key End; sleep 0.4
check "S8 Tab -> Delay slider; End -> 1500 ms, saved" "$f/$(setv 208)/$(sett 209)/$(reg_val DelayMs)" "208/60/1500 ms/1500"
xdotool key Home; sleep 0.3; a="$(sett 209)/$(reg_val DelayMs)"; for _ in $(seq 1 10); do xdotool key Right; done; sleep 0.5
check "S8b Home -> 'off' (0); 10x Right -> 250 ms" "$a/$(sett 209)/$(reg_val DelayMs)" "off/0/250 ms/250"
refocus; T=$(( $(tail -1 "$PL" | tr -d '\r' | cut -d' ' -f1) + 700000 ))
n=$(lines "$PL"); tool send wheelt:-120,$T wheelt:-120,$((T+100)) wheelt:-120,$((T+260)) >/dev/null; sleep 0.8
check "S8c ...live: delay 250 + fixed 6: events at +0,+100,+260 -> 2 steps (12)" "$(nwheel "$n" -120)" "12"
show_set
# mode radios
xdotool mousemove $(setxy 212) click 1; sleep 0.6; refocus
check "S9 'Up only' radio -> UP mode live" "$(mode2)" "up"
show_set; xdotool mousemove $(setxy 210) click 1; sleep 0.6; refocus
check "S9b 'Normal' radio -> normal" "$(mode2)" "normal"
# switching while the window is open updates its radios
cool; xdotool mousemove 150 300; xdotool click --repeat 2 --delay 120 3; sleep 0.8
check "S10 a double right-click while Settings is open updates its Mode radios" "$(setv 210)/$(setv 211)/$(setv 212)" "0/1/0"
tool cmd 101 >/dev/null; sleep 0.3
# Tab order and arrows in the trigger group
show_set; xdotool mousemove $(setxy 202) click 1; sleep 0.3
seq=""; for _ in $(seq 1 9); do xdotool key Tab; sleep 0.25; seq="$seq $(setfocus)"; done
info "S11 Tab order starting at the trigger radios:$seq"
for want in 203 204 207 208 213 2; do echo " $seq " | grep -q " $want " || seq="$seq MISSING:$want"; done
check "S11b Tab reaches Fixed, Amount, Standard, Delay, Exit, Close" "$(echo "$seq" | grep -c MISSING)" "0"
xdotool mousemove $(setxy 202) click 1; sleep 0.3; xdotool key Up; sleep 0.5
check "S12 Up arrow in the trigger group selects LEFT and saves it" "$(setv 201)/$(reg_val TriggerRight)/$(setfocus)" "1/0/201"
xdotool key Down; sleep 0.5
check "S12b Down arrow selects RIGHT again" "$(setv 202)/$(reg_val TriggerRight)" "1/1"
# scrolling with the pointer over a slider of the open settings window
tool cmd 102 >/dev/null; sleep 0.3; show_set; xdotool mousemove $(setxy 204) click 1; sleep 0.3; xdotool key Home; sleep 0.3
xdotool key Right Right; sleep 0.3; before="$(setv 204)/$(reg_val StepNotches)"      # 3 notches
xdotool mousemove $(setxy 204); sleep 0.2; xdotool click 5; sleep 0.8
after="$(setv 204)/$(reg_val StepNotches)"
if [ "$before" == "$after" ]; then pass "S13 one wheel notch over the focused Amount slider (DOWN, fixed) leaves the setting alone"
else info "S13 one wheel notch over the focused Amount slider (DOWN mode, fixed 3) CHANGES the saved setting: $before -> $after (slider eats the injected steps)"; fi
xdotool mousemove $(setxy 208); sleep 0.2; b2="$(setv 208)"; xdotool click 5; sleep 0.8
info "S13b ...same over the Delay slider: position $b2 -> $(setv 208) (DelayMs now $(reg_val DelayMs))"
tool cmd 101 >/dev/null; sleep 0.3
# Esc and Close
show_set; xdotool mousemove $(setxy 202) click 1; sleep 0.3; xdotool key Escape; sleep 0.5
check "S14 Esc closes Settings (window destroyed), app keeps running" "$(set_gone)/$(wl_running && echo running)" "gone/running"
show_set; xdotool mousemove $(setxy 2) click 1; sleep 0.5
check "S14b 'Close' button closes Settings" "$(set_gone)" "gone"
# Exit from settings
tool cmd 102 >/dev/null; sleep 0.3; show_set; xdotool mousemove $(setxy 213) click 1
for _ in $(seq 1 60); do wl_running || break; sleep 0.1; done
check "S15 'Exit WheelLock' in Settings stops the app" "$(wl_running && echo running || echo stopped)" "stopped"
refocus; check "S15b ...hook gone (wheel normal), settings still saved" "$(mode2)/$([ -n "$(reg_val StepNotches)" ] && echo saved)" "normal/saved"
CFG="1 0 6 0" start_wl; refocus; show_set; stop_wl
check "S16 --quit while Settings is open stops it" "$(wl_running && echo running || echo stopped)/$(set_count)" "stopped/0"

# =========================================================================
echo "-- R. saved settings robustness"
rcase() {   # <desc> <TriggerRight> <FixedStep> <StepNotches> <DelayMs> <want: left,right,fixed,amount,delaypos,delaylabel>
    set_cfg "$2" "$3" "$4" "$5"; NO_CFG=1 start_wl; refocus; show_set
    check "R1 $1" "$(setv 201),$(setv 202),$(setv 203),$(setv 204),$(setv 208),$(sett 209)" "$6"
    stop_wl
}
rcase "TriggerRight=7, Notches=0, Delay=37 -> right, 1 notch, 25 ms" 7 1 0 37 "0,1,1,1,1,25 ms"
rcase "Notches=0xFFFFFFFF (-1), Delay=0xFFFFFFFB (-5) -> 40, 1500 ms" 1 1 4294967295 4294967291 "0,1,1,40,60,1500 ms"
rcase "Notches=1000, Delay=38 -> 40, 50 ms" 0 1 1000 38 "1,0,1,40,2,50 ms"
rcase "Delay=1501 -> 1500 ms, FixedStep=9 -> on" 1 9 6 1501 "0,1,1,6,60,1500 ms"
set_cfg 1 1 1000 0; NO_CFG=1 start_wl; tool cmd 102 >/dev/null; sleep 0.4; refocus
n=$(lines "$PL"); xdotool mousemove 500 300 click 5; sleep 1.0
check "R2 StepNotches=1000 really scrolls 40 per notch (clamped), not 1000" "$(nwheel "$n" -120)" "40"
stop_wl
set_raw "$(printf '"TriggerRight"=hex:01\r\n"FixedStep"="1"\r\n"StepNotches"="abc"\r\n"DelayMs"=hex(b):00,10,00,00,00,00,00,00\r\n')"
NO_CFG=1 start_wl; refocus; show_set
check "R3 wrong value types (binary/string/qword) -> defaults (left, fixed, 6, 250 ms)" "$(setv 201),$(setv 203),$(setv 204),$(sett 209)" "1,1,6,250 ms"
stop_wl
del_key; NO_CFG=1 start_wl; sleep 1
check "R4 first run (no saved key): Settings opens by itself" "$([ -n "$(settings_wid)" ] && echo open)" "open"
check "R4b ...defaults saved (left, fixed, 6 notches, 250 ms)" "$(reg_val TriggerRight)/$(reg_val FixedStep)/$(reg_val StepNotches)/$(reg_val DelayMs)" "0/1/6/250"
stop_wl; NO_CFG=1 start_wl; sleep 1
check "R4c second start: Settings does not open again" "$(settings_wid)" ""
stop_wl
del_key; "$W" reg add 'HKCU\Software\WheelLock' /f >/dev/null 2>&1; NO_CFG=1 start_wl; sleep 1
info "R5 key exists but has no values: settings auto-open=$([ -n "$(settings_wid)" ] && echo yes || echo no), values saved=$(reg_val StepNotches)"
stop_wl
set_cfg 1 0 6 0      # leave the prefix in the classic config

stop_wl; pkill -f agent_probe.exe
echo
echo "RESULT: $PASS passed, $FAIL failed, $INFO info   (logs: $LOGDIR)"
[ $FAIL -eq 0 ]
