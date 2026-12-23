#!/usr/bin/env bash
# created BY marinP/stuffbymax (Multi-Distro fork)
# description: Installer script for Simple Game Boot Utility (SGBU) - Multi-Distro Edition
# Supports: Arch Linux, Debian/Ubuntu, Gentoo
# License: MIT
# version 0.0.7.0 - GamepadUI, Multi-Distro, Steam + Vulkan driver selection, bundled RetroArch/AntiMicroX configs
#
# NOTE: This script expects to be run from inside a clone of the SGBU repo,
# with a "conf" folder sitting next to it (conf/retroarch, conf/antimicrox).
# If you only downloaded this file on its own, the RetroArch/AntiMicroX
# config deployment step will be skipped automatically.
set -euo pipefail

# -------------------------------
# CONFIGURATION & PATHS
# -------------------------------
USER_NAME="$(whoami)"
GAMEPAD_PYTHON="/usr/local/bin/gamepad_to_keys.py"
DIAGNOSTIC="/usr/local/bin/diagnostic.sh"
XMB_SHELL="/usr/local/bin/sgbu-xmb-shell"
SXMBU_WM="/usr/local/bin/sxmbu-wm"
LOGIN_INSTALLER_DIR_NAME="login"
LOG_FILE="$HOME/install_log.txt"

# RetroArch core download: ask (default), or force with a flag / env var.
#   ./SGBU.sh --skip-cores     never download cores
#   ./SGBU.sh --with-cores     always download cores (no prompt)
#   SKIP_CORES=yes ./SGBU.sh   same as --skip-cores
SKIP_CORES="${SKIP_CORES:-ask}"
UNINSTALL=false
for arg in "$@"; do
    case "$arg" in
        --skip-cores) SKIP_CORES=yes ;;
        --with-cores) SKIP_CORES=no ;;
        --uninstall) UNINSTALL=true ;;
        -h|--help)
            echo "Usage: $0 [--skip-cores | --with-cores | --uninstall]"
            echo "  --skip-cores   don't download the RetroArch cores (saves a lot of time/disk)"
            echo "  --with-cores   download all RetroArch cores without asking"
            echo "  --uninstall    remove SGBU-owned system files (does not remove packages or user data)"
            exit 0
            ;;
        *) echo "Unknown option: $arg (try --help)" >&2; exit 2 ;;
    esac
done

# Directory this script lives in, and the bundled conf folder next to it
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CONF_DIR="$SCRIPT_DIR/conf"

# Colors
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
CYAN='\033[0;36m'
NC='\033[0m'

exec > >(tee -a "$LOG_FILE") 2>&1

uninstall_sgbu() {
    echo -e "${YELLOW}This removes the SGBU login manager, XMB shell and their installed system files.${NC}"
    echo "Installed packages, user configs, group memberships, Bluetooth state, bootloader settings, and Plymouth/initramfs settings are left unchanged."
    read -r -p "Continue with SGBU uninstall? [y/N]: " answer
    [[ "${answer,,}" == "y" || "${answer,,}" == "yes" ]] || return 1

    local -a installed_files=(
        "$GAMEPAD_PYTHON" "$DIAGNOSTIC" "$XMB_SHELL" "$SXMBU_WM"
        "/usr/local/bin/sgbu-gyro-sensor.py"
        # files from older TTY-menu releases
        "/usr/local/bin/bootmenu.sh" "/usr/local/bin/sgbu-xmb-ui.sh" "/usr/local/bin/sgbu-xmb-desktop.sh"
    )
    sudo rm -f -- "${installed_files[@]}"
    sudo rm -f /etc/sgbu/splash.conf

    # login manager (service, PAM, greeter) + undo of any old TTY1 autologin setup
    if [ -f "$SCRIPT_DIR/login/install-login.sh" ]; then
        bash "$SCRIPT_DIR/login/install-login.sh" uninstall
    else
        echo "login/install-login.sh not found next to SGBU.sh; skipping login manager removal."
    fi

    local modules_file="/etc/modules-load.d/uinput.conf"
    if sudo test -f "$modules_file" && sudo awk 'NR == 1 && $0 == "uinput" { ok = 1 } END { if (NR != 1 || !ok) exit 1 }' "$modules_file"; then
        sudo rm -f -- "$modules_file"
    fi
    local gentoo_modules="/etc/conf.d/modules"
    if sudo test -f "$gentoo_modules" && sudo grep -Fxq "uinput" "$gentoo_modules"; then
        sudo sed -i '/^uinput$/d' "$gentoo_modules"
        sudo test -s "$gentoo_modules" || sudo rm -f -- "$gentoo_modules"
    fi
    local udev_file="/etc/udev/rules.d/99-uinput.rules"
    if sudo test -f "$udev_file" && sudo awk 'NR == 1 && $0 == "KERNEL==\"uinput\", MODE=\"0660\", GROUP=\"input\", OPTIONS+=\"static_node=uinput\"" { ok = 1 } END { if (NR != 1 || !ok) exit 1 }' "$udev_file"; then
        sudo rm -f -- "$udev_file"
        sudo udevadm control --reload-rules 2>/dev/null || true
        sudo udevadm trigger 2>/dev/null || true
    fi

    sudo rmdir /etc/sgbu 2>/dev/null || true

    echo -e "${GREEN}SGBU executables and login manager removed.${NC}"
    echo "Review /etc/default/grub, boot entries, and /usr/share/plymouth/themes/sgbu manually if you want to undo those optional changes."
    echo "User configs and installed packages were preserved."
}

if $UNINSTALL; then
    uninstall_sgbu
    exit $?
fi

echo -e "${CYAN}================================================"
echo -e "  Simple Game Boot INSTALLER v0.0.8"
echo -e "  Multi-Distro Edition"
echo -e "  warning: This script modifies system files and installs packages."
echo -e "  Please review the script before running."
echo -e "  Controller mapping now only needs python-evdev (official repos on"
echo -e "  every supported distro, no AUR required). evdev's own UInput class"
echo -e "  is used to emit key events, so the old python-uinput AUR dependency"
echo -e "  has been removed entirely."
echo -e "  on arch the script will enable multilib repo and install steam and vulkan drivers automatically"
echo -e "  If you are using Gentoo, make sure to set the appropriate USE flags for Vulkan and Steam support."
echo -e "  This script is provided as-is. Use at your own risk."
echo -e "  Supported distros: Arch Linux, Debian/Ubuntu, Gentoo"
echo -e "================================================${NC}"
echo "Includes: Steam (GamepadUI), Vulkan driver selection, Bluetooth, Controller Mapping, RetroArch/AntiMicroX configs, PS4 Bluetooth fix (Arch)"
echo ""

# -------------------------------
# DISTRO DETECTION
# -------------------------------
detect_distro() {
    if command -v pacman >/dev/null 2>&1; then
        echo "arch"
    elif command -v apt-get >/dev/null 2>&1; then
        echo "debian"
    elif command -v emerge >/dev/null 2>&1; then
        echo "gentoo"
    else
        echo "unknown"
    fi
}

DISTRO="$(detect_distro)"

case "$DISTRO" in
    arch)
        echo -e "${GREEN}Detected: Arch Linux${NC}"
        ;;
    debian)
        echo -e "${GREEN}Detected: Debian/Ubuntu${NC}"
        ;;
    gentoo)
        echo -e "${GREEN}Detected: Gentoo Linux${NC}"
        ;;
    *)
        echo -e "${RED}Unsupported distribution. This script supports Arch, Debian/Ubuntu, and Gentoo.${NC}"
        exit 1
        ;;
esac

# -------------------------------
# PACKAGE MANAGER HELPERS
# -------------------------------

pkg_update() {
    case "$DISTRO" in
        arch)    sudo pacman -Syu --noconfirm ;;
        debian)  sudo apt-get update && sudo apt-get upgrade -y ;;
        gentoo)  sudo emerge --sync && sudo emerge -uDN @world ;;
    esac
}

pkg_install() {
    # Usage: pkg_install pkg1 pkg2 ...
    case "$DISTRO" in
        arch)    sudo pacman -S --needed --noconfirm "$@" ;;
        debian)  sudo apt-get install -y "$@" ;;
        gentoo)  sudo emerge --ask=n "$@" ;;
    esac
}

pkg_install_optional() {
    # Like pkg_install but failures are non-fatal
    pkg_install "$@" || echo -e "${YELLOW}Some packages failed to install, continuing...${NC}"
}

# -------------------------------
# DISTRO-SPECIFIC PACKAGE MAPS
# -------------------------------

# Returns distro-appropriate package name(s) for a logical group
pkgs_base() {
    case "$DISTRO" in
        arch)
            # NOTE: retroarch-assets-xmb / retroarch-assets-xmb-sound are NOT official
            # Arch packages (they don't exist in repos or AUR under that name) - dropped.
            # retroarch-assets-ozone ships with RetroArch by default and IS a real package.
            echo "bluez bluez-utils retroarch retroarch-assets-ozone \
                  xorg-server xorg-xinput xorg-xrandr xorg-xset pam unzip zip \
                  antimicrox onboard \
                  python-evdev gtk3 libx11 dbus gcc pkgconf \
                  wget curl neovim tmux rfkill"
            ;;
        debian)
            echo "bluez bluez-utils retroarch \
                  xorg xinput x11-xserver-utils libpam0g-dev \
                  antimicrox onboard \
                  python3-evdev libgtk-3-dev libx11-dev dbus dbus-x11 gcc pkg-config \
                  wget curl unzip zip neovim tmux rfkill antimicrox"
            ;;
        gentoo)
            echo "net-wireless/bluez \
                  games-emulation/retroarch \
                  x11-base/xorg-server x11-apps/xinput x11-apps/xrandr x11-apps/xset sys-libs/pam \
                  games-util/antimicrox app-accessibility/onboard \
                  dev-python/evdev x11-libs/gtk+ x11-libs/libX11 sys-apps/dbus sys-devel/gcc virtual/pkgconfig \
                  net-misc/wget net-misc/curl app-arch/unzip app-editors/neovim app-misc/tmux \
                  sys-apps/rfkill"
            ;;
    esac
}

# Vulkan packages per GPU choice per distro
pkgs_vulkan() {
    local choice="$1"
    case "$DISTRO" in
        arch)
            case "$choice" in
                1) echo "mesa lib32-mesa vulkan-radeon lib32-vulkan-radeon amdvlk lib32-amdvlk vulkan-icd-loader lib32-vulkan-icd-loader" ;;
                2) echo "mesa lib32-mesa vulkan-radeon lib32-vulkan-radeon vulkan-icd-loader lib32-vulkan-icd-loader" ;;
                3) echo "nvidia nvidia-utils lib32-nvidia-utils vulkan-icd-loader lib32-vulkan-icd-loader" ;;
                4) echo "nvidia-open nvidia-utils lib32-nvidia-utils vulkan-icd-loader lib32-vulkan-icd-loader" ;;
                5) echo "mesa lib32-mesa vulkan-intel lib32-vulkan-intel intel-media-driver vulkan-icd-loader lib32-vulkan-icd-loader" ;;
            esac
            ;;
        debian)
            case "$choice" in
                1) echo "mesa-vulkan-drivers libvulkan1 mesa-utils amdvlk vulkan-tools" ;;
                2) echo "mesa-vulkan-drivers libvulkan1 mesa-utils vulkan-tools" ;;
                3) echo "nvidia-driver nvidia-vulkan-icd libvulkan1 vulkan-tools" ;;
                4) echo "nvidia-open-dkms nvidia-vulkan-icd libvulkan1 vulkan-tools" ;;
                5) echo "mesa-vulkan-drivers intel-media-va-driver libvulkan1 vulkan-tools" ;;
            esac
            ;;
        gentoo)
            case "$choice" in
                1) echo "media-libs/mesa dev-util/vulkan-headers media-libs/vulkan-loader x11-drivers/amdgpu-pro-vulkan" ;;
                2) echo "media-libs/mesa dev-util/vulkan-headers media-libs/vulkan-loader" ;;
                3) echo "x11-drivers/nvidia-drivers media-libs/vulkan-loader dev-util/vulkan-headers" ;;
                4) echo "x11-drivers/nvidia-drivers media-libs/vulkan-loader dev-util/vulkan-headers" ;;
                5) echo "media-libs/mesa dev-util/vulkan-headers media-libs/vulkan-loader" ;;
            esac
            ;;
    esac
}

pkgs_steam() {
    case "$DISTRO" in
        arch)   echo "steam" ;;
        debian) echo "steam-installer" ;;
        gentoo) echo "games-util/steam-launcher" ;;
    esac
}

pkgs_blueman() {
    case "$DISTRO" in
        arch)   echo "blueman" ;;
        debian) echo "blueman" ;;
        gentoo) echo "net-wireless/blueman" ;;
    esac
}

# -------------------------------
# CONFIRM
# -------------------------------
read -r -p "This script modifies system files. Continue? [y/N]: " CONFIRM
[[ "${CONFIRM,,}" != "y" ]] && exit 1

# -------------------------------
# 1. VULKAN DRIVER SELECTION
# -------------------------------
echo ""
echo -e "${CYAN}================================================"
echo -e "   VULKAN DRIVER SELECTION"
echo -e "================================================${NC}"
echo "Choose your GPU / Vulkan driver:"
echo ""
echo "  1) AMD       - amdvlk + mesa/RADV            (RADV is included via mesa)"
echo "  2) AMD RADV  - mesa only                      (open-source, recommended for most AMD)"
echo "  3) NVIDIA    - proprietary                    (Maxwell/Pascal/Turing/Ampere+)"
echo "  4) NVIDIA (open) - open-source kernel module  (Turing+)"
echo "  5) Intel     - mesa + intel-media-driver      (Iris Xe / Arc)"
echo "  6) Skip      - I'll install Vulkan drivers manually"
echo ""
read -r -p "Enter choice [1-6]: " VULKAN_CHOICE

VULKAN_PKGS=()
case "$VULKAN_CHOICE" in
    1) echo -e "${GREEN}Selected: AMD (amdvlk + mesa/RADV)${NC}"    ; IFS=' ' read -ra VULKAN_PKGS <<< "$(pkgs_vulkan 1)" ;;
    2) echo -e "${GREEN}Selected: AMD RADV (mesa only)${NC}"         ; IFS=' ' read -ra VULKAN_PKGS <<< "$(pkgs_vulkan 2)" ;;
    3) echo -e "${GREEN}Selected: NVIDIA proprietary${NC}"            ; IFS=' ' read -ra VULKAN_PKGS <<< "$(pkgs_vulkan 3)" ;;
    4) echo -e "${GREEN}Selected: NVIDIA open (kernel module)${NC}"   ; IFS=' ' read -ra VULKAN_PKGS <<< "$(pkgs_vulkan 4)" ;;
    5) echo -e "${GREEN}Selected: Intel${NC}"                         ; IFS=' ' read -ra VULKAN_PKGS <<< "$(pkgs_vulkan 5)" ;;
    6) echo -e "${YELLOW}Skipping Vulkan driver installation.${NC}"   ; VULKAN_PKGS=() ;;
    *) echo -e "${RED}Invalid choice, skipping Vulkan.${NC}"          ; VULKAN_PKGS=() ;;
esac

# -------------------------------
# 1B. RETROARCH CORES (optional, big download)
# -------------------------------
if [ "$SKIP_CORES" = "ask" ]; then
    echo ""
    echo -e "${CYAN}RetroArch cores${NC} are emulators downloaded from the libretro buildbot."
    echo "The full set is large (several GB). You can skip it and install cores later"
    echo "from RetroArch's Online Updater or your package manager."
    read -r -p "Download RetroArch cores? [Y/n]: " CORES_CHOICE
    case "${CORES_CHOICE,,}" in
        n|no) SKIP_CORES=yes ;;
        *)    SKIP_CORES=no ;;
    esac
fi
if [ "$SKIP_CORES" = "yes" ]; then
    echo -e "${YELLOW}Skipping RetroArch core download.${NC}"
fi

# -------------------------------
# 2. DISTRO-SPECIFIC SETUP
# -------------------------------
echo -e "${YELLOW}Performing distro-specific pre-install setup...${NC}"

case "$DISTRO" in
    arch)
        # Enable multilib (required for Steam 32-bit libs)
        echo -e "${YELLOW}Enabling multilib repository...${NC}"
        if ! grep -q '^\[multilib\]' /etc/pacman.conf; then
            sudo tee -a /etc/pacman.conf >/dev/null <<'MULTILIB'

[multilib]
Include = /etc/pacman.d/mirrorlist
MULTILIB
            echo -e "${GREEN}multilib enabled.${NC}"
        else
            echo -e "${GREEN}multilib already enabled.${NC}"
        fi
        sudo pacman -Syu --noconfirm
        ;;

    debian)
        # Enable 32-bit architecture and non-free repos (needed for Steam / Nvidia)
        echo -e "${YELLOW}Enabling i386 (multiarch) and non-free repos...${NC}"
        sudo dpkg --add-architecture i386
        # Add contrib/non-free if not already present (best-effort)
        if ! grep -qE 'non-free|contrib' /etc/apt/sources.list 2>/dev/null; then
            echo -e "${YELLOW}Note: contrib/non-free may be required for Steam/NVIDIA. Edit /etc/apt/sources.list if packages are missing.${NC}"
        fi
        # Ubuntu: enable universe/multiverse
        if command -v add-apt-repository >/dev/null 2>&1; then
            sudo add-apt-repository -y universe 2>/dev/null || true
            sudo add-apt-repository -y multiverse 2>/dev/null || true
        fi
        sudo apt-get update
        ;;

    gentoo)
        # Sync portage tree
        echo -e "${YELLOW}Syncing Portage tree...${NC}"
        sudo emerge --sync
        # Remind user about USE flags for Vulkan / Steam
        echo -e "${YELLOW}Gentoo note: You may need to set USE flags for Vulkan/Steam support."
        echo -e "Example: echo 'media-libs/mesa vulkan' >> /etc/portage/package.use/sgbu${NC}"
        echo -e "${YELLOW}Also ensure ACCEPT_KEYWORDS contains ~amd64 if needed.${NC}"
        ;;
esac

# -------------------------------
# 3. INSTALL BASE PACKAGES
# -------------------------------
echo -e "${YELLOW}Installing base packages...${NC}"
IFS=' ' read -ra BASE_PKGS <<< "$(pkgs_base)"
pkg_install_optional "${BASE_PKGS[@]}"

echo -e "${YELLOW}Building the native GTK/X11 XMB shell...${NC}"
if command -v cc >/dev/null 2>&1 && command -v pkg-config >/dev/null 2>&1 &&
    pkg-config --exists gtk+-3.0 gio-unix-2.0; then
    XMB_BUILD=$(mktemp "${TMPDIR:-/tmp}/sgbu-xmb-shell.XXXXXX")
    if cc -O2 -Wall -Wextra $(pkg-config --cflags gtk+-3.0 gio-unix-2.0) \
        "$SCRIPT_DIR/xmb-shell.c" -o "$XMB_BUILD" \
        $(pkg-config --libs gtk+-3.0 gio-unix-2.0) -lm; then
        sudo install -m 755 "$XMB_BUILD" "$XMB_SHELL"
        echo -e "${GREEN}Native XMB shell installed to $XMB_SHELL.${NC}"
    else
        rm -f "$XMB_BUILD"
        echo -e "${RED}The XMB shell failed to build; SGBU is graphical only and cannot continue.${NC}"
        exit 1
    fi
    rm -f "$XMB_BUILD"
else
    echo -e "${RED}A C compiler, GTK3 and X11 development files are required (SXMBU has no terminal fallback).${NC}"
    exit 1
fi

# SXMBU's own window manager: the XMB session needs no other desktop environment
echo -e "${YELLOW}Building the SXMBU window manager (sxmbu-wm)...${NC}"
if pkg-config --exists x11 glib-2.0 && [ -f "$SCRIPT_DIR/wm/sxmbu-wm.c" ]; then
    WM_BUILD=$(mktemp "${TMPDIR:-/tmp}/sxmbu-wm.XXXXXX")
    if cc -O2 -Wall -Wextra $(pkg-config --cflags x11 glib-2.0) "$SCRIPT_DIR/wm/sxmbu-wm.c" -o "$WM_BUILD" \
        $(pkg-config --libs x11 glib-2.0); then
        sudo install -m 755 "$WM_BUILD" "$SXMBU_WM"
        echo -e "${GREEN}Window manager installed to $SXMBU_WM.${NC}"
    else
        rm -f "$WM_BUILD"
        echo -e "${RED}The window manager failed to build.${NC}"; exit 1
    fi
    rm -f "$WM_BUILD"
else
    echo -e "${RED}libX11/GLib development files or wm/sxmbu-wm.c are missing.${NC}"; exit 1
fi

[ -f "$SCRIPT_DIR/sgbu-friends.py" ] && sudo install -m 755 "$SCRIPT_DIR/sgbu-friends.py" /usr/local/bin/sgbu-friends.py

# -------------------------------
# 3B. LOGIN MANAGER (sgbu-dm + sgbu-greeter + sgbu-session)
# Replaces the old TTY1 autologin / boot menu: a PS3-style GTK3 user-select screen.
# -------------------------------
if [ ! -f "$SCRIPT_DIR/login/install-login.sh" ]; then
    echo -e "${RED}login/ directory not found next to SGBU.sh - run the installer from a full clone of the repo.${NC}"
    exit 1
fi
bash "$SCRIPT_DIR/login/install-login.sh" install || { echo -e "${RED}Login manager installation failed.${NC}"; exit 1; }

# -------------------------------
# 4. INSTALL VULKAN PACKAGES
# -------------------------------
if [ ${#VULKAN_PKGS[@]} -gt 0 ]; then
    echo -e "${YELLOW}Installing Vulkan packages: ${VULKAN_PKGS[*]}${NC}"
    pkg_install_optional "${VULKAN_PKGS[@]}"
fi

# -------------------------------
# 5. INSTALL STEAM
# -------------------------------
echo -e "${YELLOW}Installing Steam...${NC}"
IFS=' ' read -ra STEAM_PKGS <<< "$(pkgs_steam)"
pkg_install_optional "${STEAM_PKGS[@]}" || {
    echo -e "${RED}Steam installation failed. Check your repos/USE flags.${NC}"
}

# Debian: some systems need to run steam-installer interactively once
if [ "$DISTRO" = "debian" ]; then
    echo -e "${YELLOW}Note (Debian/Ubuntu): If Steam shows a licence dialog on first run, accept it manually.${NC}"
fi

# -------------------------------
# 6. DEPLOY BUNDLED CONFIG FILES (RetroArch / AntiMicroX)
# -------------------------------
deploy_conf_files() {
    echo -e "${YELLOW}Deploying bundled config files (RetroArch / AntiMicroX)...${NC}"
    echo -e "Looking for conf folder at: ${CONF_DIR}"

    if [ ! -d "$CONF_DIR" ]; then
        echo -e "${YELLOW}!${NC} No 'conf' folder found next to this script."
        echo -e "${YELLOW}!${NC} Make sure you cloned the full repo and are running this script from inside it:"
        echo -e "    git clone https://github.com/stuffbymax/Simple-Game-Boot-Utility.git"
        echo -e "    cd Simple-Game-Boot-Utility"
        echo -e "    ./install-multi.sh"
        echo -e "${YELLOW}Skipping RetroArch/AntiMicroX config deployment.${NC}"
        return
    fi

    # RetroArch config
    if [ -d "$CONF_DIR/retroarch" ]; then
        mkdir -p "$HOME/.config/retroarch"
        if [ -f "$HOME/.config/retroarch/retroarch.cfg" ]; then
            BACKUP="$HOME/.config/retroarch/retroarch.cfg.bak.$(date +%s)"
            cp "$HOME/.config/retroarch/retroarch.cfg" "$BACKUP" 2>/dev/null || true
            echo -e "${YELLOW}!${NC} Existing retroarch.cfg backed up to $BACKUP"
        fi
        cp -rT "$CONF_DIR/retroarch" "$HOME/.config/retroarch"
        echo -e "${GREEN}✓${NC} RetroArch config deployed to ~/.config/retroarch"
    else
        echo -e "${YELLOW}!${NC} No conf/retroarch folder in repo, skipping RetroArch config."
    fi

    # AntiMicroX config/profiles
    if [ -d "$CONF_DIR/antimicrox" ]; then
        mkdir -p "$HOME/.config/antimicrox"
        cp -rT "$CONF_DIR/antimicrox" "$HOME/.config/antimicrox"
        echo -e "${GREEN}✓${NC} AntiMicroX profile(s) deployed to ~/.config/antimicrox"
    else
        echo -e "${YELLOW}!${NC} No conf/antimicrox folder in repo, skipping AntiMicroX config."
    fi
}
deploy_conf_files

# -------------------------------
# 6B. PLYMOUTH BOOT SPLASH (sgbu_logo.png)
# -------------------------------
setup_plymouth_splash() {
    local LOGO="$SCRIPT_DIR/sgbu_logo.png"
    local THEME_DIR="/usr/share/plymouth/themes/sgbu"

    echo -e "${YELLOW}Setting up Plymouth boot splash...${NC}"

    if [ ! -f "$LOGO" ]; then
        echo -e "${YELLOW}!${NC} No sgbu_logo.png found next to this script ($SCRIPT_DIR)."
        echo -e "${YELLOW}!${NC} Skipping Plymouth splash setup. Drop sgbu_logo.png in the repo root and re-run to enable it."
        return
    fi

    # Make sure plymouth itself is installed (not always in pkgs_base on every distro)
    case "$DISTRO" in
        arch)   pkg_install_optional plymouth ;;
        debian) pkg_install_optional plymouth plymouth-themes ;;
        gentoo) pkg_install_optional sys-boot/plymouth ;;
    esac

    if ! command -v plymouth-set-default-theme >/dev/null 2>&1 && [ ! -d /usr/share/plymouth ]; then
        echo -e "${YELLOW}!${NC} Plymouth doesn't appear to be installed correctly, skipping splash setup."
        return
    fi

    sudo mkdir -p "$THEME_DIR"
    sudo cp "$LOGO" "$THEME_DIR/sgbu_logo.png"

    sudo tee "$THEME_DIR/sgbu.plymouth" >/dev/null << 'PLYMOUTH_EOF'
[Plymouth Theme]
Name=SGBU
Description=Simple Game Boot Utility splash screen
ModuleName=script

[script]
ImageDir=/usr/share/plymouth/themes/sgbu
ScriptFile=/usr/share/plymouth/themes/sgbu/sgbu.script
PLYMOUTH_EOF

    sudo tee "$THEME_DIR/sgbu.script" >/dev/null << 'SCRIPT_EOF'
# SGBU Plymouth theme - centers sgbu_logo.png on a black background
# with a simple fade-in and a small pulsing-dot progress indicator.

Window.SetBackgroundTopColor(0.0, 0.0, 0.0);
Window.SetBackgroundBottomColor(0.0, 0.0, 0.0);

logo.image = Image("sgbu_logo.png");
logo.sprite = Sprite(logo.image);
logo.x = Window.GetX() + Window.GetWidth()  / 2 - logo.image.GetWidth()  / 2;
logo.y = Window.GetY() + Window.GetHeight() / 2 - logo.image.GetHeight() / 2;
logo.sprite.SetPosition(logo.x, logo.y, 10000);
logo.opacity = 0;

fun fade_in_callback() {
    if (logo.opacity < 1) {
        logo.opacity += 0.05;
        logo.sprite.SetOpacity(logo.opacity);
    }
}
Plymouth.SetRefreshFunction(fade_in_callback);

# Small pulsing dots under the logo to show activity while packages load / boot proceeds
dot_count = 3;
dots = [];
for (i = 0; i < dot_count; i++) {
    dots[i].sprite = Sprite();
    dots[i].sprite.SetPosition(logo.x + logo.image.GetWidth() / 2 - (dot_count * 20) / 2 + i * 20,
                                logo.y + logo.image.GetHeight() + 30, 10001);
}

progress = 0;
fun pulse_callback() {
    progress++;
    for (i = 0; i < dot_count; i++) {
        active = (Math.Int(progress / 10) % dot_count == i);
        if (active) {
            dots[i].sprite.SetImage(Image.Text("●", 1, 1, 1));
        } else {
            dots[i].sprite.SetImage(Image.Text("●", 0.4, 0.4, 0.4));
        }
    }
}
Plymouth.SetRefreshFunction(pulse_callback);

fun display_normal_callback() {
    logo.sprite.SetOpacity(1);
}
Plymouth.SetDisplayNormalFunction(display_normal_callback);
SCRIPT_EOF

    # Point the default theme at ours and rebuild the initramfs so the
    # splash actually shows up at next boot.
    case "$DISTRO" in
        arch)
            if command -v plymouth-set-default-theme >/dev/null 2>&1; then
                sudo plymouth-set-default-theme -R sgbu 2>/dev/null || {
                    sudo plymouth-set-default-theme sgbu 2>/dev/null || true
                    command -v mkinitcpio >/dev/null && sudo mkinitcpio -P 2>/dev/null || true
                }
            fi
            if [ -f /etc/mkinitcpio.conf ] && ! grep -q '\bplymouth\b' /etc/mkinitcpio.conf; then
                sudo cp /etc/mkinitcpio.conf "/etc/mkinitcpio.conf.bak.$(date +%s)"
                sudo sed -i 's/\(HOOKS=.*base udev\)/\1 plymouth/' /etc/mkinitcpio.conf
                sudo mkinitcpio -P 2>/dev/null || true
            fi
            ;;
        debian)
            if command -v plymouth-set-default-theme >/dev/null 2>&1; then
                sudo plymouth-set-default-theme -R sgbu 2>/dev/null || true
            else
                sudo update-alternatives --install /usr/share/plymouth/themes/default.plymouth \
                    default.plymouth "$THEME_DIR/sgbu.plymouth" 100 2>/dev/null || true
                sudo update-alternatives --set default.plymouth "$THEME_DIR/sgbu.plymouth" 2>/dev/null || true
            fi
            command -v update-initramfs >/dev/null && sudo update-initramfs -u 2>/dev/null || true
            ;;
        gentoo)
            echo -e "${YELLOW}Gentoo: plymouth theme files installed to $THEME_DIR.${NC}"
            echo -e "${YELLOW}Set it with: plymouth-set-default-theme -R sgbu (needs an initramfs, e.g. dracut/genkernel).${NC}"
            ;;
    esac

    # Make sure the kernel actually boots with a splash (adds 'splash quiet'
    # to GRUB if present; best-effort, backs up first, never fatal).
    if [ -f /etc/default/grub ]; then
        sudo cp /etc/default/grub "/etc/default/grub.bak.$(date +%s)"
        if ! grep -q 'splash' /etc/default/grub; then
            sudo sed -i 's/^\(GRUB_CMDLINE_LINUX_DEFAULT="[^"]*\)"/\1 splash quiet"/' /etc/default/grub
        fi
        if command -v update-grub >/dev/null 2>&1; then
            sudo update-grub 2>/dev/null || true
        elif command -v grub-mkconfig >/dev/null 2>&1; then
            sudo grub-mkconfig -o /boot/grub/grub.cfg 2>/dev/null || true
        fi
    elif [ -d /boot/loader/entries ]; then
        for entry in /boot/loader/entries/*.conf; do
            [ -f "$entry" ] || continue
            grep -q 'splash' "$entry" || {
                sudo cp "$entry" "${entry}.bak.$(date +%s)"
                sudo sed -i '/^options /s/$/ splash quiet/' "$entry"
            }
        done
    else
        echo -e "${YELLOW}!${NC} Couldn't detect GRUB or systemd-boot automatically."
        echo -e "${YELLOW}!${NC} Add 'splash quiet' to your kernel command line manually to see the splash at boot."
    fi

    echo -e "${GREEN}✓${NC} Plymouth splash 'sgbu' installed using $LOGO"
}
setup_plymouth_splash

# -------------------------------
# 7. UINPUT & PERMISSIONS
# -------------------------------
echo -e "${YELLOW}Configuring uinput permissions...${NC}"
sudo modprobe uinput || true

if [ -d /etc/modules-load.d ]; then
    echo "uinput" | sudo tee /etc/modules-load.d/uinput.conf >/dev/null
elif [ -d /etc/conf.d ]; then
    # Gentoo OpenRC
    echo "uinput" | sudo tee /etc/conf.d/modules >/dev/null
fi

sudo tee /etc/udev/rules.d/99-uinput.rules >/dev/null <<EOF
KERNEL=="uinput", MODE="0660", GROUP="input", OPTIONS+="static_node=uinput"
EOF

getent group bluetooth >/dev/null && sudo usermod -aG bluetooth "$USER_NAME" || true
sudo usermod -aG input "$USER_NAME" || true
sudo usermod -aG video "$USER_NAME" || true

sudo udevadm control --reload-rules || true
sudo udevadm trigger || true

# -------------------------------
# 8. CONTROLLER MAPPER (Python)
# -------------------------------
echo -e "${YELLOW}Creating Controller Mapper...${NC}"
sudo tee "$GAMEPAD_PYTHON" >/dev/null << 'EOF'
#!/usr/bin/env python3
'''
created BY marinP/stuffbymax
description: Gamepad to keyboard mapper - supports PS3, PS4, PS5, Xbox 360, Xbox One, Xbox Series X/S
             Renamed from ps3_to_keys.py -> gamepad_to_keys.py (it maps every pad, not just PS3).
License: MIT
version: 0.0.5

NOTE: This no longer depends on the separate "uinput" python package (AUR-only
on Arch). python-evdev ships its own device-emission class, evdev.UInput,
which is all we need to synthesize key events. Only python-evdev is required
now, and it's in the official repos on every supported distro.
'''

import evdev
from evdev import UInput, ecodes as e
import sys
import time

KNOWN_CONTROLLERS = [
    "sony", "playstation", "dualshock", "dualsense", "sixaxis",
    "ps3", "ps4", "ps5", "wireless controller",
    "xbox", "microsoft", "x-box", "xinput", "360 pad",
    "xbox 360", "xbox one", "xbox series",
    "gamepad", "joystick",
]

EXCLUDE_NAMES = [
    "touchpad", "motion", "accelerometer", "gyro",
    "sensor", "rumble", "battery",
]

BTN_MAP_PS3 = {
    304: e.KEY_ENTER, 305: e.KEY_ESC, 307: e.KEY_SPACE, 308: e.KEY_BACKSPACE,
    544: e.KEY_UP, 545: e.KEY_DOWN, 546: e.KEY_LEFT, 547: e.KEY_RIGHT,
    310: e.KEY_TAB, 311: e.KEY_F1, 312: e.KEY_F2, 313: e.KEY_F3,
    314: e.KEY_F4, 315: e.KEY_F5, 316: e.KEY_F6, 317: e.KEY_F7, 318: e.KEY_F8,
}

BTN_MAP_PS4 = {
    304: e.KEY_ENTER, 305: e.KEY_ESC, 307: e.KEY_SPACE, 308: e.KEY_BACKSPACE,
    310: e.KEY_TAB, 311: e.KEY_F1, 312: e.KEY_F2, 313: e.KEY_F3,
    314: e.KEY_F4, 315: e.KEY_F5, 316: e.KEY_F6, 317: e.KEY_F7,
    318: e.KEY_F8, 319: e.KEY_F9,
}

BTN_MAP_PS5 = {
    304: e.KEY_ENTER, 305: e.KEY_ESC, 307: e.KEY_SPACE, 308: e.KEY_BACKSPACE,
    310: e.KEY_TAB, 311: e.KEY_F1, 312: e.KEY_F2, 313: e.KEY_F3,
    314: e.KEY_F4, 315: e.KEY_F5, 316: e.KEY_F6, 317: e.KEY_F7,
    318: e.KEY_F8, 319: e.KEY_F9, 320: e.KEY_F10,
}

BTN_MAP_XBOX360 = {
    304: e.KEY_ENTER, 305: e.KEY_ESC, 307: e.KEY_SPACE, 308: e.KEY_BACKSPACE,
    310: e.KEY_TAB, 311: e.KEY_F1,
    314: e.KEY_F4, 315: e.KEY_F5, 316: e.KEY_F6, 317: e.KEY_F7, 318: e.KEY_F8,
}

BTN_MAP_XBOXONE = {
    304: e.KEY_ENTER, 305: e.KEY_ESC, 307: e.KEY_SPACE, 308: e.KEY_BACKSPACE,
    310: e.KEY_TAB, 311: e.KEY_F1,
    314: e.KEY_F4, 315: e.KEY_F5, 316: e.KEY_F6, 317: e.KEY_F7,
    318: e.KEY_F8, 706: e.KEY_F9,
}

BTN_MAP_XBOXSERIES = {
    304: e.KEY_ENTER, 305: e.KEY_ESC, 307: e.KEY_SPACE, 308: e.KEY_BACKSPACE,
    310: e.KEY_TAB, 311: e.KEY_F1,
    314: e.KEY_F4, 315: e.KEY_F5, 316: e.KEY_F6, 317: e.KEY_F7,
    318: e.KEY_F8, 706: e.KEY_F9, 167: e.KEY_F10,
}

# Default axis threshold for analog-stick menu navigation.
DEFAULT_AXIS_THRESHOLD = 16000

def find_controller():
    devices = [evdev.InputDevice(path) for path in evdev.list_devices()]
    for device in devices:
        name_lower = device.name.lower()
        if any(k in name_lower for k in KNOWN_CONTROLLERS):
            if any(ex in name_lower for ex in EXCLUDE_NAMES):
                print(f"[SGBU] Skipping sub-device: {device.name}")
                continue
            caps = device.capabilities()
            if evdev.ecodes.EV_KEY in caps:
                return device
    for device in devices:
        name_lower = device.name.lower()
        if any(ex in name_lower for ex in EXCLUDE_NAMES):
            continue
        caps = device.capabilities()
        if evdev.ecodes.EV_KEY in caps and evdev.ecodes.EV_ABS in caps:
            keys = caps[evdev.ecodes.EV_KEY]
            if len(keys) >= 8:
                return device
    return None

def detect_controller_type(device):
    name_lower = device.name.lower()
    if "dualsense" in name_lower or "ps5" in name_lower:
        print("[SGBU] Detected: PS5 DualSense")
        return "ps5", BTN_MAP_PS5
    elif "dualshock 4" in name_lower or "ps4" in name_lower or "wireless controller" in name_lower:
        print("[SGBU] Detected: PS4 DualShock 4")
        return "ps4", BTN_MAP_PS4
    elif "ps3" in name_lower or "dualshock 3" in name_lower or "sixaxis" in name_lower:
        print("[SGBU] Detected: PS3 DualShock 3 / Sixaxis")
        return "ps3", BTN_MAP_PS3
    elif "series" in name_lower or "xbox series" in name_lower:
        print("[SGBU] Detected: Xbox Series X/S")
        return "xboxseries", BTN_MAP_XBOXSERIES
    elif "xbox one" in name_lower or "xbone" in name_lower:
        print("[SGBU] Detected: Xbox One")
        return "xboxone", BTN_MAP_XBOXONE
    elif "xbox 360" in name_lower or "360 pad" in name_lower or "xinput" in name_lower:
        print("[SGBU] Detected: Xbox 360")
        return "xbox360", BTN_MAP_XBOX360
    elif "xbox" in name_lower or "microsoft" in name_lower or "x-box" in name_lower:
        print(f"[SGBU] Detected: Xbox (generic) — using Xbox One map")
        return "xboxone", BTN_MAP_XBOXONE
    else:
        print(f"[SGBU] Unknown controller '{device.name}', using PS4 button map")
        return "ps4", BTN_MAP_PS4

stick_state = {"left_x": 0, "left_y": 0}

def handle_analog(ui, code, value, threshold):
    if code == evdev.ecodes.ABS_X:
        stick_state["left_x"] = value
    elif code == evdev.ecodes.ABS_Y:
        stick_state["left_y"] = value
    else:
        return
    lx = stick_state["left_x"]
    ly = stick_state["left_y"]
    if lx < -threshold:
        ui.write(e.EV_KEY, e.KEY_LEFT, 1); ui.write(e.EV_KEY, e.KEY_LEFT, 0); ui.syn()
    elif lx > threshold:
        ui.write(e.EV_KEY, e.KEY_RIGHT, 1); ui.write(e.EV_KEY, e.KEY_RIGHT, 0); ui.syn()
    if ly < -threshold:
        ui.write(e.EV_KEY, e.KEY_UP, 1); ui.write(e.EV_KEY, e.KEY_UP, 0); ui.syn()
    elif ly > threshold:
        ui.write(e.EV_KEY, e.KEY_DOWN, 1); ui.write(e.EV_KEY, e.KEY_DOWN, 0); ui.syn()

def handle_hat(ui, code, value):
    if code == evdev.ecodes.ABS_HAT0Y:
        if value == -1:
            ui.write(e.EV_KEY, e.KEY_UP, 1); ui.write(e.EV_KEY, e.KEY_UP, 0); ui.syn()
        elif value == 1:
            ui.write(e.EV_KEY, e.KEY_DOWN, 1); ui.write(e.EV_KEY, e.KEY_DOWN, 0); ui.syn()
    elif code == evdev.ecodes.ABS_HAT0X:
        if value == -1:
            ui.write(e.EV_KEY, e.KEY_LEFT, 1); ui.write(e.EV_KEY, e.KEY_LEFT, 0); ui.syn()
        elif value == 1:
            ui.write(e.EV_KEY, e.KEY_RIGHT, 1); ui.write(e.EV_KEY, e.KEY_RIGHT, 0); ui.syn()

def main():
    print("[SGBU] gamepad_to_keys.py v0.0.5 starting...")
    print("[SGBU] Supports: PS3 / PS4 / PS5 / Xbox 360 / Xbox One / Xbox Series X|S")
    device = None
    for attempt in range(10):
        device = find_controller()
        if device:
            break
        print(f"[SGBU] No controller found, retrying ({attempt+1}/10)...")
        time.sleep(2)
    if not device:
        print("[SGBU] No controller found after retries. Exiting.")
        sys.exit(1)
    print(f"[SGBU] Using: {device.path} — {device.name}")
    ctrl_type, btn_map = detect_controller_type(device)
    threshold = DEFAULT_AXIS_THRESHOLD
    print(f"[SGBU] Analog navigation threshold: {threshold}")

    # evdev's own UInput class replaces the old separate "uinput" package.
    capabilities = {
        e.EV_KEY: [
            e.KEY_ENTER, e.KEY_ESC, e.KEY_BACKSPACE, e.KEY_SPACE,
            e.KEY_UP, e.KEY_DOWN, e.KEY_LEFT, e.KEY_RIGHT,
            e.KEY_TAB,
            e.KEY_F1, e.KEY_F2, e.KEY_F3, e.KEY_F4,
            e.KEY_F5, e.KEY_F6, e.KEY_F7, e.KEY_F8,
            e.KEY_F9, e.KEY_F10,
        ]
    }
    try:
        ui = UInput(capabilities, name="sgbu-gamepad-to-keys")
    except Exception as ex:
        print(f"[SGBU] Failed to create uinput device: {ex}")
        print("[SGBU] Make sure the uinput kernel module is loaded: sudo modprobe uinput")
        sys.exit(1)

    try:
        device.grab()
        print(f"[SGBU] Controller grabbed ({ctrl_type} mode). Press Ctrl+C to stop.")
        for event in device.read_loop():
            if event.type == evdev.ecodes.EV_KEY:
                key = btn_map.get(event.code)
                if key is not None:
                    ui.write(e.EV_KEY, key, event.value)
                    ui.syn()
            elif event.type == evdev.ecodes.EV_ABS:
                if event.code in (evdev.ecodes.ABS_HAT0X, evdev.ecodes.ABS_HAT0Y):
                    handle_hat(ui, event.code, event.value)
                elif event.code in (evdev.ecodes.ABS_X, evdev.ecodes.ABS_Y):
                    handle_analog(ui, event.code, event.value, threshold)
    except KeyboardInterrupt:
        print("\n[SGBU] Mapper stopped.")
    except Exception as ex:
        print(f"[SGBU] Error: {ex}")
    finally:
        try:
            device.ungrab()
        except Exception:
            pass
        ui.close()

if __name__ == "__main__":
    main()
EOF
sudo chmod +x "$GAMEPAD_PYTHON"

# -------------------------------
# 10. DIAGNOSTIC SCRIPT
# -------------------------------
echo -e "${YELLOW}Creating Diagnostic Script...${NC}"
sudo tee "$DIAGNOSTIC" >/dev/null << 'EOF'
#!/usr/bin/env bash
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
CYAN='\033[0;36m'
NC='\033[0m'

# Detect distro for hints
if command -v pacman >/dev/null 2>&1; then
    DISTRO="arch"
    PKG_HINT="pacman -S vulkan-tools"
elif command -v apt-get >/dev/null 2>&1; then
    DISTRO="debian"
    PKG_HINT="apt-get install vulkan-tools"
elif command -v emerge >/dev/null 2>&1; then
    DISTRO="gentoo"
    PKG_HINT="emerge dev-util/vulkan-tools"
else
    DISTRO="unknown"
    PKG_HINT="your package manager"
fi

echo -e "${CYAN}=============================="
echo -e "  SGBU SYSTEM DIAGNOSTICS"
echo -e "  Distro: $DISTRO"
echo -e "==============================${NC}"

echo -e "\n${CYAN}[Vulkan / GPU]${NC}"
if command -v vulkaninfo >/dev/null; then
    GPU=$(vulkaninfo 2>/dev/null | grep 'deviceName' | head -n1 | awk -F= '{print $2}' | xargs)
    echo -e "${GREEN}✓${NC} Vulkan device: ${GPU:-unknown}"
else
    echo -e "${YELLOW}!${NC} vulkan-tools not installed (run: $PKG_HINT)"
fi
if command -v glxinfo >/dev/null; then
    RENDERER=$(glxinfo 2>/dev/null | grep 'OpenGL renderer' | awk -F: '{print $2}' | xargs)
    echo -e "${GREEN}✓${NC} OpenGL renderer: ${RENDERER:-unknown}"
fi

echo -e "\n${CYAN}[Steam]${NC}"
if command -v steam >/dev/null || [ -x "$HOME/.steam/steam/steam.sh" ]; then
    echo -e "${GREEN}✓${NC} Steam found"
    STEAM_VER=$(steam --version 2>/dev/null | grep -oP '\d+\.\d+' | head -n1 || echo "unknown")
    echo -e "${GREEN}✓${NC} Steam version: $STEAM_VER"
else
    echo -e "${RED}✗${NC} Steam not found"
fi

echo -e "\n${CYAN}[Bluetooth]${NC}"
if command -v bluetoothctl >/dev/null; then
    echo -e "${GREEN}✓${NC} BlueZ installed"
    if systemctl is-active --quiet bluetooth 2>/dev/null; then
        echo -e "${GREEN}✓${NC} Bluetooth service running"
    elif rc-service bluetooth status >/dev/null 2>&1; then
        echo -e "${GREEN}✓${NC} Bluetooth service running (OpenRC)"
    else
        echo -e "${RED}✗${NC} Bluetooth service NOT running"
    fi
else
    echo -e "${RED}✗${NC} BlueZ not found"
fi

echo -e "\n${CYAN}[X Server]${NC}"
command -v Xorg >/dev/null && echo -e "${GREEN}✓${NC} Xorg installed" || echo -e "${RED}✗${NC} Xorg missing"

echo -e "\n${CYAN}[RetroArch]${NC}"
command -v retroarch >/dev/null && echo -e "${GREEN}✓${NC} RetroArch installed" || echo -e "${RED}✗${NC} RetroArch missing"
if [ -f "$HOME/.config/retroarch/retroarch.cfg" ]; then
    echo -e "${GREEN}✓${NC} retroarch.cfg present at ~/.config/retroarch/retroarch.cfg"
else
    echo -e "${YELLOW}!${NC} No retroarch.cfg found (bundled config was not deployed)"
fi

echo -e "\n${CYAN}[AntiMicroX]${NC}"
command -v antimicrox >/dev/null && echo -e "${GREEN}✓${NC} AntiMicroX installed" || echo -e "${RED}✗${NC} AntiMicroX missing"
AMGP_COUNT=$(find "$HOME/.config/antimicrox" -maxdepth 1 -type f \( -iname "*.amgp" -o -iname "*.gamecontroller.amgp" \) 2>/dev/null | wc -l)
if [ "$AMGP_COUNT" -gt 0 ]; then
    echo -e "${GREEN}✓${NC} $AMGP_COUNT AntiMicroX profile(s) found in ~/.config/antimicrox"
else
    echo -e "${YELLOW}!${NC} No AntiMicroX profile found (bundled config was not deployed)"
fi

echo -e "\n${CYAN}[Gamepad Mapper]${NC}"
if [ -x /usr/local/bin/gamepad_to_keys.py ]; then
    echo -e "${GREEN}✓${NC} gamepad_to_keys.py installed"
else
    echo -e "${RED}✗${NC} gamepad_to_keys.py missing"
fi
if python3 -c "import evdev" >/dev/null 2>&1; then
    echo -e "${GREEN}✓${NC} python-evdev importable (provides both device reading AND evdev.UInput for writing - no separate uinput package needed)"
else
    echo -e "${RED}✗${NC} python-evdev not importable"
fi
echo -e "\n${CYAN}[Input Devices]${NC}"
if ls /dev/input/event* >/dev/null 2>&1; then
    COUNT=$(ls /dev/input/event* | wc -l)
    echo -e "${GREEN}✓${NC} $COUNT input device(s) detected"
else
    echo -e "${RED}✗${NC} No input devices found"
fi

echo -e "\n${CYAN}[Init System]${NC}"
if command -v systemctl >/dev/null && systemctl --version >/dev/null 2>&1; then
    echo -e "${GREEN}✓${NC} systemd detected"
elif command -v rc-service >/dev/null; then
    echo -e "${GREEN}✓${NC} OpenRC detected"
else
    echo -e "${YELLOW}!${NC} Init system not identified"
fi

echo -e "\n${CYAN}Done.${NC}"
EOF
sudo chmod +x "$DIAGNOSTIC"

# -------------------------------
# 11. INIT SYSTEM DETECTION (the login service itself was enabled in step 3B)
# -------------------------------
use_systemd=false
use_openrc=false
if command -v systemctl >/dev/null 2>&1 && systemctl --version >/dev/null 2>&1; then
    use_systemd=true
elif command -v rc-service >/dev/null 2>&1; then
    use_openrc=true
fi

# -------------------------------
# 12. BLUETOOTH SERVICE
# -------------------------------
echo -e "${YELLOW}Configuring Bluetooth service...${NC}"

if $use_systemd; then
    sudo systemctl enable bluetooth.service 2>/dev/null || true
    sudo systemctl start bluetooth.service 2>/dev/null || true
elif $use_openrc; then
    sudo rc-update add bluetooth default 2>/dev/null || true
    sudo rc-service bluetooth start 2>/dev/null || true
fi

command -v rfkill >/dev/null && sudo rfkill unblock bluetooth 2>/dev/null || true

if command -v bluetoothctl >/dev/null; then
    printf 'power on\nagent on\ndefault-agent\n' | sudo bluetoothctl || true
fi

# -------------------------------
# 13. PS4 CONTROLLER BLUETOOTH FIX (ARCH ONLY)
# -------------------------------
run_ps4_fix() {
    local PS4_FIX="$SCRIPT_DIR/ps4-fix.sh"

    if [ "$DISTRO" != "arch" ]; then
        echo -e "${YELLOW}!${NC} ps4-fix.sh only supports Arch Linux (it calls pacman directly) — skipping on $DISTRO."
        return
    fi

    if [ ! -f "$PS4_FIX" ]; then
        echo -e "${YELLOW}!${NC} ps4-fix.sh not found next to this script ($SCRIPT_DIR) — skipping. Make sure you cloned the full repo."
        return
    fi

    echo ""
    echo -e "${CYAN}================================================"
    echo -e "   PS4 CONTROLLER BLUETOOTH FIX"
    echo -e "================================================${NC}"
    echo "This reloads the hid_sony kernel module and walks you through"
    echo "pairing a DualShock 4 over Bluetooth (fixes touchpad/button issues)."
    read -r -p "Run ps4-fix.sh now? [y/N]: " PS4_FIX_CONFIRM
    if [[ "${PS4_FIX_CONFIRM,,}" == "y" ]]; then
        echo -e "${YELLOW}Running ps4-fix.sh...${NC}"
        bash "$PS4_FIX" || echo -e "${YELLOW}ps4-fix.sh exited with an error — continuing installer...${NC}"
    else
        echo -e "${YELLOW}Skipping PS4 controller Bluetooth fix. You can run it later with: bash $PS4_FIX${NC}"
    fi
}
run_ps4_fix

# -------------------------------
# 15. RETROARCH CORES
# -------------------------------
if [ "$SKIP_CORES" = "yes" ]; then
    echo -e "${YELLOW}RetroArch cores: skipped (use RetroArch > Online Updater > Core Downloader later).${NC}"
else
    echo -e "${YELLOW}Downloading RetroArch cores...${NC}"
    mkdir -p "$HOME/.config/retroarch/cores"
    if command -v wget >/dev/null; then
        cd "$HOME/.config/retroarch/cores/"
        wget -q -r -np -nd -R "index.html*" -A "*.zip" \
            https://buildbot.libretro.com/nightly/linux/x86_64/latest/ 2>/dev/null || true
        for z in *.zip; do [ -f "$z" ] && unzip -o "$z" && rm "$z"; done
        cd - >/dev/null
    fi
fi

# -------------------------------
# DONE
# -------------------------------
echo -e "\n${CYAN}================================================"
echo -e "   INSTALLATION COMPLETE"
echo -e "   Distro: $DISTRO"
echo -e "================================================${NC}"
echo -e "${GREEN}✓${NC} Login:       PS3-style GTK3 login manager (sgbu-dm / sgbu-greeter), session: sgbu-session"
echo -e "${GREEN}✓${NC} Gamepad mapper: $GAMEPAD_PYTHON (evdev only, no AUR uinput package needed)"
echo -e "${GREEN}✓${NC} XMB shell:   $XMB_SHELL"
echo -e "${GREEN}✓${NC} Steam:       installed (GamepadUI enabled)"
echo -e "${GREEN}✓${NC} Vulkan:      choice applied (option $VULKAN_CHOICE)"
echo -e "${GREEN}✓${NC} Bluetooth:   enabled & started"
if [ "$SKIP_CORES" = "yes" ]; then
    echo -e "${YELLOW}!${NC} RetroArch cores: skipped (install later via Online Updater)"
else
    echo -e "${GREEN}✓${NC} RetroArch cores: downloaded"
fi
if [ -f "$SCRIPT_DIR/sgbu_logo.png" ]; then
    echo -e "${GREEN}✓${NC} Plymouth boot splash: installed from sgbu_logo.png (reboot to see it)"
else
    echo -e "${YELLOW}!${NC} Plymouth boot splash: skipped (no sgbu_logo.png found next to the script)"
fi
if [ -d "$CONF_DIR" ]; then
    echo -e "${GREEN}✓${NC} Bundled configs: deployed from $CONF_DIR"
else
    echo -e "${YELLOW}!${NC} Bundled configs: skipped (no ./conf folder found — clone the full repo)"
fi
echo ""
echo -e "${YELLOW}IMPORTANT:${NC} You must REBOOT for group permissions to apply."
echo "On next boot the SGBU login screen starts automatically. Edit /etc/sgbu/login.conf to hide users, set the colour or enable autologin."

if [ "$DISTRO" = "gentoo" ]; then
    echo ""
    echo -e "${YELLOW}Gentoo notes:${NC}"
    echo "  - Check USE flags for mesa/vulkan in /etc/portage/package.use/"
    echo "  - OpenRC: sgbu-login was added to the default runlevel; make sure the xdm service is not also enabled"
    echo "  - Only dev-python/evdev is required for gamepad mapping now (evdev.UInput"
    echo "    handles event injection, no separate uinput package needed)."
fi

if [ "$DISTRO" = "debian" ]; then
    echo ""
    echo -e "${YELLOW}Debian/Ubuntu notes:${NC}"
    echo "  - For NVIDIA: you may need linux-headers and dkms installed first"
    echo "  - Steam may prompt for licence acceptance on first launch"
    echo "  - If steam-installer is unavailable, try: sudo apt-get install steam"
fi

echo ""
read -r -p "Press Enter to finish..."