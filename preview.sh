#!/usr/bin/env bash
# Developer preview: run the SGBU graphical pieces in a window, without touching the system.
#   ./preview.sh greeter   - the PS3-style login screen with fake users (password: sgbu)
#   ./preview.sh xmb       - the XMB shell
set -e
cd "$(dirname "$0")"
case "${1:-xmb}" in
    greeter)
        [ -x login/sgbu-greeter ] || cc -O2 -Ilogin $(pkg-config --cflags gtk+-3.0) login/sgbu-greeter.c -o login/sgbu-greeter $(pkg-config --libs gtk+-3.0) -lm
        exec login/sgbu-greeter --preview ;;
    xmb)
        [ -x xmb-shell ] || make
        SGBU_XMB_WINDOWED=1 exec ./xmb-shell ;;
    *) echo "usage: $0 greeter|xmb"; exit 2 ;;
esac
