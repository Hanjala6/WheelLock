# shared helpers for the agent test scripts (source me)
set -u
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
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
# WheelLock reads HKCU\Software\WheelLock at start. CFG = "trigger_right fixed notches delay_ms";
# default = classic v1.0 behaviour (double RIGHT-click, no fixed step, no delay).
CFG=${CFG:-"1 0 6 0"}
set_cfg() {   # <trigger_right> <fixed> <notches> <delay_ms>   (raw DWORDs, written as given)
    printf 'Windows Registry Editor Version 5.00\r\n\r\n[HKEY_CURRENT_USER\\Software\\WheelLock]\r\n"TriggerRight"=dword:%08x\r\n"FixedStep"=dword:%08x\r\n"StepNotches"=dword:%08x\r\n"DelayMs"=dword:%08x\r\n' \
        "$1" "$2" "$3" "$4" > "$LOGDIR/cfg.reg"
    "$W" reg import "$(winpath "$LOGDIR/cfg.reg")" >/dev/null 2>&1
}
reg_val() { local v; v=$("$W" reg query 'HKCU\Software\WheelLock' /v "$1" 2>/dev/null | tr -d '\r' | awk -v n="$1" '$1==n {print $3}'); [ -n "$v" ] && echo $((v)); }
start_wl() {   # applies $CFG unless NO_CFG=1
    [ "${NO_CFG:-0}" == 1 ] || set_cfg $CFG
    ( WHEELLOCK_LOG="$(winpath "$WLLOG")" "$W" "$EXE" >/dev/null 2>&1 & )
    for _ in $(seq 1 60); do tool info | grep -q 'wl=1' && break; sleep 0.1; done
    sleep 1.0
}
stop_wl() { "$W" "$EXE" --quit >/dev/null 2>&1; for _ in $(seq 1 60); do wl_running || break; sleep 0.1; done; }
RF=0   # alternate between two far-apart spots, so refocus clicks never form a LEFT double-click
refocus() { RF=$((1-RF)); xdotool mousemove $((300+RF*600)) 760 click 1; sleep 0.4; }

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

# tray menu (v1.1): offsets of items from the menu's top edge
OFF_SETTINGS=38; OFF_NORMAL=64; OFF_DOWN=81; OFF_UP=98; OFF_EXIT=123
menu_top()  { tool info | sed -n 's/.*menu_rect=[-0-9]*,\([-0-9]*\),.*/\1/p'; }
menu_left() { tool info | sed -n 's/.*menu_rect=\([-0-9]*\),.*/\1/p'; }
pick() {   # <offset from menu top>
    xdotool mousemove 900 500; tool tray rup >/dev/null; sleep 0.8
    local t l; t=$(menu_top); l=$(menu_left)
    [ -z "$t" ] && { echo "nomenu"; return; }
    xdotool mousemove $((l+60)) $((t+$1)) sleep 0.2 click 1; sleep 0.6; echo ok
}
settings_wid() { xdotool search --onlyvisible --name '^WheelLock settings$' 2>/dev/null | head -1; }
setv()  { tool settings | sed -n "s/^id=$1 .* val=\([-0-9]*\) .*/\1/p"; }        # control value
sett()  { tool settings | sed -n "s/^id=$1 .* text=\(.*\)$/\1/p"; }               # control text
seten() { tool settings | sed -n "s/^id=$1 cls=[^ ]* en=\([01]\).*/\1/p"; }       # enabled?
setxy() { tool settings | sed -n "s/^id=$1 .* cx=\([-0-9]*\) cy=\([-0-9]*\) .*/\1 \2/p"; }
setfocus() { tool settings | sed -n 's/^settings=1 .*focus_id=\([-0-9]*\).*/\1/p'; }

