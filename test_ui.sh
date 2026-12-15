#!/usr/bin/env bash
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

if [ -n "${DISPLAY:-}" ]; then
    XMB_SHELL="${SGBU_XMB_SHELL:-/usr/local/bin/sgbu-xmb-shell}"
    if [ -x "$XMB_SHELL" ]; then
        exec env GDK_BACKEND=x11 "$XMB_SHELL" "$@"
    fi
    printf 'Native XMB shell is not installed. Run SGBU.sh to build it.\n' >&2
fi

exec bash "$SCRIPT_DIR/xmb-ui.sh" --preview
