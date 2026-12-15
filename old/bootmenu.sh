#!/usr/bin/env bash

set -u

XMB_SHELL="/usr/local/bin/sgbu-xmb-shell"
GAMEPAD_PYTHON="/usr/local/bin/gamepad_to_keys.py"

show_splash() {
    local enabled=no
    if [ -r /etc/sgbu/splash.conf ]; then
        IFS= read -r enabled < /etc/sgbu/splash.conf || true
    fi
    [ "$enabled" = yes ] || return 0

    clear
    if [ -r /etc/sgbu/splash.txt ]; then
        cat /etc/sgbu/splash.txt
    elif command -v figlet >/dev/null 2>&1; then
        figlet -f slant "SGBU" 2>/dev/null || echo "SGBU"
    else
        printf '================================\n'
        printf '   SIMPLE GAME BOOT UTILITY\n'
        printf '================================\n'
    fi
    printf '\033[0;36mSGBU | SYSTEM OS\033[0m\n'
    sleep 1
}

launch_session() {
    if [ -n "${DISPLAY:-}" ]; then
        GDK_BACKEND=x11 "$XMB_SHELL"
        return $?
    fi

    if ! command -v xinit >/dev/null 2>&1 ||
        ! command -v startxfce4 >/dev/null 2>&1; then
        echo "SGBU: xinit and XFCE 4 are required for graphical boot."
        echo "Press Enter to open a shell."
        read -r _
        exec bash
    fi

    local session_file marker rc
    marker="${XDG_RUNTIME_DIR:-$HOME}/sgbu-enter-xfce"
    session_file=$(mktemp "$HOME/.sgbu-xmb-xinitrc.XXXXXX") || return 1
    cat > "$session_file" <<XMBRC
#!/usr/bin/env bash
xset s off
xset -dpms
startxfce4 &
session_pid=\$!
sleep 1
GDK_BACKEND=x11 "$XMB_SHELL"
rc=\$?
if [ -f "$marker" ]; then
    rm -f "$marker"
    exec xfce4-session --replace
fi
kill "\$session_pid" 2>/dev/null || true
wait "\$session_pid" 2>/dev/null || true
exit "\$rc"
XMBRC
    chmod 700 "$session_file"
    xinit "$session_file" -- :0 vt"${XDG_VTNR:-1}"
    rc=$?
    rm -f "$session_file"
    return "$rc"
}

show_splash

if [ "${TERM:-}" = "linux" ] && command -v setfont >/dev/null 2>&1; then
    setfont ter-v20b 2>/dev/null || setfont ter-v16b 2>/dev/null || true
fi

if [ ! -x "$XMB_SHELL" ]; then
    echo "SGBU: $XMB_SHELL is missing."
    echo "Press Enter to open a shell."
    read -r _
    exec bash
fi

while true; do
    launch_session
    rc=$?

    echo "SGBU XMB session exited (code $rc)."
    echo "Press Enter to restart XMB, or type 'shell' to open a shell:"
    read -r response
    if [ "${response,,}" = "shell" ]; then
        bash
    fi
done
