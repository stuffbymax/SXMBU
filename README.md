# SXMBU — Simple XMB Utility

**Turn a Linux PC into a console.** SXMBU boots straight into a PlayStation 3-style experience: an animated login screen where you pick your user, then the **XrossMediaBar (XMB)** with Steam Big Picture, RetroArch, your media and your settings — all controllable with a gamepad.

<p align="center">
  <img src="docs/screenshots/xmb-game.png" alt="The SXMBU XMB, Game category" width="860">
</p>

![License: MIT](https://img.shields.io/badge/license-MIT-blue)
![Platform: Linux / X11](https://img.shields.io/badge/platform-Linux%20%2F%20X11-lightgrey)
![Toolkit: GTK3 + Cairo](https://img.shields.io/badge/built%20with-GTK3%20%2B%20Cairo-green)
![Status: experimental](https://img.shields.io/badge/status-experimental-orange)

> ⚠️ **Experimental.** The installer replaces your display manager and edits PAM, udev and service files. Read [Status](#status-and-limitations) first and try it in a VM or on a spare machine before your daily driver. You can always get back with `./SGBU.sh --uninstall` or from a text console (`Ctrl+Alt+F2`).

**On the name:** the project is **SXMBU**. Its internals still use the historical `sgbu` prefix (`sgbu-dm`, `/etc/sgbu`, `SGBU_XMB_*` settings, the `SGBU.sh` installer) so that existing installs and configs keep working. See [Naming](#naming-and-history).

---

## Contents

- [What you get](#what-you-get)
- [Screenshots](#screenshots)
- [Quick start](#quick-start)
- [How it fits together](#how-it-fits-together)
- [Using SXMBU](#using-sxmbu) — [controls](#controls) · [categories](#xmb-categories) · [Steam](#steam-console-mode) · [own desktop](#the-sxmbu-session-its-own-desktop) · [other desktops](#other-desktops-and-window-managers) · [friends](#friends-optional) · [colours](#monthly-colours)
- [Configuration](#configuration)
- [Requirements](#requirements)
- [Security model](#security-model)
- [Troubleshooting](#troubleshooting)
- [Development](#development)
- [Status and limitations](#status-and-limitations)
- [Naming and history](#naming-and-history) · [License](#license)

---

## What you get

| | |
|---|---|
| 🎮 **PS3-style XMB** | Eight categories (Users, Settings, Photo, Music, Video, Game, Network, Friends), smooth horizontal and vertical scrolling, submenus, an animated silk-ribbon background with dust, and the date/time panel. Layout proportions were measured from real XMB screenshots. |
| 🔐 **Graphical login manager** | A "select a user" screen on the same animated background. Real PAM authentication, an on-screen keyboard for controllers, optional autologin. Replaces gdm/sddm/lightdm. |
| 🎨 **Colour that changes every month** | Like the PS3: January silver, March teal, August purple, September green… or pick a fixed colour. |
| 🕹️ **Gamepad first** | PS3, PS4, PS5, Xbox and generic pads drive both the login screen and the XMB. Keyboard works at the same time. |
| 🚀 **Steam in Big Picture** | Launches Steam as a console library by default, never starts a second copy, and returns to the XMB when Steam exits. |
| 🪟 **Its own desktop** | SXMBU brings its own tiny window manager (`sxmbu-wm`). No XFCE, GNOME or KDE is needed, and none is installed. |
| 🖥️ **Other desktops, both ways** | Optionally install XFCE, Openbox, i3… and pick them at login **or** from inside the XMB (no second password). Get back with one command. |
| ⚙️ **Real settings** | Resolution and refresh rate, volume, Bluetooth, power saving, date and time… Items that need a program you don't have are greyed out, never faked. |
| 👥 **Optional friends** | Steam and Discord friend lists in the Friends category, **off by default**. |
| 🪶 **Light** | C + GTK3 + Cairo. No Electron, no browser, nothing polling in the background. |

## Screenshots

| | |
|:--:|:--:|
| ![Login: select a user](docs/screenshots/login-users.png)<br>**Login** — select a user | ![Login: password and on-screen keyboard](docs/screenshots/login-keyboard.png)<br>**Password** with the controller keyboard |
| ![Settings](docs/screenshots/xmb-settings.png)<br>**Settings** (March colours) | ![Desktop Sessions](docs/screenshots/xmb-desktop-sessions.png)<br>**Users → Desktop Sessions** |
| ![Session picker](docs/screenshots/login-sessions.png)<br>**Login → Desktop / Session** | ![The twelve monthly colours](docs/screenshots/monthly-colours.png)<br>**The twelve monthly colours** |

<sub>Screenshots are rendered by the project's own headless test mode ([Development](#development)). The desktop entries shown are sample `.desktop` files.</sub>

---

## Quick start

### 1. Try it without installing anything

You only need the build dependencies (GTK3, X11 and PAM headers, a C compiler):

```bash
git clone https://github.com/stuffbymax/Simple-Game-Boot-Utility.git sxmbu
cd sxmbu
make
./preview.sh greeter    # the login screen with fake users (password: sgbu)
./preview.sh xmb        # the XMB in a window
```

Nothing is installed or changed. Press `q` in the XMB (or Esc → Log Out) to quit.

### 2. Install

```bash
cd sxmbu                # run from inside the cloned repo
chmod +x SGBU.sh
./SGBU.sh
reboot
```

The installer is interactive and asks for `sudo`. It:

1. detects your distribution (**Arch**, **Debian/Ubuntu**, **Gentoo**) and installs the right packages;
2. lets you choose a Vulkan driver (AMD RADV/amdvlk, NVIDIA proprietary/open, Intel);
3. builds and installs the XMB shell and the login manager, creates the unprivileged `sgbu-greeter` account and the PAM services;
4. installs the gamepad mapper, udev rules, RetroArch config and cores, Bluetooth, and an optional boot splash;
5. enables `sgbu-login.service` (systemd) or `sgbu-login` (OpenRC) **in place of your current display manager**, which is remembered so it can be restored.

It enables the service but does not start it, so nothing changes until you reboot.

| Option | Effect |
|---|---|
| `--skip-cores` | Don't download RetroArch cores (saves time and disk) |
| `--with-cores` | Download all cores without asking |
| `--uninstall` | Remove SXMBU's files and restore the previous display manager |
| `-h`, `--help` | Show usage |

### 3. First boot

The login screen appears. **Left/Right** picks a user, **Enter/Cross** logs in, **Triangle/Space** opens Options (desktop/session, restart, turn off, suspend). Type the password, or press **F1/R1** for the on-screen keyboard. The XMB starts.

### Uninstall

```bash
./SGBU.sh --uninstall
```

It asks for confirmation, then removes the executables, service, PAM files and the `sgbu-greeter` account, and re-enables the display manager and default target you had before. Installed packages, your user data and `/etc/sgbu/login.conf` are kept.

**Upgrading from the old TTY boot menu?** Run the installer again. It removes the old `bootmenu.sh` trigger, the TTY1 autologin override and the `inittab` entry (only when they exactly match what SXMBU generated; anything else is left alone and reported).

---

## How it fits together

```mermaid
flowchart LR
    boot(["Boot"]) --> svc["sgbu-login.service"]
    svc --> dm["sgbu-dm<br/>(root daemon)"]
    dm -->|"starts"| x["X server"]
    dm -->|"runs unprivileged"| gr["sgbu-greeter<br/>(GTK3 login screen)"]
    gr -->|"user + password<br/>over a socket pair"| dm
    dm -->|"PAM auth + session"| ses["sgbu-session<br/>(as the user)"]
    ses --> xmb["XMB shell"]
    ses --> wm["sxmbu-wm<br/>(own window manager)"]
    xmb -->|"Steam, RetroArch,<br/>apps, media"| apps(["your games and apps"])
    xmb -->|"Log Out · Desktop Sessions"| dm
```

- **`sgbu-dm`** starts X with a private cookie, runs the greeter, authenticates through PAM and starts your session. When the session ends it restarts X and shows the login screen again.
- **`sgbu-greeter`** is only a UI. It never touches PAM or other users' files; avatars are read by the daemon and sent to it.
- **`sgbu-session`** starts a D-Bus session if needed, **`sxmbu-wm`** (SXMBU's own window manager), the gamepad mapper and the XMB shell. Leaving the XMB ends the session. No other desktop environment is involved.
- **The gamepad mapper** turns controller input into key presses, so every part of SXMBU only needs ordinary keyboard events. It is paused automatically while Steam or a game reads the controller itself.

---

## Using SXMBU

### Controls

| Pad button | Key | Login screen | XMB |
|---|---|---|---|
| D-pad | Arrows | Choose user / navigate | Move (Left also goes back in a submenu) |
| Cross · A | Enter | Log in / press key | Select |
| Circle · B | Esc | Back | Back (at the top level: Quick Menu) |
| Triangle · Y | Space | Desktop / session, power | Options for the item (Select, Information, Refresh) |
| Square · X | Backspace | Delete a character | Refresh the current list |
| Start | F5 | Power menu / OK | Quick Menu (Resume, Restart, Turn Off, Log Out) |
| Select | F4 | – | Information panel |
| L1 / R1 | Tab / F1 | – / on-screen keyboard | Previous / next category |

Holding a direction repeats. Set **Settings → System Settings → Button Hints** to `xbox` for A/B/Y labels. The button-to-key mapping is the plain Python file [`gamepad_to_keys.py`](gamepad_to_keys.py) in the repo root; edit it and re-run `./SGBU.sh` (or copy it to `/usr/local/bin`) to change it. The keys are what matter.

### XMB categories

| Category | What's in it |
|---|---|
| **Users** | Current user, user management, **Desktop Sessions**, switch user, log out, restart, turn off |
| **Settings** | System, Theme, Display, Sound, Security, Network, Date and Time, Accessory, Printer, Power Save, Remote Play, Integration. Includes System/Hardware/CPU/GPU/Memory/Storage info, resolution and refresh rate (`xrandr`), volume and audio devices, Bluetooth, controller info, startup, animation and game-launcher settings |
| **Photo** | Image directory browser, viewer, slideshow (`feh` or `mpv`) |
| **Music** | Library, player, playback controls (`playerctl`), volume, play-all |
| **Video** | Library, player, video directory |
| **Game** | **Steam**, RetroArch, Installed Games (Steam library + desktop games), Emulators, Game Library, Recently Launched, all installed Applications, Game Settings |
| **Network** | Connection info and status, browser, diagnostics (gateway, internet, DNS), network settings |
| **Friends** | Steam / Discord friends, if you enable them |

Media players, viewers and system tools are picked from what's installed. Anything missing is greyed out and says so.

### Steam console mode

*Game → Game Settings*:

- **Launch Steam**, **Launch Steam Big Picture**, **Launch Steam Desktop Mode**.
- **Default Steam Launch Mode** (default: *Big Picture*), **Steam Startup Behaviour** (default: *manual*), **Return to SGBU After Steam Exits** (default: *on*; off logs out when Steam exits).

Big Picture runs `steam -gamepadui`. If Steam is already running, SXMBU asks that instance to open Big Picture instead of starting a second one. The XMB hides while a Steam it started is running and comes back when Steam exits. No Steam files are modified.

### The SXMBU session (its own desktop)

SXMBU is a complete, minimal session by itself: **`sxmbu-wm`** (window manager) + the **XMB** (launcher and settings) + the gamepad mapper. You do not need XFCE, GNOME or KDE, and the XMB reads your applications straight from the standard `.desktop` files, so it needs no desktop library either.

The XMB shell and the login screen are GTK3. The window manager is plain Xlib, because a window manager has to talk to X directly. It is about 600 lines of C and links only against libX11 and GLib.

`sxmbu-wm` behaves like a console, not like a desktop:

| Window | What happens |
|---|---|
| Normal application | Fills the screen, no title bar, one app at a time |
| Fullscreen request (Steam, RetroArch, games) | Honoured |
| Dialog or transient window | Floats, centred over its parent, always above it |
| Fixed-size window | Centred at its own size, not stretched |
| Menus and tooltips | Left alone |
| Notifications | Top-right, never steal focus |
| Screen size change (*Settings → Display*) | Every window refits immediately |

| Key | Action |
|---|---|
| `Alt+Tab` / `Alt+Shift+Tab` | Next / previous window (the XMB is a window too, so this is how you get back to it from an app) |
| `Alt+F4` | Ask the focused window to close (forced if it doesn't respond) |
| Click | Focus and raise |

It implements the parts of ICCCM and EWMH that GTK, Qt, SDL, Steam and RetroArch rely on (`_NET_WM_STATE_FULLSCREEN`, `_NET_ACTIVE_WINDOW`, `_NET_CLIENT_LIST`, `WM_DELETE_WINDOW`, `WM_TAKE_FOCUS`, window types, frame extents…).

**Deliberately not included:** panels and taskbars, a system tray, desktop icons, window decorations, moving and resizing, multiple workspaces, a notification daemon, a screen locker and a polkit authentication agent. If an application you use needs one of these (for example a graphical `pkexec` prompt needs a polkit agent), install that single tool, or switch to a full desktop for that session as described below.

### Other desktops and window managers

Switch between the XMB and any other X11 desktop you have installed from **both** sides:

- **At login:** Triangle/Space → **Desktop / Session**. Every `*.desktop` file in `/usr/share/xsessions` is listed (XFCE, Openbox, i3, KDE on X11… whatever you have installed). The last choice is remembered per user.
- **From the XMB:** **Users → Desktop Sessions**. The XMB session ends and the chosen desktop starts immediately, **without asking for the password again** (same, already authenticated user).
- **Back to the XMB:** run the **Switch to SXMBU** launcher from your applications menu, or `sgbu-switch-session sgbu`. `sgbu-switch-session openbox` switches to any session by name.
- **Window managers without a `.desktop` file:** add them to `/etc/sgbu/login.conf` and they appear in both places:

```ini
[session-openbox]
name=Openbox
exec=openbox-session
```

The hand-off is safe by design: see the [security model](#security-model).

### Friends (optional)

Both integrations are **off by default**; enable them in *Settings → Integration Settings*. Nothing runs and no account is needed while they are off.

- **Steam:** friend names come from Steam's local cache. Online/offline/playing status uses Valve's official Web API and needs **your own API key** and a public friends list; without a key you see names only. Your Steam password is never requested.
- **Discord:** Discord offers no supported way for a launcher to read your friend list, and SXMBU does not use self-bots or unofficial endpoints. The supported option is a server's public **Widget**: enter a Server ID (with the Widget enabled) to list online members and what they're playing. "Open Discord" starts the app.

Results are cached for two minutes. The API key is stored in plain text in `~/.config/sgbu/xmb.conf`.

### Monthly colours

With `COLOR=auto` (default) the background follows the calendar month, on both the login screen and the XMB:

| Jan | Feb | Mar | Apr | May | Jun | Jul | Aug | Sep | Oct | Nov | Dec |
|:--:|:--:|:--:|:--:|:--:|:--:|:--:|:--:|:--:|:--:|:--:|:--:|
| silver | rose | teal | pink | lime | blue | cyan | purple | green | orange | brown | red |

March, August and September were sampled from real PS3 screenshots; the other nine follow the same two-tone recipe and are an approximation. Tune them in `xmb_palettes()` in `login/xmb-draw.h`. Choose a fixed colour (including `black`) in *Settings → Theme Settings → Background Settings*, or preview any month: `SGBU_XMB_MONTH=8 ./preview.sh xmb`.

---

## Configuration

### XMB: `~/.config/sgbu/xmb.conf`

Written by the XMB when you change a setting; plain `KEY=VALUE` lines, all prefixed `SGBU_XMB_`. The first time an existing file is changed it is backed up to `xmb.conf.bak`; unknown keys are preserved.

| Key | Default | Meaning |
|---|---|---|
| `COLOR` | `auto` | `auto` (by month), `black`, `silver`, `rose`, `teal`, `pink`, `lime`, `blue`, `cyan`, `purple`, `green`, `orange`, `brown`, `red` |
| `WAVES` / `PARTICLES` | `on` | Silk ribbon and dust |
| `ANIM` | `on` | Smooth transitions |
| `FPS` | `30` | Redraw limit: 15, 30 or 60 |
| `ICONSET` | `builtin` | `builtin` drawn icons, or `theme` for your GTK icon theme |
| `BGIMG` | `none` | Custom wallpaper; put images in `~/.config/sgbu/backgrounds/` |
| `CLOCK24` | `on` | 24-hour clock |
| `UISOUNDS` | `off` | Navigation sounds (needs `canberra-gtk-play`) |
| `DEFCAT` | `Game` | Category selected at startup |
| `BLANK` | `default` | Screen blank timeout: `default`, `off`, `5`, `10`, `30` (minutes) |
| `CTRL_LAYOUT` | `playstation` | Hint bar labels: `playstation` or `xbox` |
| `STEAM_LAUNCH` | `bigpicture` | `bigpicture` or `desktop` |
| `STEAM_STARTUP` | `manual` | Start Steam with the XMB: `manual`, `bigpicture`, `desktop` |
| `STEAM_RETURN` | `on` | Return to the XMB when Steam exits |
| `INTEG_STEAM` / `INTEG_DISCORD` | `off` | Friends integrations |
| `INTEG_AUTO` | `off` | Fetch friends in the background at startup |
| `INTEG_ACTIVITY` / `INTEG_STATUS` | `on` | Show what friends play / group by online status |
| `STEAM_API_KEY`, `DISCORD_SERVER` | empty | Optional, for friend presence |
| `PHOTO_DIR`, `MUSIC_DIR`, `VIDEO_DIR` | your XDG folders | Media folders |

### Login manager: `/etc/sgbu/login.conf`

Kept across re-installs. Restart the service (or reboot) to apply.

| Section / key | Default | Meaning |
|---|---|---|
| `[login]` `vt` | `1` | Virtual terminal for X |
| `xserver`, `xserver_args` | `/usr/bin/Xorg`, `-nolisten tcp -background none` | X server command |
| `greeter_user` | `sgbu-greeter` | Unprivileged account for the login screen |
| `min_uid` | `1000` | Only accounts with uid ≥ this are listed |
| `hidden_users` | empty | Comma-separated accounts to hide |
| `autologin_user` | empty | Log this user in automatically, **first session after boot only** |
| `[greeter]` `color` | `auto` | Same values as the XMB `COLOR` |
| `waves`, `particles`, `fps` | `true`, `true`, `30` | Effects |
| `background`, `logo` | empty | Optional wallpaper / logo image (must be readable by the greeter user). Without a logo the greeter shows an "SXMBU" wordmark |
| `[session-<key>]` `name`, `exec` | – | Extra sessions for window managers without a `.desktop` file |

Other keys (`display`, `pam_service`, `auth_dir`, `state_dir`, `session`, `mapper`…) exist for packaging and testing; see `login/sgbu-dm.c`.

### Environment variables (testing and development)

`SGBU_XMB_MONTH=1..12` forces a month · `SGBU_XMB_WINDOWED=1` runs the XMB in a window · `SGBU_XSESSIONS_DIR` / `SGBU_LOGIN_CONF` override where sessions are read from · `SGBU_MAPPER` overrides the gamepad mapper path · `SGBU_FRIENDS_HELPER` overrides the friends helper · `SGBU_DM_ONCE=1` makes the daemon run a single login cycle.

---

## Requirements

- **Linux with X11/Xorg.** Arch, Debian/Ubuntu or Gentoo (or a close derivative), `sudo`, systemd or OpenRC. Wayland sessions are not supported.
- **A seat manager** (logind or elogind) is strongly recommended so the logged-in user gets access to the GPU, input and audio devices through `pam_systemd`.
- **Build:** a C compiler, GTK3, libX11, PAM and GLib development files. The installer installs these for you.
- **Runtime:** Xorg, Python 3 with `evdev` (gamepad mapper), D-Bus. **No desktop environment** and no window manager other than SXMBU's own.
- **Optional** (features are greyed out without them): `dbus-run-session` or `dbus-launch` (a session bus if logind doesn't provide one), `steam`, `retroarch`, `xrandr`, `xset`, `wpctl`/`pactl`/`amixer`, `nmcli`, `bluetoothctl`, `feh`, `mpv`/`vlc`, `playerctl`, `canberra-gtk-play`, `lspci`/`lscpu`, `python3` (friends).

---

## Security model

The login manager is the part of this project that runs as root, so its rules are deliberately strict:

- **The greeter is unprivileged.** It runs as `sgbu-greeter` (never root), can't see PAM or other users' files, and talks to the daemon over an inherited socket pair. The password is sent once and wiped after use.
- **PAM does the authenticating.** `/etc/pam.d/sgbu` includes your distribution's standard login stack, so account policies, lockouts and `pam_systemd` all apply. An existing non-SXMBU file is backed up as `*.sgbu-backup`.
- **Only listed users can log in**, and the requested session must be in the daemon's own session list.
- **Avatars** (`~/.face`, `~/.face.icon`, AccountsService) are read by the daemon only if they are regular files owned by that user, PNG/JPEG, under 2 MB — never through symlinks.
- **Switching desktops without a password** only restarts the *same user's* session. The request is a small file in the user's runtime directory; the daemon accepts it only if it is a regular file **owned by that user**, opened without following symlinks, naming a session from its own list. Requests that are root-owned, symlinked or for unknown sessions are ignored (covered by the project's tests).
- **X access** uses a fresh random cookie per start, with separate copies for the greeter and the user.
- **No network listeners.** X runs with `-nolisten tcp`.

If you find a security problem, please open an issue or contact the maintainer privately rather than posting an exploit.

---

## Troubleshooting

**The login screen doesn't appear after reboot.**
Switch to a text console (`Ctrl+Alt+F2`), then:

```bash
systemctl status sgbu-login
journalctl -u sgbu-login -b
```

Common causes: the `Xorg` binary isn't installed or can't start on that GPU (check the journal), or PAM files are missing. To go back to your previous display manager right away: `sudo systemctl disable sgbu-login && sudo systemctl enable gdm` (or `sddm`, `lightdm`), then reboot. Or run `./SGBU.sh --uninstall`.

**The login screen flickers or restarts.**
The daemon backs off for 10 seconds after three very short cycles. Look in the journal for why the session or greeter keeps exiting.

**Black screen or immediate logout after logging in.**
Check `~/.xsession-errors`. `sgbu-session` needs `/usr/local/bin/sgbu-xmb-shell` and `/usr/local/bin/sxmbu-wm` (if the window manager is missing it falls back to openbox/icewm/fluxbox/xfce if one is installed). Run `sxmbu-wm` by hand with `SXMBU_WM_DEBUG=1` to see what it is doing.

**"Incorrect password" even though it's right.**
Check the journal for PAM messages, and `/etc/pam.d/sgbu`. On unusual distributions the installer falls back to the `login` stack and prints a warning.

**The controller does nothing.**
Run `/usr/local/bin/diagnostic.sh`. The mapper needs `python-evdev`, access to `/dev/uinput` and your user in the `input` group (the installer sets this up; log out and back in after the first install). It runs as root on the login screen and as you inside the session.

**Steam doesn't start or starts twice.**
Check that `steam` is in your `PATH`. SXMBU hands over to a running Steam instead of starting a second one; the *Steam* item shows *Not available* if Steam isn't installed.

**An item says "Not available".**
The program it needs isn't installed (for example `xrandr`, `bluetoothctl`, `feh`). Install it and reopen the menu.

**I want a different desktop for one session.**
See [Desktops and window managers](#other-desktops-and-window-managers).

---

## Development

```text
SGBU.sh                   installer / uninstaller (multi-distro)
xmb-shell.c               the XMB shell (GTK3 + Cairo, one drawing area)
wm/sxmbu-wm.c             SXMBU's window manager (Xlib + GLib)
tests/                    window manager regression test (Xvfb + a small X client)
sgbu-friends.py           optional Steam/Discord friends helper
gamepad_to_keys.py        gamepad -> keyboard mapper (installed to /usr/local/bin, root-owned 755)
login/
  sgbu-dm.c               login manager daemon (root: X, PAM, sessions)
  sgbu-greeter.c          login screen (unprivileged)
  xmb-draw.h              shared drawing: palettes, ribbon, text, icons, clock panel
  sgbu-session            session script (D-Bus, sxmbu-wm, mapper, XMB)
  sgbu-switch-session     switch desktops from anywhere
  install-login.sh        build + install/uninstall the login manager (supports DESTDIR)
  login.conf, *.service, *.openrc, sgbu-xmb.desktop
conf/                     bundled RetroArch / AntiMicroX configs
emulators/emu-install.sh  standalone helper to install or compile emulators
preview.sh                run the greeter / XMB in a window
docs/screenshots/         images used in this README
old/                      archived scripts from earlier versions
```

**Build:** `make` builds `xmb-shell`, `wm/sxmbu-wm`, `login/sgbu-dm` and `login/sgbu-greeter`. You need GTK3, libX11, GLib and PAM development files.

**Window manager test:** `tests/test-wm.sh` starts Xvfb (and Xephyr for the resolution-change case), runs `sxmbu-wm` and a small test client, and checks window placement, focus, Alt+Tab, Alt+F4, EWMH properties and screen-size changes (22 checks). It needs `Xvfb`, `xwininfo`, `xprop`, `xdotool` and optionally `Xephyr`.

**Headless UI tests.** Both UIs have a scripted mode, so everything can run in CI under `xvfb-run`:

```bash
SGBU_XMB_WINDOWED=1 xvfb-run -a ./xmb-shell --test "right down enter dump snap:/tmp/a.png"
xvfb-run -a login/sgbu-greeter --preview --test "enter type:sgbu enter wait wait"
```

Steps are space-separated: key names (`left right up down enter esc space backspace f1 f4 f5`), `type:text`, `wait`, `dump` (prints state), `snap:file.png` (writes a screenshot) and, in the XMB, `cfg:KEY=VALUE`.

The daemon can be tested end to end with Xvfb standing in for Xorg, a throwaway user and a test PAM service: set `xserver=Xvfb`, `xserver_vt=false` and `SGBU_DM_ONCE=1` in a test config (the protocol is documented at the top of `login/sgbu-dm.c`).

**Contributing.** Issues and pull requests are welcome. Please keep it lightweight (no new heavy dependencies), keep anything that needs an external program degrading gracefully, and test login-manager changes in a VM. `todo.md` lists planned work.

---

## Status and limitations

SXMBU is **experimental**. Here is exactly what has and hasn't been verified:

| | |
|---|---|
| ✅ Verified in automated headless tests | The window manager (22 checks), a full login → SXMBU session with no other desktop installed, XMB navigation and layout, settings persistence and backup, Steam launch logic (against a stand-in launcher), friends parsing, the greeter flow, PAM authentication, session start as the right user, privilege drop, the desktop hand-off chain and its abuse cases, installer/uninstaller file layout |
| ⚠️ Not yet verified | Real Xorg on a real virtual terminal and GPU, real gamepads, `pam_systemd`/elogind session registration, systemd and OpenRC service start, Arch- and Gentoo-style PAM layouts, the full `SGBU.sh` run on each distribution, real desktops shutting down cleanly on a switch, Steam/RetroArch behaviour under `sxmbu-wm` (only generic fullscreen and focus handling is tested) |

Known limitations:

- X11 only (no Wayland), no "other user" field and no password change at the login screen.
- Layout and colours imitate the PS3 XMB closely, but icons and backgrounds are drawn from scratch and the text is only roughly the same font.
- Nine of the twelve monthly colours are approximations (see [Monthly colours](#monthly-colours)).
- The SXMBU window manager is deliberately minimal (no panel, tray, notifications, lock screen or polkit agent; see [The SXMBU session](#the-sxmbu-session-its-own-desktop)). Applications that assume a full desktop may need one of those pieces installed.
- `ps4-fix.sh` is Arch-only. `gyro-sensor.py` is a leftover that nothing uses any more.
- Some settings depend on your desktop environment and the tools installed.

## Naming and history

New components use the new name (for example `sxmbu-wm`). The project began as *Simple Game Boot Utility (SGBU)*, a TTY boot menu. It is now a graphical login manager and XMB called **SXMBU — Simple XMB Utility**. The command names, `/etc/sgbu`, `~/.config/sgbu`, `SGBU_XMB_*` keys, `SGBU.sh` and the GitHub repository name keep the old `sgbu` prefix on purpose, so existing installs, configs and links don't break. Renaming them would be a separate, breaking change.

Older installers (`install_sgbu_arch.sh`, the Debian experiments) are archived in `old/`. Use `SGBU.sh`.

## License

[MIT](LICENSE) © stuffbymax

*PlayStation, PlayStation 3 and XrossMediaBar are trademarks of Sony Interactive Entertainment. SXMBU is an independent project, not affiliated with or endorsed by Sony, and contains no Sony artwork or code; all icons and backgrounds are drawn from scratch.*
