#!/usr/bin/env bash
# SGBU login manager installer.   Usage: install-login.sh install | uninstall | legacy-cleanup
# Called by SGBU.sh; can also be run on its own. DESTDIR=/path stages files without touching
# users/services (used for packaging and tests).
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DESTDIR="${DESTDIR:-}"
BIN="$DESTDIR/usr/local/bin"
ETC="$DESTDIR/etc"
SHARE="$DESTDIR/usr/share/sgbu"
SYSTEMD_DIR="$DESTDIR/etc/systemd/system"
STATE="$ETC/sgbu"
GREETER_USER="sgbu-greeter"
SUDO=""; [ "$(id -u)" -ne 0 ] && SUDO="sudo"

say()  { printf '\033[1;33m%s\033[0m\n' "$*"; }
ok()   { printf '\033[0;32m✓\033[0m %s\n' "$*"; }
fail() { printf '\033[0;31m%s\033[0m\n' "$*" >&2; exit 1; }
live() { [ -z "$DESTDIR" ]; }

detect_init() {
    if command -v systemctl >/dev/null 2>&1 && [ -d /run/systemd/system ]; then echo systemd
    elif command -v rc-update >/dev/null 2>&1; then echo openrc
    else echo none; fi
}

# ---- migrate away from the old TTY1 autologin boot menu ---------------------
legacy_cleanup() {
    local trigger='[ "$(tty)" = "/dev/tty1" ] && exec /usr/local/bin/bootmenu.sh'
    local profile temporary_file
    for profile in "$HOME/.bash_profile" "$HOME/.profile"; do
        [ -f "$profile" ] || continue
        temporary_file=$(mktemp "${profile}.sgbu.XXXXXX") || continue
        awk -v trigger="$trigger" '$0 != trigger' "$profile" > "$temporary_file"
        if ! cmp -s -- "$profile" "$temporary_file"; then
            chmod --reference="$profile" "$temporary_file"
            mv -f -- "$temporary_file" "$profile"
            ok "Removed the old bootmenu trigger from $profile"
        else
            rm -f -- "$temporary_file"
        fi
    done

    local override="$ETC/systemd/system/getty@tty1.service.d/override.conf"
    if $SUDO test -f "$override"; then
        if $SUDO awk '
            NR == 1 && $0 == "[Service]" { valid = 1; next }
            NR == 2 && $0 == "ExecStart=" { next }
            NR == 3 && $0 ~ /^ExecStart=-\/sbin\/agetty --autologin [^ ]+ --noclear %I \$TERM$/ { next }
            { valid = 0 }
            END { if (NR != 3 || !valid) exit 1 }
        ' "$override"; then
            $SUDO rm -f -- "$override"
            $SUDO rmdir "$ETC/systemd/system/getty@tty1.service.d" 2>/dev/null || true
            live && { $SUDO systemctl daemon-reload 2>/dev/null || true; }
            ok "Removed the old TTY1 autologin override"
        else
            echo "Kept $override: it does not exactly match the SGBU-generated file."
        fi
    fi

    local inittab="$ETC/inittab" original="$STATE/inittab.original" tmp="$ETC/inittab.sgbu.tmp"
    local re='^c1:.*agetty --autologin [^ ]+ --noclear tty1 38400 linux$'
    if $SUDO test -f "$STATE/inittab.managed" && $SUDO test -s "$original" && $SUDO grep -Eq "$re" "$inittab" 2>/dev/null; then
        if $SUDO cp -p "$inittab" "$tmp" && $SUDO awk -v orig="$original" '
            BEGIN { if ((getline original < orig) <= 0) exit 2 }
            /^c1:.*agetty --autologin [^ ]+ --noclear tty1 38400 linux$/ { print original; restored++; next }
            { print }
            END { if (restored != 1) exit 1 }
        ' "$inittab" | $SUDO tee "$tmp" >/dev/null; then
            $SUDO mv -f -- "$tmp" "$inittab"
            $SUDO rm -f "$original" "$STATE/inittab.managed"
            ok "Restored the original /etc/inittab getty line"
        else
            $SUDO rm -f "$tmp"
            echo "Could not safely restore $inittab; the original line is kept in $original."
        fi
    elif $SUDO test -f "$inittab" && $SUDO grep -Eq "$re" "$inittab"; then
        echo "Review $inittab manually: an SGBU autologin entry exists but no original line was saved."
    fi
}

# ---- PAM -----------------------------------------------------------------
write_pam() {
    local dir="$ETC/pam.d" name="$1" body="$2" f
    f="$dir/$name"
    $SUDO mkdir -p "$dir"
    if $SUDO test -f "$f" && ! $SUDO grep -q '^# SGBU login manager' "$f"; then
        $SUDO cp -n "$f" "$f.sgbu-backup"
        echo "Existing $f saved as $f.sgbu-backup"
    fi
    printf '%s\n' "$body" | $SUDO tee "$f" >/dev/null
}

pam_stack() {   # $1 = service kind (login|autologin)
    local inc
    if [ -f "$ETC/pam.d/system-local-login" ]; then      # Arch, Gentoo
        inc="auth      include   system-local-login
account   include   system-local-login
password  include   system-local-login
session   include   system-local-login"
    elif [ -f "$ETC/pam.d/common-auth" ]; then            # Debian / Ubuntu
        inc="@include common-auth
@include common-account
@include common-password
@include common-session"
    else
        inc="auth      include   login
account   include   login
password  include   login
session   include   login"
        echo "Warning: unknown PAM layout; falling back to the 'login' stack - verify /etc/pam.d/sgbu" >&2
    fi
    if [ "$1" = autologin ]; then
        # no password check, but keep account + session handling (pam_systemd/elogind etc.)
        printf '# SGBU login manager (autologin)\nauth      required  pam_permit.so\n%s\n' "$(printf '%s\n' "$inc" | grep -v -e '^auth' -e '^@include common-auth' -e '^password' -e '^@include common-password')"
    else
        printf '# SGBU login manager\n%s\n' "$inc"
    fi
}

do_install() {
    say "Building the SGBU login manager..."
    command -v cc >/dev/null 2>&1 || fail "A C compiler is required (gcc)."
    pkg-config --exists glib-2.0 gtk+-3.0 || fail "GTK3 development files are required."
    [ -e /usr/include/security/pam_appl.h ] || fail "PAM development headers are required (libpam0g-dev / pam / sys-libs/pam)."
    local b; b=$(mktemp -d "${TMPDIR:-/tmp}/sgbu-login.XXXXXX") || fail "mktemp failed"
    cc -O2 -Wall -Wextra $(pkg-config --cflags glib-2.0) "$HERE/sgbu-dm.c" -o "$b/sgbu-dm" \
        $(pkg-config --libs glib-2.0) -lpam || fail "sgbu-dm failed to build."
    cc -O2 -Wall -Wextra -I"$HERE" $(pkg-config --cflags gtk+-3.0) "$HERE/sgbu-greeter.c" -o "$b/sgbu-greeter" \
        $(pkg-config --libs gtk+-3.0) -lm || fail "sgbu-greeter failed to build."

    $SUDO install -d "$BIN" "$STATE" "$SHARE"
    $SUDO install -m 755 "$b/sgbu-dm" "$BIN/sgbu-dm"
    $SUDO install -m 755 "$b/sgbu-greeter" "$BIN/sgbu-greeter"
    $SUDO install -m 755 "$HERE/sgbu-session" "$BIN/sgbu-session"
    $SUDO install -m 755 "$HERE/sgbu-switch-session" "$BIN/sgbu-switch-session"
    $SUDO install -d "$DESTDIR/usr/share/applications"
    $SUDO install -m 644 "$HERE/sgbu-xmb.desktop" "$DESTDIR/usr/share/applications/sgbu-xmb.desktop"
    rm -rf "$b"
    [ -f "$STATE/login.conf" ] || $SUDO install -m 644 "$HERE/login.conf" "$STATE/login.conf"
    [ -f "$HERE/../sgbu_logo.png" ] && $SUDO install -m 644 "$HERE/../sgbu_logo.png" "$SHARE/logo.png"
    ok "Installed sgbu-dm, sgbu-greeter, sgbu-session, sgbu-switch-session"

    write_pam sgbu "$(pam_stack login)"
    write_pam sgbu-autologin "$(pam_stack autologin)"
    ok "PAM services /etc/pam.d/sgbu and /etc/pam.d/sgbu-autologin written"

    if live; then
        if ! id "$GREETER_USER" >/dev/null 2>&1; then
            $SUDO useradd --system --no-create-home --home-dir /nonexistent \
                --shell /usr/sbin/nologin "$GREETER_USER" 2>/dev/null ||
                $SUDO useradd -r -M -s /sbin/nologin "$GREETER_USER" || fail "Could not create the $GREETER_USER account."
            ok "Created unprivileged account $GREETER_USER for the greeter"
        fi
        enable_service
    else
        $SUDO install -m 644 "$HERE/sgbu-login.service" "$SYSTEMD_DIR/sgbu-login.service" 2>/dev/null ||
            { $SUDO install -d "$SYSTEMD_DIR" && $SUDO install -m 644 "$HERE/sgbu-login.service" "$SYSTEMD_DIR/"; }
        $SUDO install -d "$ETC/init.d"; $SUDO install -m 755 "$HERE/sgbu-login.openrc" "$ETC/init.d/sgbu-login"
    fi
    legacy_cleanup
}

enable_service() {
    case "$(detect_init)" in
    systemd)
        local dm prev=""
        for dm in gdm sddm lightdm lxdm; do
            if systemctl is-enabled "$dm" >/dev/null 2>&1; then prev="$dm"; break; fi
        done
        [ -n "$prev" ] && [ ! -e "$STATE/previous-dm" ] && echo "$prev" | $SUDO tee "$STATE/previous-dm" >/dev/null
        local tgt; tgt=$(systemctl get-default 2>/dev/null)
        if [ "$tgt" != "graphical.target" ]; then
            [ ! -e "$STATE/previous-target" ] && echo "$tgt" | $SUDO tee "$STATE/previous-target" >/dev/null
            $SUDO systemctl set-default graphical.target
        fi
        $SUDO install -m 644 "$HERE/sgbu-login.service" "$SYSTEMD_DIR/sgbu-login.service"
        $SUDO systemctl daemon-reload
        $SUDO systemctl enable -f sgbu-login.service    # takes over display-manager.service
        ok "sgbu-login.service enabled (replaces ${prev:-the previous display manager}); it starts on next boot"
        ;;
    openrc)
        $SUDO install -m 755 "$HERE/sgbu-login.openrc" "$ETC/init.d/sgbu-login"
        if rc-update show default 2>/dev/null | grep -qw xdm; then
            echo xdm | $SUDO tee "$STATE/previous-dm" >/dev/null
            $SUDO rc-update del xdm default
        fi
        $SUDO rc-update add sgbu-login default
        ok "sgbu-login added to the OpenRC default runlevel"
        ;;
    *)  echo "No systemd or OpenRC detected: start /usr/local/bin/sgbu-dm from your init system." ;;
    esac
}

do_uninstall() {
    say "Removing the SGBU login manager..."
    if live; then
        case "$(detect_init)" in
        systemd)
            $SUDO systemctl disable sgbu-login.service 2>/dev/null
            $SUDO rm -f "$SYSTEMD_DIR/sgbu-login.service"
            if [ -f "$STATE/previous-dm" ]; then
                $SUDO systemctl enable -f "$(cat "$STATE/previous-dm")" 2>/dev/null && ok "Re-enabled $(cat "$STATE/previous-dm")"
            fi
            [ -f "$STATE/previous-target" ] && $SUDO systemctl set-default "$(cat "$STATE/previous-target")"
            $SUDO systemctl daemon-reload ;;
        openrc)
            $SUDO rc-update del sgbu-login default 2>/dev/null
            [ -f "$STATE/previous-dm" ] && $SUDO rc-update add "$(cat "$STATE/previous-dm")" default ;;
        esac
        id "$GREETER_USER" >/dev/null 2>&1 && $SUDO userdel "$GREETER_USER" 2>/dev/null
    fi
    $SUDO rm -f "$BIN/sgbu-dm" "$BIN/sgbu-greeter" "$BIN/sgbu-session" "$BIN/sgbu-switch-session" "$DESTDIR/usr/share/applications/sgbu-xmb.desktop" "$ETC/init.d/sgbu-login" \
        "$ETC/pam.d/sgbu" "$ETC/pam.d/sgbu-autologin" "$SYSTEMD_DIR/sgbu-login.service" "$SHARE/logo.png" "$STATE/previous-dm" "$STATE/previous-target"
    for f in sgbu sgbu-autologin; do
        [ -f "$ETC/pam.d/$f.sgbu-backup" ] && $SUDO mv -f "$ETC/pam.d/$f.sgbu-backup" "$ETC/pam.d/$f"
    done
    $SUDO rmdir "$SHARE" 2>/dev/null
    ok "Login manager removed (your $STATE/login.conf is kept)"
    legacy_cleanup
}

case "${1:-}" in
    install) do_install ;;
    uninstall) do_uninstall ;;
    legacy-cleanup) legacy_cleanup ;;
    *) echo "usage: $0 install|uninstall|legacy-cleanup"; exit 2 ;;
esac
