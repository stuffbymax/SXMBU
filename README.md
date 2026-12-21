# Simple Game Boot Utility (SGBU)

A **fully graphical, PlayStation 3-style console login and launcher** for Linux: a GTK3 login manager (PS3 "select a user" screen), a PS3 XrossMediaBar (XMB) shell, gamepad support, and Steam (Big Picture) + RetroArch — with Vulkan driver selection, Bluetooth setup, and bundled controller/emulator configs. There is no TTY menu any more; the machine boots straight into the graphical login.

> ⚠️ **Warning:** This is experimental and modifies system files (pacman/apt/emerge repos, the display-manager service, PAM services, udev rules, group memberships). Review the scripts before running them, and test in a disposable environment first.

---

## Which script do I run?

| Script | Status | Notes |
|---|---|---|
| **`SGBU.sh`** | ✅ **Active — use this one** | Multi-distro installer. Supports **Arch Linux, Debian/Ubuntu, and Gentoo**. This is where new features land first. |
| `install_sgbu_arch.sh` | 🟡 **Deprecated** | Arch-only installer. Being phased out in favor of `SGBU.sh` now that the multi-distro script has full feature parity. Still functional, but won't receive new features going forward. |
| `SGBU-debian-testing.sh` / `SGBU-debian-old.sh` | 🗄️ **Deprecated / archived** | Early Debian-specific experiments, superseded by `SGBU.sh`. Kept in `old/` for reference only — do not use for new installs. |

> `SGBU.sh` is the installer. The graphical pieces are C programs written with GTK3: the login manager (`login/`) and the XMB shell (`xmb-shell.c`). Use `./preview.sh greeter` or `./preview.sh xmb` to try them in a window without installing anything. **The terminal boot menu (`bootmenu.sh`, `xmb-ui.sh`, `test_ui.sh`) has been removed.** Existing installs are migrated automatically (see *Upgrading from the TTY menu*).

If you're starting fresh, **run `SGBU.sh`**.

---

## Features

* **Graphical login manager** (`sgbu-dm` + `sgbu-greeter`, see *Login manager* below)
  A PS3-style user-select screen on the same animated wave background as the XMB, password prompt with an on-screen keyboard for controllers, session and power options, optional autologin.

* **PS3-style XMB shell** (`sgbu-xmb-shell`, see *PS3-style XMB* below)
  Starts as your session after login inside an XFCE X11 session. It reads XFCE's Applications menu through Garcon so installed launchers appear in the Game category.

* **Multi-Distro Package Handling**
  Detects Arch (`pacman`), Debian/Ubuntu (`apt-get`), or Gentoo (`emerge`) and installs the right package names for each — base tools, Vulkan drivers, and Steam.

* **Vulkan Driver Selection**
  Interactive menu to pick AMD (amdvlk or RADV/mesa), NVIDIA (proprietary or open kernel module), or Intel drivers at install time.

* **Gamepad Support**
  `gamepad_to_keys.py` maps PS3, PS4, PS5, Xbox 360/One/Series, and generic controllers to keyboard keys for menu navigation, with analog-stick D-pad emulation.

* **Bundled Configs (RetroArch / AntiMicroX)**
  If you clone the full repo, the installer automatically deploys:
  * `conf/retroarch` → `~/.config/retroarch` (existing `retroarch.cfg` is backed up, not overwritten silently)
  * `conf/antimicrox` → `~/.config/antimicrox`
  RetroArch picks up its config from `~/.config/retroarch` automatically and AntiMicroX can load the bundled profile — no manual setup needed. If the `conf` folder isn't found next to the script, this step is skipped with a clear notice instead of failing.

* **PS4 Controller Bluetooth Fix**
  Optional `ps4-fix.sh` reloads the `hid_sony` kernel module and walks you through pairing a DualShock 4 over Bluetooth (fixes touchpad/button issues). The installer asks if you want to run it (Arch-only for now, since it calls `pacman` directly).

* **RetroArch Cores**
  Automatically downloads the latest nightly cores for Linux x86_64.

* **Bluetooth & login service**
  Enables and starts Bluetooth (systemd or OpenRC) and enables `sgbu-login.service` in place of any other display manager (gdm, sddm, lightdm, lxdm, xdm). The previous display manager is remembered and restored by `--uninstall`.

* **Diagnostics**
  Built-in `diagnostic.sh` reports Vulkan/GPU, Steam, Bluetooth, Xorg, RetroArch, AntiMicroX profile, input devices, and init system status — useful for troubleshooting after install.

---

## Prerequisites

* Arch Linux, Debian/Ubuntu, or Gentoo (or a close derivative)
* `sudo` access
* Python 3 with `evdev` (on Arch, install `python-evdev` if it is not available)

---

## Installation

```bash
git clone https://github.com/stuffbymax/Simple-Game-Boot-Utility.git
cd Simple-Game-Boot-Utility
chmod +x SGBU.sh
./SGBU.sh
reboot
```

Run it **from inside the cloned repo** — the installer looks for `conf/` and `ps4-fix.sh` next to itself, so those steps only work if the whole repo is present, not just the script on its own.

After reboot the SGBU login screen appears. Choose a user, enter the password (keyboard, or the on-screen keyboard with a gamepad), and the XMB shell starts. **Log Out** / **Switch User** in the XMB returns to the login screen.

To remove SGBU's installed executables and login manager, run:

```bash
./SGBU.sh --uninstall
```

The uninstaller asks for confirmation, preserves installed packages and user configs, removes the SGBU executables, login service, PAM services and `sgbu-greeter` account, and re-enables the display manager and default target that were active before SGBU took over. Bootloader/Plymouth settings, Bluetooth and group changes are left untouched.

**Upgrading from the TTY menu** - running the installer again removes the old `bootmenu.sh` trigger from `~/.bash_profile`/`~/.profile`, the TTY1 autologin override (systemd) and the SGBU `/etc/inittab` entry (OpenRC, only if SGBU saved the original line). Anything that does not exactly match what SGBU generated is left alone and reported.

Try the graphical pieces without installing:

```bash
./preview.sh greeter   # login screen with fake users (password: sgbu)
./preview.sh xmb       # the XMB shell in a window
```

**Monthly colours** - with `COLOR=auto` (the default, in both the XMB and the login screen) the background changes with the calendar month, like the PS3: Jan silver, Feb rose, Mar teal, Apr pink, May lime, Jun blue, Jul cyan, Aug purple, Sep green, Oct orange, Nov brown, Dec red. March, August and September were sampled from real screenshots; the other nine follow the same two-tone recipe and are my approximation, so tune them in the `xmb_palettes()` table in `login/xmb-draw.h` if you remember them differently. Pick a fixed colour in Settings > Theme Settings > Background Settings (including `black`), or preview any month with `SGBU_XMB_MONTH=8 ./preview.sh xmb`.

## Login manager

`sgbu-dm` (a small root daemon) starts the X server on VT1, runs `sgbu-greeter` as the unprivileged `sgbu-greeter` account, authenticates through **PAM** and starts the session. When the session ends X is restarted and the login screen returns.

* **Greeter**: avatars come from `~/.face` / `~/.face.icon` / AccountsService (read by the daemon as root, only regular files owned by that user, PNG/JPEG, <2 MB, never through symlinks) and are sent to the greeter; the greeter never sees PAM or the filesystem of other users. Left/Right chooses a user, Cross/Enter logs in, Triangle/Space (or Start/F5) opens Options (session, restart, turn off, suspend), R1/F1 toggles the on-screen keyboard in the password prompt. The gamepad mapper runs as root during the login screen so controllers work there too.
* **Sessions**: `SGBU XMB` (default) plus any `*.desktop` file in `/usr/share/xsessions`. `sgbu-session` starts the gamepad mapper, an XFCE session, then the XMB shell; leaving the shell ends the session.
* **Auth**: only users listed by the daemon can log in (uid ≥ `min_uid`, a real shell, not in `hidden_users`); the session choice is validated against the daemon's own list; the password is sent over an inherited socket pair and wiped after use. PAM services are `/etc/pam.d/sgbu` and `/etc/pam.d/sgbu-autologin` (generated for Arch/Gentoo `system-local-login` or Debian/Ubuntu `common-*` layouts; an existing non-SGBU file is backed up as `*.sgbu-backup`).
* **Configuration**: `/etc/sgbu/login.conf` (kept across re-installs): `vt`, `xserver`, `xserver_args`, `min_uid`, `hidden_users`, `autologin_user` (first session after boot only), and `[greeter]` `color` (`auto` = by month, or a fixed colour, see *Monthly colours*), `waves`, `particles`, `fps`, `background`, `logo`.
* **Services**: `sgbu-login.service` (systemd, `Alias=display-manager.service`) or `/etc/init.d/sgbu-login` (OpenRC). The installer enables it but does not start it, so it takes over on the next boot.
* **Limits**: X11/Xorg only (no Wayland sessions); no password change prompt at login (an expired password is reported and must be changed elsewhere); the greeter lists accounts, there is no "other user" field; seat/device access relies on logind or elogind via `pam_systemd`.

---

## PS3-style XMB (graphical shell)

The graphical shell (`xmb-shell.c`) is a custom-drawn GTK3/Cairo XrossMediaBar. No new build dependencies were added (GTK3, Garcon, Cairo and Pango were already required); `python3` is only used by the optional friends integration. It runs on X11 only.

**Layout and behaviour**

- Eight categories across the upper-middle of the screen: Users, Settings, Photo, Music, Video, Game, Network, Friends. The selected category is enlarged, glows and shows its name; the others stay visible. Each category remembers its selected item.
- A vertical list sits below the bar (icon left, label right) and scrolls smoothly. Submenus slide in; Back (Circle/Esc/Left) returns. Lists stop at the ends like the PS3 (no wrap-around).
- Animated wave ribbons, drifting particles, a month-dependent colour (or fixed colour), optional custom wallpaper, clock/date top-right, a hint bar and toast messages. Redraws are throttled (30 fps default, 15/30/60 selectable) and idle with effects off costs almost nothing.
- Info lines (CPU, GPU, network...) are fetched only when you open them, asynchronously, and cached for a short time. Nothing polls hardware in the background.

**Input** - keyboard and the existing `gamepad_to_keys.py` mapper (installed by `SGBU.sh`) work at the same time; the shell reads ordinary key events, so PS3/PS4/PS5/Xbox/generic pads all work through the mapper. Holding a direction repeats.

| Pad button | Key | Action |
|---|---|---|
| D-pad | Arrows | Move (Left also goes back inside a submenu) |
| Cross / A | Enter | Select |
| Circle / B | Esc | Back (at the top level: Quick Menu) |
| Triangle / Y | Space | Options for the selected item (Select, Information, Refresh) |
| Square / X | Backspace | Refresh the current list (clears cached info) |
| Start | F5 | Quick Menu (Resume, Restart, Turn Off, Log Out) |
| Select | F4 | Information panel |
| L1 / R1 | Tab / F1 | Previous / next category |

If your pad's mapper layout differs, the keys are what matter. Set **Settings > System Settings > Button Hints** to `xbox` for A/B/Y labels.

**Categories**

- **Users**: current user, user management, switch user, log out and switch user (both end the session and return to the login screen), restart / turn off (with confirmation).
- **Settings**: System, Theme, Display, Sound, Security, Network, Date and Time, Accessory, Printer, Power Save and Remote Play settings, plus Integration Settings. The Linux items live inside them: System Information, Hardware Information (CPU / GPU / Memory / Storage), Startup Settings, UI Animation Settings, Game Launcher Settings, Display Resolution and Refresh Rate (via `xrandr`), Audio Devices and volume (`wpctl`, `pactl` or `amixer`), Controller Information, Bluetooth Devices (`bluetoothctl`), Background Settings and Icon Settings. Items whose program is missing are greyed out and say "Not available" instead of pretending to work.
- **Photo / Music / Video**: library lists from your Pictures / Music / Videos folders (change with the "Set ... Directory" items), viewer/player launchers, slideshow (`feh` or `mpv`), playback controls (`playerctl`). Players are picked from what is installed.
- **Game**: Steam, RetroArch, Installed Games (Steam library parsed from `appmanifest_*.acf` plus desktop games), Emulators, Game Library, Recently Launched, all XFCE Applications (kept from the previous shell) and Game Settings.
- **Network**: connection info, status, browser, diagnostics (gateway/internet/DNS), network settings.
- **Friends**: see below.

**Steam console mode** (Game > Game Settings)

- *Launch Steam*, *Launch Steam Big Picture*, *Launch Steam Desktop Mode*, *Default Steam Launch Mode* (default: Big Picture), *Steam Startup Behaviour* (default: manual) and *Return to SGBU After Steam Exits* (default: on; off closes SGBU when Steam exits).
- Big Picture runs `steam -gamepadui`. If Steam is already running, SGBU hands the request to that instance (`steam://open/bigpicture`) and never starts a second one. SGBU is hidden while a Steam it started is running and comes back when it exits. No Steam files are modified.

**Friends integrations (optional, both OFF by default)** - Settings > Integration Settings: Enable Steam Integration, Enable Discord Integration, Automatically Connect (off), Show Friend Activity (on), Show Online Status (on). Nothing runs for a disabled integration, nothing is enabled automatically, and no account is required. With both off the Friends category just explains where to enable them.

- *Steam*: friend names come from Steam's local cache. Online/offline/playing status uses Valve's official Web API and therefore needs your own Steam Web API key (Integration Settings > Steam Web API Key) and a public friends list; without a key you see names only and a note saying so. Your Steam password is never requested. "Open Steam" opens the Steam friends window.
- *Discord*: Discord provides no supported API for a launcher to list a user's friends, and SGBU does not use self-bots or unofficial endpoints. What is supported is a server's public Widget: enter a Server ID (with the Widget enabled in Server Settings) to list online members and what they play. "Open Discord" starts the Discord app if installed.
- Results are cached for two minutes; Square/Backspace refreshes. The API key is stored in plain text in `~/.config/sgbu/xmb.conf`.

**Persistence** - all preferences are written to `~/.config/sgbu/xmb.conf` (`SGBU_XMB_*`): `COLOR`, `WAVES`, `PARTICLES`, `ANIM`, `FPS`, `ICONSET` (`builtin`/`theme`), `BGIMG`, `CLOCK24`, `UISOUNDS` (needs `canberra-gtk-play`), `DEFCAT`, `BLANK`, `CTRL_LAYOUT`, `STEAM_*`, `INTEG_*`, `PHOTO_DIR`, `MUSIC_DIR`, `VIDEO_DIR`. The first time the shell changes an existing file, the original is copied to `xmb.conf.bak`, and unknown keys are preserved. Custom wallpapers go in `~/.config/sgbu/backgrounds/`. Recently launched games are stored in `~/.config/sgbu/recent`.

**Optional runtime tools** (everything degrades gracefully if missing): `xrandr`, `xset`, `wpctl`/`pactl`/`amixer`, `nmcli`, `bluetoothctl`, `feh`, `mpv`/`vlc`, `playerctl`, `steam`, `retroarch`, `lspci`, `lscpu`, `python3`.

**Developer test mode** - `SGBU_XMB_WINDOWED=1 ./xmb-shell --test "right down enter dump snap:/tmp/a.png"` replays keys headlessly (`dump` prints the state, `snap:` writes a PNG, `cfg:KEY=VALUE` sets a preference). Run it under `xvfb-run` for CI.

## File Locations

| File / Directory                | Purpose                                              |
| -------------------------------- | ----------------------------------------------------- |
| `/usr/local/bin/sgbu-dm`          | Login manager daemon (root; X server, PAM, session)    |
| `/usr/local/bin/sgbu-greeter`     | PS3-style GTK3 login screen (runs unprivileged)        |
| `/usr/local/bin/sgbu-session`     | Session script: gamepad mapper, XFCE, XMB shell        |
| `/etc/sgbu/login.conf`            | Login manager configuration                            |
| `/etc/pam.d/sgbu`, `sgbu-autologin` | PAM services used by the login manager               |
| `/etc/systemd/system/sgbu-login.service` / `/etc/init.d/sgbu-login` | Service definitions |
| `login/`                          | Sources: `sgbu-dm.c`, `sgbu-greeter.c`, `xmb-draw.h`, `install-login.sh`, service files |
| `/usr/local/bin/sgbu-xmb-shell` | Native C/GTK3 X11 XMB launcher                         |
| `xmb-shell.c` | Source for the native XMB shell                          |
| `/usr/local/bin/sgbu-friends.py` / `sgbu-friends.py` | Optional Steam/Discord friends helper (only run when enabled) |
| `/usr/local/bin/sgbu-gyro-sensor.py` | Optional Sony controller gyro reader                 |
| `/usr/local/bin/gamepad_to_keys.py` | Python gamepad-to-keyboard mapper                    |
| `/usr/local/bin/diagnostic.sh`    | System diagnostics script                              |
| `conf/retroarch/`                 | Bundled RetroArch config, deployed to `~/.config/retroarch` |
| `conf/antimicrox/`                | Bundled AntiMicroX profile(s), deployed to `~/.config/antimicrox` |
| `~/.config/retroarch/cores/`      | Downloaded RetroArch cores                             |
| `preview.sh`                      | Run the greeter / XMB in a window for development     |
| `ps4-fix.sh`                       | Optional DualShock 4 Bluetooth pairing fix (Arch)      |
| `emulators/`                       | Emulator-related assets/configs                        |
| `old/`                             | Archived/deprecated scripts, kept for reference        |

---

## Controller Mapping

* **PS3 / PS4 / PS5**: Cross/X → Enter, Circle → Escape, Square → Backspace, Triangle → Space, D-Pad → Arrows
* **Xbox / Generic**: A → Enter, B → Escape, X → Backspace, Y → Space, D-Pad → Arrows

Mappings can be modified in `gamepad_to_keys.py`. Menu navigation also works via the left analog stick.

---

## Known Issues

* AntiMicroX/RetroArch configs only deploy if you clone the full repo (not if you download a single script file).
* `ps4-fix.sh` currently only runs automatically from `SGBU.sh` on Arch, since it calls `pacman` directly.
* Some settings may not apply automatically depending on your desktop environment — this project is still experimental.

See `todo.md` for planned work.

---

## License

[MIT License](https://raw.githubusercontent.com/stuffbymax/Simple-Game-Boot-Utility/main/LICENSE)

---

## Screenshots
<img width="2560" height="1080" alt="monthly-colours" src="https://github.com/user-attachments/assets/59767a29-bd6f-4b45-a32b-517e580d893e" />
<img width="1280" height="720" alt="preview-xmb-desktop-sessions" src="https://github.com/user-attachments/assets/0f0e0109-931a-4de0-89c5-08bbed9d8e8b" />
<img width="1280" height="720" alt="preview-login-session-picker" src="https://github.com/user-attachments/assets/66967491-6f44-4c25-af9a-23e04c43c694" />
<img width="1280" height="720" alt="preview-login" src="https://github.com/user-attachments/assets/cd3e31a5-4eaa-400d-83c0-e6be060e303a" />
<img width="1280" height="720" alt="preview-xmb-march" src="https://github.com/user-attachments/assets/4f8f2b6f-5f01-4f06-91ea-421aa2b341b1" />

