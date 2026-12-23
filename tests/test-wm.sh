#!/usr/bin/env bash
# Regression test for sxmbu-wm under Xvfb. Usage: tests/test-wm.sh [path-to-sxmbu-wm]
# Needs: Xvfb, xwininfo, xprop, xdotool, a C compiler, libX11 headers.
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
WM="${1:-$HERE/../wm/sxmbu-wm}"
T=$(mktemp -d); trap 'kill $(jobs -p) 2>/dev/null; rm -rf "$T"' EXIT
cc -O2 "$HERE/wm-client.c" -o "$T/client" $(pkg-config --cflags --libs x11) || exit 2
pass=0; failn=0
ok()   { pass=$((pass+1)); printf '  \033[32mPASS\033[0m %s\n' "$1"; }
bad()  { failn=$((failn+1)); printf '  \033[31mFAIL\033[0m %s  (%s)\n' "$1" "$2"; }
check(){ [ "$2" = "$3" ] && ok "$1" || bad "$1" "got [$2] want [$3]"; }
geom() { xwininfo -id "$1" 2>/dev/null | awk '/Absolute upper-left X/{x=$4} /Absolute upper-left Y/{y=$4} /Width:/{w=$2} /Height:/{h=$2} END{print x","y" "w"x"h}'; }
active(){ xprop -root _NET_ACTIVE_WINDOW | awk '{print $NF}'; }
start() { "$T/client" "$@" > "$T/out.$$.$RANDOM" & echo $!; }
idof()  { for _ in $(seq 1 50); do v=$(grep -h '^ID=' "$1" 2>/dev/null | head -1 | cut -d= -f2); [ -n "$v" ] && { echo "$v"; return; }; sleep 0.1; done; }
newclient() { local f="$T/c$((++n))"; "$T/client" "$@" > "$f" & echo "$f $!"; }

export DISPLAY=:77
Xvfb :77 -screen 0 1280x720x24 -nolisten tcp >/dev/null 2>&1 &
for _ in $(seq 1 50); do xdpyinfo >/dev/null 2>&1 && break; sleep 0.1; done
export SXMBU_WM_READY="$T/ready"
"$WM" & WMPID=$!
for _ in $(seq 1 50); do [ -f "$T/ready" ] && break; sleep 0.1; done
n=0

echo "== startup"
[ -f "$T/ready" ] && ok "ready file created" || bad "ready file" "missing"
check "EWMH check window names the WM" "$(xprop -root _NET_SUPPORTING_WM_CHECK >/dev/null && xprop -id "$(xprop -root _NET_SUPPORTING_WM_CHECK | awk '{print $NF}')" _NET_WM_NAME | sed 's/.*= //')" '"sxmbu-wm"'
xprop -root _NET_SUPPORTED | grep -q _NET_WM_STATE_FULLSCREEN && ok "advertises fullscreen support" || bad "_NET_SUPPORTED" "no fullscreen"
"$WM" >/dev/null 2>"$T/second"; check "second instance refuses to start" "$?" "1"

echo "== window policy"
read -r f1 p1 < <(newclient normal 400 300); A=$(idof "$f1")
check "normal window fills the screen" "$(geom "$A")" "0,0 1280x720"
check "normal window is focused" "$(active)" "$A"
read -r f2 p2 < <(newclient fixed 300 200); B=$(idof "$f2")
check "fixed-size window is centred, not stretched" "$(geom "$B")" "490,260 300x200"
read -r f3 p3 < <(newclient dialog 320 160 "$A"); C=$(idof "$f3")
check "dialog is centred over its parent" "$(geom "$C")" "480,280 320x160"
read -r f4 p4 < <(newclient popup 100 80); D=$(idof "$f4")
check "override-redirect popup is untouched" "$(geom "$D")" "50,60 100x80"
check "popup did not steal focus" "$([ "$(active)" != "$D" ] && echo yes)" "yes"
read -r f5 p5 < <(newclient fullscreen 300 200); E=$(idof "$f5")
check "fullscreen request beats fixed size" "$(geom "$E")" "0,0 1280x720"
xprop -id "$E" _NET_WM_STATE | grep -q FULLSCREEN && ok "fullscreen state is reported" || bad "_NET_WM_STATE" "missing"

echo "== focus and keys"
kill "$p5" 2>/dev/null; sleep 0.4
check "after closing, focus falls back to a remaining window" "$([ "$(active)" != "$E" ] && echo yes)" "yes"
FIRST=$(active)
xdotool key alt+Tab; sleep 0.4
SECOND=$(active); check "Alt+Tab switches window" "$([ "$SECOND" != "$FIRST" ] && echo yes)" "yes"
xdotool key alt+Tab; sleep 0.4
check "Alt+Tab again returns" "$(active)" "$FIRST"
read -r f6 p6 < <(newclient normal 200 200); F=$(idof "$f6"); sleep 0.3
check "new window gets focus" "$(active)" "$F"
xdotool key alt+F4; sleep 0.6
grep -q DELETE "$f6" && ok "Alt+F4 asks the focused app to close (WM_DELETE_WINDOW)" || bad "Alt+F4" "no DELETE received"
st=$(ps -o stat= -p "$p6" 2>/dev/null | tr -d ' ')
{ [ -z "$st" ] || [ "${st#Z}" != "$st" ]; } && ok "closed client exited" || bad "closed client exited" "still running ($st)"

echo "== screen size change"
if command -v Xephyr >/dev/null 2>&1; then
    Xvfb :78 -screen 0 1920x1080x24 -nolisten tcp >/dev/null 2>&1 &
    sleep 0.8
    DISPLAY=:78 Xephyr :79 -screen 1280x720 -resizeable -no-host-grab >/dev/null 2>&1 &
    for _ in $(seq 1 50); do DISPLAY=:79 xdpyinfo >/dev/null 2>&1 && break; sleep 0.1; done
    DISPLAY=:79 "$WM" >/dev/null 2>&1 & WM2=$!
    sleep 0.6
    DISPLAY=:79 "$T/client" normal 400 300 > "$T/rs" &
    R=$(idof "$T/rs")
    check "window fills the nested screen" "$(DISPLAY=:79 xwininfo -id "$R" | awk '/Width:/{w=$2}/Height:/{h=$2}END{print w"x"h}')" "1280x720"
    DISPLAY=:78 xdotool windowsize "$(DISPLAY=:78 xdotool search --name Xephyr | head -1)" 1000 600
    sleep 1.2
    check "window follows a resolution change" "$(DISPLAY=:79 xwininfo -id "$R" | awk '/Width:/{w=$2}/Height:/{h=$2}END{print w"x"h}')" "1000x600"
    kill "$WM2" 2>/dev/null
else
    echo "  SKIP resolution change (install Xephyr to test it)"
fi

echo "== shutdown"
kill -TERM "$WMPID"; sleep 0.6
kill -0 "$WMPID" 2>/dev/null && bad "WM exits on SIGTERM" "still running" || ok "WM exits on SIGTERM"
[ ! -f "$T/ready" ] && ok "ready file removed" || bad "ready file" "left behind"
echo; echo "passed: $pass  failed: $failn"; [ "$failn" -eq 0 ]
