#!/bin/bash
# Arch packages are managed separately. Never sync repositories or submit
# package transactions here, even when a dependency is missing.
set -e

usage() {
    echo "Usage: scripts/install-arch.sh [--check] [--yes]"
    echo "  --check  Validate local dependencies only. No package install, build, sudo or setup."
    echo "  --yes    Automatically authorize installing missing packages via pacman -Syu --needed."
    echo "  Default  Validate (installing missing packages after authorization), build, sudo make install, then set up this user."
}

fail() {
    echo "install-arch.sh: $*" >&2
    exit 1
}

dependency_error() {
    echo "install-arch.sh: $*" >&2
    echo "No packages changed. Review dependencies separately as part of coherent Arch system maintenance." >&2
    echo "Avoid partial upgrades. Verify Xorg input and rerun scripts/install-arch.sh --check." >&2
    exit 1
}

CHECK_ONLY=false
ASSUME_YES=false
case "$#:${1-}" in
    1:--help|1:-h) usage; exit 0 ;;
    1:--check) CHECK_ONLY=true ;;
    1:--yes) ASSUME_YES=true ;;
    0:) ;;
    *) usage >&2; exit 2 ;;
esac

if [ "$(id -u)" -eq 0 ]; then
    fail "run as your normal user. Only make install needs sudo."
fi
cd "$(dirname "$0")/.."
[ -f Makefile ] || fail "no Makefile in the project root."
command -v pacman >/dev/null || fail "pacman not found. This script requires Arch Linux."

echo "==> Checking installed Arch dependencies (local queries only)"
# This helper builds the full desktop, including the six device apps/trays.
# Use the actual toolchain dependencies instead of requiring all of base-devel.
required=(
    gcc make pkgconf libx11 imlib2 libxft fontconfig pam libxrandr libxss
    dbus glib2 sqlite shared-mime-info xdg-utils libpipewire pipewire librsvg pango ttf-dejavu
    plymouth polkit
    xorg-server xorg-server-common xf86-input-libinput libinput
)
# Deptest prints unsatisfied targets with status 127. Treat database and
# execution errors separately, including during optional feature detection.
missing_packages() {
    local missing status
    if missing=$(pacman -T "$@"); then
        [ -z "$missing" ] || dependency_error "unexpected dependency query output: $missing"
    else
        status=$?
        if [ "$status" -ne 127 ] || [ -z "$missing" ]; then
            dependency_error "pacman dependency query failed (exit $status). Check the local database."
        fi
        echo "${missing//$'\n'/ }"
    fi
}

has_polkit_agent() {
    for agent in \
        /usr/lib/polkit-gnome/polkit-gnome-authentication-agent-1 \
        /usr/libexec/polkit-gnome-authentication-agent-1 \
        /usr/lib/polkit-kde-authentication-agent-1 \
        /usr/lib/xfce-polkit/xfce-polkit \
        /usr/bin/lxpolkit \
        /usr/lib/mate-polkit/polkit-mate-authentication-agent-1 \
        /usr/bin/lxqt-policykit-agent; do
        if [ -x "$agent" ]; then return 0; fi
    done
    return 1
}

missing=$(missing_packages "${required[@]}")
if ! has_polkit_agent && ! "$CHECK_ONLY"; then
    # Only include polkit-gnome in auto-install when no agent is installed and
    # pacman reports it missing. (Keep --check output focused on required=().)
    pk_missing=$(missing_packages polkit-gnome || true)
    [ -z "$pk_missing" ] || missing="${missing:+$missing }polkit-gnome"
fi

if [ -n "$missing" ]; then
    if "$CHECK_ONLY"; then
        dependency_error "missing required packages: $missing"
    fi
    echo "==> Missing required Arch packages: $missing"
    echo "    To avoid partial Arch Linux upgrades, KohikoDE will run:"
    echo "      sudo pacman -Syu --needed $missing"
    echo "    Already-installed packages will not be reinstalled."
    if ! "$ASSUME_YES"; then
        if [ ! -t 0 ]; then
            dependency_error "missing required packages: $missing (rerun interactively or pass --yes to authorize installation)"
        fi
        printf "Proceed with installing missing dependencies? [y/N] "
        read -r reply || reply=""
        case "$reply" in
            y|Y|yes|YES) ;;
            *) dependency_error "installation cancelled by user. Missing packages: $missing" ;;
        esac
    fi
    read -r -a missing_arr <<< "$missing"
    sudo pacman -Syu --needed "${missing_arr[@]}" ||
        dependency_error "pacman failed to install missing dependencies: $missing"
    missing=$(missing_packages "${required[@]}")
    [ -z "$missing" ] || dependency_error "missing required packages after install: $missing"
fi

installed_version() {
    local line
    line=$(pacman -Q "$1") || dependency_error "cannot query installed $1."
    [[ $line == "$1 "* && ${line#* } =~ ^[^[:space:]]+$ ]] ||
        dependency_error "invalid version response for $1: $line"
    echo "${line#* }"
}

server=$(installed_version xorg-server)
common=$(installed_version xorg-server-common)
driver=$(installed_version xf86-input-libinput)
echo "    xorg-server $server, xorg-server-common $common, xf86-input-libinput $driver"

# The 26.1.0-1 package advertised XInput 24.4 but its loader requires
# 26.0. Check the known incompatible Arch builds in both directions even
# when the split packages match. See docs/INSTALLATION-INCIDENT.md.
case "$server:$driver" in
    26.1.*:1.5.0-1|21.1.*:1.5.0-2)
        dependency_error "XInput ABI mismatch between xorg-server $server and xf86-input-libinput $driver (24 vs 26)."
        ;;
esac
[ "$server" = "$common" ] ||
    dependency_error "split Xorg installation: xorg-server $server and xorg-server-common $common differ."

# Check declared dependencies/conflicts and presence of Xorg package files.
pacman -Dk || dependency_error "pacman found an inconsistent local package database."
pacman -Qk xorg-server xorg-server-common xf86-input-libinput libinput ||
    dependency_error "cannot verify the installed Xorg and input files."

for tool in g++ make pkg-config nproc sudo; do
    command -v "$tool" >/dev/null || dependency_error "missing command: $tool"
done
pkg-config --print-errors --exists x11 imlib2 xft fontconfig xrandr xscrnsaver \
    gio-unix-2.0 sqlite3 dbus-1 libpipewire-0.3 librsvg-2.0 cairo-xlib pangocairo ||
    dependency_error "pkg-config cannot find the build modules listed above."

if ! command -v flameshot >/dev/null; then
    echo "    Optional flameshot unavailable. The default screenshot shortcut needs it."
fi
if ! has_polkit_agent; then
    echo "    Optional Polkit authentication agent not found (e.g. polkit-gnome). Install one for graphical Settings authorization."
fi
bluetooth_setup=false
missing=$(missing_packages bluez bluez-tools)
if [ -z "$missing" ] && command -v bt-agent >/dev/null && command -v systemctl >/dev/null; then
    bluetooth_setup=true
else
    echo "    Optional Bluetooth setup needs bluez, bluez-tools (bt-agent) and systemctl. Leaving user agents alone."
fi

echo "==> Local dependency checks passed. Physical input has not been tested."
if "$CHECK_ONLY"; then exit 0; fi

echo "==> Building KohikoDE"
make -j"$(nproc)" all

echo "==> Installing binaries (sudo make install)"
sudo make install

CONFIG_DIR="$HOME/.config/kohiko"
CONFIG_FILE="$CONFIG_DIR/kohiko.conf"
IS_FRESH_CONFIG=false

if [ ! -f "$CONFIG_FILE" ]; then
    IS_FRESH_CONFIG=true
    echo "==> Installing default config to $CONFIG_FILE"
    mkdir -p "$CONFIG_DIR"
    cp config/default.conf "$CONFIG_FILE"
else
    echo "==> $CONFIG_FILE already exists - leaving it alone"
fi

# --- Default Boot Splash activation (fresh supported installs only) ----------
# Upgrades and existing installations ALWAYS preserve the user's boot splash
# choice (never re-enable if disabled, never overwrite custom themes).
# Unsupported configs or helper failures leave visible boot logs untouched and
# never abort the desktop installation.
BOOTSPLASH_HELPER="${KOHIKO_BOOTSPLASH_HELPER:-/usr/local/libexec/kohiko/kohiko-bootsplash-helper}"
BOOTSPLASH_THEME_DIR="${KOHIKO_BOOTSPLASH_THEME_DIR:-/usr/local/share/kohiko/boot-splash/themes/kohiko}"
if [ -x "$BOOTSPLASH_HELPER" ] && [ -d "$BOOTSPLASH_THEME_DIR" ]; then
    bs_status=$("$BOOTSPLASH_HELPER" status 2>/dev/null || true)
    bs_val() { printf '%s\n' "$bs_status" | sed -n "s/^$1=//p"; }
    bs_supported=$(bs_val supported)
    bs_configured=$(bs_val configured)
    bs_enabled=$(bs_val enabled)
    bs_user_disabled=$(bs_val user_disabled)
    bs_partial=$(bs_val partially_configured)
    bs_reason=$(bs_val reason)

    if [ "$bs_enabled" = "yes" ]; then
        echo "==> Boot splash is already enabled - preserving existing active theme"
    elif [ "$bs_user_disabled" = "yes" ]; then
        echo "==> Boot splash was previously disabled by user - preserving preference"
    elif [ "$bs_partial" = "yes" ]; then
        echo "==> Incomplete boot splash configuration detected: ${bs_reason:-repair required}"
        echo "    Open Settings -> Startup -> Boot Splash and click 'Repair boot splash' to complete setup."
    elif [ "$IS_FRESH_CONFIG" != "true" ]; then
        if grep -Eq '^[[:space:]]*bootsplash\.enabled[[:space:]]*=[[:space:]]*false' "$CONFIG_FILE" 2>/dev/null; then
            echo "==> Existing config has bootsplash.enabled=false - preserving preference"
        else
            echo "==> Existing installation detected - leaving boot configuration unchanged"
            echo "    Configure boot splash anytime in Settings -> Startup -> Boot Splash."
        fi
    elif [ "$bs_configured" = "yes" ]; then
        echo "==> Existing boot splash state found - leaving boot configuration unchanged"
    elif [ "$bs_supported" != "yes" ]; then
        echo "==> Skipping default boot splash activation: ${bs_reason:-unsupported boot configuration}"
        echo "    Visible boot logs are preserved. KohikoDE installation continues normally."
    else
        echo "==> Default KohikoDE Boot Splash (fresh supported installation)"
        "$BOOTSPLASH_HELPER" plan --theme-id kohiko 2>/dev/null || true
        if sudo "$BOOTSPLASH_HELPER" apply --theme-dir "$BOOTSPLASH_THEME_DIR" --theme-id kohiko; then
            bs_after=$("$BOOTSPLASH_HELPER" status 2>/dev/null || true)
            if printf '%s\n' "$bs_after" | grep -qx 'enabled=yes'; then
                if grep -Eq '^bootsplash\.enabled=' "$CONFIG_FILE" 2>/dev/null; then
                    sed -i 's/^bootsplash\.enabled=.*/bootsplash.enabled=true/' "$CONFIG_FILE"
                else
                    printf '\nbootsplash.enabled=true\n' >> "$CONFIG_FILE"
                fi
                echo "==> Default boot splash activated (reboot required to see it)"
            else
                echo "==> Boot splash helper exited cleanly, but status did not confirm activation"
            fi
        else
            echo "==> Boot splash activation skipped or failed (previous boot configuration preserved)."
            echo "    KohikoDE installation continues normally."
        fi
    fi
fi

XINITRC="$HOME/.xinitrc"

if [ ! -f "$XINITRC" ]; then
    echo "==> No ~/.xinitrc - creating one that starts Kohiko (for plain startx, no display manager)"
    echo "exec /usr/local/bin/kohiko-session" > "$XINITRC"
elif grep -q "kohiko-session" "$XINITRC"; then
    echo "==> ~/.xinitrc already starts kohiko-session - leaving it alone"
elif grep -q "kohiko" "$XINITRC"; then
    # Specifically "exec kohiko" or "exec /usr/local/bin/kohiko" with no
    # -session - a real, easy-to-miss gap: it still starts Kohiko, but
    # silently loses kohiko-session's crash-restart supervision. Worth
    # a loud warning rather than the old blanket "already mentions
    # kohiko, leave it alone", which used to match this case too and
    # say nothing further.
    echo "==> ~/.xinitrc starts kohiko directly, not through kohiko-session - leaving it alone,"
    echo "    but this means a crash ends your whole X session instead of being restarted."
    echo "    Change its 'exec kohiko' (or 'exec /usr/local/bin/kohiko') line to:"
    echo "        exec kohiko-session"
    echo "    to get that back."
else
    echo "==> ~/.xinitrc already exists and doesn't mention kohiko - leaving it alone."
    echo "    If you use 'startx' (no display manager), add this line to it yourself:"
    echo "        exec /usr/local/bin/kohiko-session"
fi

# --- Bluetooth: suppress blueman-applet's competing UI, enable bt-agent ----
#
# kohiko-bluetooth is meant to be the only Bluetooth UI - see
# CHANGELOG.md's "Blueman" entries for the investigation that found
# blueman-applet running at all (not just its notifications) is what
# caused a competing tray icon/popups, and why the fix is suppressing
# blueman-applet's own autostart rather than trying to configure it
# into a state its own developers explicitly didn't support (its
# pairing-agent plugin is hard-coupled to its tray icon plugin).
#
# Both steps below are deliberately done here, as the actual logged-in
# user (this whole script refuses to run as root - see the top), never
# from `sudo make install` or any other root-context package-install
# step: creating a *user's own* ~/.config/autostart override is
# inherently per-user, and `systemctl --user` only ever makes sense
# inside a real user's own systemd session, which a privileged
# installer process may not have any connection to at all.

BLUEMAN_OVERRIDE_DIR="$HOME/.config/autostart"
BLUEMAN_OVERRIDE="$BLUEMAN_OVERRIDE_DIR/blueman.desktop"
BLUEMAN_OVERRIDE_MARKER="# Installed by kohiko's install-arch.sh - see CHANGELOG.md's \"Blueman\" entries"

if ! "$bluetooth_setup"; then
    echo "==> Skipping Bluetooth setup"
elif command -v blueman-applet >/dev/null 2>&1; then
    if [ ! -f "$BLUEMAN_OVERRIDE" ] || grep -qF "$BLUEMAN_OVERRIDE_MARKER" "$BLUEMAN_OVERRIDE" 2>/dev/null; then
        echo "==> Suppressing blueman-applet's autostart (kohiko-bluetooth is the intended Bluetooth UI)"
        mkdir -p "$BLUEMAN_OVERRIDE_DIR"
        # Standard XDG autostart override: a user-level entry with the
        # same filename as /etc/xdg/autostart/blueman.desktop takes
        # precedence for this user, and Hidden=true means "treat this
        # as though it doesn't exist" (see DesktopEntry.cpp's own
        # ShouldAutostart()) - never touches the system copy Blueman's
        # own package owns, so a pacman upgrade of blueman can't
        # restore anything here. blueman-manager and friends are
        # untouched and still run fine if launched manually.
        cat > "$BLUEMAN_OVERRIDE" <<EOF
$BLUEMAN_OVERRIDE_MARKER
[Desktop Entry]
Type=Application
Name=Bluetooth Manager
Exec=blueman-applet
Hidden=true
EOF
    else
        echo "==> $BLUEMAN_OVERRIDE already exists and wasn't created by this script - leaving it alone."
        echo "    To suppress blueman-applet's tray icon/notifications yourself, add Hidden=true to it."
    fi
else
    echo "==> blueman-applet not installed - nothing to suppress"
fi

if "$bluetooth_setup"; then
    echo "==> Enabling kohiko-bt-agent.service (headless BlueZ pairing agent) for $USER"
    enable_err=$(mktemp)
    if systemctl --user enable --now kohiko-bt-agent.service 2>"$enable_err"; then
        :
    else
        echo "    Could not enable kohiko-bt-agent.service in your current session:"
        sed 's/^/    /' "$enable_err"
        echo "    This is expected if you're running this script outside a real login"
        echo "    session (e.g. over a plain SSH connection with no systemd --user"
        echo "    instance). Run this once you're logged into a real session instead:"
        echo "        systemctl --user enable --now kohiko-bt-agent.service"
    fi
    rm -f "$enable_err"
fi

echo
echo "==> Done. Pick \"Kohiko\" from your display manager's session list at login,"
echo "    or run 'startx' if you're using ~/.xinitrc directly."
echo "    Once you're in: Super+D opens the launcher, and \"Kohiko Settings\" is"
echo "    in there too - or run 'kohiko-settings' directly."
