#!/bin/bash
# Only mocks can run as pacman, make, sudo or systemctl, even on a real
# Arch desktop. Never use the caller's project or home as an install target.
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
sandbox=$(mktemp -d)
trap 'rm -rf "$sandbox"' EXIT
bin=$sandbox/bin
repo=$sandbox/repo
log=$sandbox/log
out=$sandbox/out
mkdir -p "$bin" "$repo/scripts" "$repo/config"
cp "$root/scripts/"{install,uninstall}-arch.sh "$repo/scripts/"
touch "$repo/Makefile"
echo defaults > "$repo/config/default.conf"
for util in dirname grep mkdir cp cat nproc mktemp rm sed touch; do
    ln -s "$(command -v "$util")" "$bin/$util"
done

cat > "$bin/mock" <<'MOCK'
#!/bin/bash
set -eu
tool=${0##*/}
echo "$tool $*" >> "$LOG"
case $tool in
    id) echo 1000 ;;
    pacman)
        case $* in
            '-T polkit-gnome')
                if [[ $CASE == auto_install || $CASE == auto_install_decline || $CASE == auto_install_fail ]]; then
                    if [[ ! -f $SANDBOX/installed_deps ]]; then
                        echo polkit-gnome
                        exit 127
                    fi
                fi ;;
            '-T bluez bluez-tools')
                if [[ $CASE == optional_error ]]; then exit 1; fi
                if [[ $CASE == optional ]]; then echo bluez-tools; exit 127; fi ;;
            '-T '*)
                for pkg in glib2 sqlite shared-mime-info xdg-utils gcc make pkgconf libx11 pam plymouth polkit xorg-server xorg-server-common xf86-input-libinput libinput; do
                    [[ " $* " == *" $pkg "* ]] || exit 2
                done
                case $CASE in
                    missing) printf 'pam\nxf86-input-libinput\n'; exit 127 ;;
                    auto_install|auto_install_decline|auto_install_fail)
                        if [[ ! -f $SANDBOX/installed_deps ]]; then
                            printf 'plymouth\npolkit\n'
                            exit 127
                        fi ;;
                    broken) exit 1 ;;
                    empty) exit 127 ;;
                esac ;;
            '-Q xorg-server') echo "xorg-server $SERVER" ;;
            '-Q xorg-server-common')
                case $CASE in
                    unreadable) exit 1 ;;
                    malformed) echo 'xorg-server-common' ;;
                    *) echo "xorg-server-common $COMMON" ;;
                esac ;;
            '-Q xf86-input-libinput') echo "xf86-input-libinput $DRIVER" ;;
            '-Dk') [[ $CASE != conflict ]] ;;
            '-Qk xorg-server xorg-server-common xf86-input-libinput libinput') [[ $CASE != damaged ]] ;;
            '-Syu --needed '*)
                if [[ $CASE == auto_install || $CASE == auto_install_fail ]]; then
                    if [[ $CASE == auto_install_fail ]]; then exit 1; fi
                    echo "SYNCED $*" >> "$LOG"
                    touch "$SANDBOX/installed_deps"
                    exit 0
                fi
                echo "FORBIDDEN pacman $*" >> "$LOG"; exit 91 ;;
            '-S '*)
                # Model a newer sync candidate even with --needed.
                echo "TRANSACTION xorg-server $SERVER -> 26.1.0-1" >> "$LOG"; exit 90 ;;
            *) echo "FORBIDDEN pacman $*" >> "$LOG"; exit 91 ;;
        esac ;;
    pkg-config) [[ $* == *gio-unix-2.0* && $* == *sqlite3* && $CASE != modules ]] ;;
    make) [[ $CASE != build ]] ;;
    sudo)
        if [[ $CASE == uninstall && $* == 'make uninstall' ]]; then exit 0; fi
        if [[ $* == 'pacman -Syu --needed '* ]]; then
            shift
            exec "${0%/*}/pacman" "$@"
        fi
        if [[ $* == *'kohiko-bootsplash-helper apply '* ]]; then
            [[ $CASE == bs_fail ]] && exit 1
            exit 0
        fi
        if [[ $* != 'make install' ]]; then
            echo "FORBIDDEN sudo $*" >> "$LOG"; exit 92
        fi ;;
    systemctl)
        if [[ $CASE == uninstall ]]; then
            [[ $* == '--user disable --now kohiko-bt-agent.service' ]]
        else
            [[ $* == '--user enable --now kohiko-bt-agent.service' ]]
        fi ;;
    *) exit 93 ;;
esac
MOCK
chmod +x "$bin/mock"
for tool in pacman sudo make systemctl id g++ pkg-config blueman-applet bt-agent; do
    ln -s mock "$bin/$tool"
done

fail() {
    echo "FAIL $scenario: $*" >&2
    cat "$out" "$log" >&2
    exit 1
}

run_case() {
    scenario=$1
    local expected=$2 message=$3 rc=0
    shift 3
    home=$sandbox/$scenario
    mkdir -p "$home"
    : > "$log"
    env -i HOME="$home" USER=test PATH="$bin" LOG="$log" SANDBOX="$sandbox" CASE="$scenario" \
        SERVER="${server:-21.1.26-1}" COMMON="${common:-${server:-21.1.26-1}}" DRIVER="${driver:-1.5.0-1}" \
        /bin/bash "$repo/scripts/install-arch.sh" "$@" < /dev/null > "$out" 2>&1 || rc=$?
    if [[ $scenario == auto_install || $scenario == auto_install_fail ]]; then
        if grep -Eq 'TRANSACTION|FORBIDDEN|^pacman -(S($|[^y])|Sy($|[^u])|U|R)' "$log"; then fail "partial package operation"; fi
    else
        if grep -Eq 'TRANSACTION|FORBIDDEN|^pacman -[SUR]' "$log"; then fail "package operation"; fi
    fi
    grep -Fq -- "$message" "$out" || fail "missing diagnostic: $message"
    if [[ $expected == error ]]; then
        (( rc != 0 )) || fail "should have stopped"
    else
        (( rc == 0 )) || fail "exit $rc"
    fi
    if [[ $expected == install ]]; then
        grep -Eq '^make -j[0-9]+ all$' "$log" || fail "no build"
        grep -qx 'sudo make install' "$log" || fail "no install"
    else
        if [[ $scenario != auto_install_fail ]] && grep -Eq '^(sudo|systemctl) ' "$log"; then fail "unexpected setup"; fi
        if [[ $scenario != build ]] && grep -q '^make ' "$log"; then fail "unexpected build"; fi
        [[ -z $(ls -A "$home") ]] || fail "wrote to user home"
    fi
    echo "PASS installer $scenario"
}

# Negative control. Give the *mock* the previous sync operation and confirm
# it detects the transaction even though the server is already installed.
scenario=control
: > "$out"
if LOG="$log" CASE=control SERVER=21.1.26-1 "$bin/pacman" -S --needed --noconfirm xorg-server; then
    fail "mock allowed a sync transaction"
fi
grep -qx 'TRANSACTION xorg-server 21.1.26-1 -> 26.1.0-1' "$log" || fail "missing simulated upgrade"
echo "PASS installer control"

run_case check check 'checks passed' --check
grep -q '^pacman -T ' "$log" || fail "no local check"
run_case unknown error Usage --upgrade
run_case empty_argument error Usage ""
run_case surplus error Usage --check --upgrade
run_case optional_error error 'query failed'
run_case missing error 'pam xf86-input-libinput' --check
rm -f "$sandbox/installed_deps"
run_case auto_install_decline error 'missing required packages'
rm -f "$sandbox/installed_deps"
run_case auto_install_fail error 'pacman failed to install' --yes
rm -f "$sandbox/installed_deps"
run_case auto_install install 'Done.' --yes
grep -Eq '^SYNCED -Syu --needed plymouth polkit( polkit-gnome)?$' "$log" || fail "did not run coherent pacman -Syu --needed"
rm -f "$sandbox/installed_deps"
run_case broken error 'query failed'
run_case empty error 'query failed'
run_case unreadable error 'cannot query'
run_case malformed error 'invalid version'
run_case conflict error 'inconsistent'
run_case damaged error 'cannot verify'
run_case modules error 'pkg-config'
server=26.1.0-1 common=21.1.26-1 run_case incident error 'XInput ABI mismatch'
server=26.1.0-1 run_case matched_packages error 'XInput ABI mismatch' --check
driver=1.5.0-2 run_case reverse error 'XInput ABI mismatch'
server=26.1.0-1 common=21.1.26-1 driver=1.5.0-2 run_case split error 'split Xorg'
server=26.1.0-1 driver=1.5.0-2 run_case rebuilt check 'checks passed' --check
run_case build error 'Building KohikoDE'
run_case optional install 'Leaving user agents alone'
if [[ -e $home/.config/autostart ]] || grep -q '^systemctl ' "$log"; then fail "changed Bluetooth setup"; fi
run_case installed install 'Done.'
grep -qx defaults "$home/.config/kohiko/kohiko.conf" || fail "missing config"
grep -qx 'exec /usr/local/bin/kohiko-session' "$home/.xinitrc" || fail "missing session"
grep -q '^systemctl --user enable' "$log" || fail "agent was skipped"
echo custom > "$home/.config/kohiko/kohiko.conf"
echo existing > "$home/.xinitrc"
run_case installed install 'Done.'
grep -qx custom "$home/.config/kohiko/kohiko.conf" || fail "config replaced"
grep -qx existing "$home/.xinitrc" || fail "session replaced"

# Boot splash activation integration checks using a mocked helper (never touches host /boot).
bs_dir=$sandbox/bs
bs_theme=$bs_dir/theme
bs_helper=$bs_dir/kohiko-bootsplash-helper
mkdir -p "$bs_theme"
cat > "$bs_helper" <<'BSHELPER'
#!/bin/bash
echo "helper $*" >> "$LOG"
case $1 in
    status)
        case $BS_CASE in
            fresh)
                echo "plymouth=yes"; echo "script_plugin=yes"; echo "bootloader=systemd-boot"; echo "initramfs=mkinitcpio"
                echo "supported=yes"; echo "configured=no"; echo "enabled=no"; echo "user_disabled=no"; echo "reason=" ;;
            disabled)
                echo "plymouth=yes"; echo "script_plugin=yes"; echo "bootloader=systemd-boot"; echo "initramfs=mkinitcpio"
                echo "supported=yes"; echo "configured=yes"; echo "enabled=no"; echo "user_disabled=yes"; echo "reason=" ;;
            enabled)
                echo "plymouth=yes"; echo "script_plugin=yes"; echo "bootloader=systemd-boot"; echo "initramfs=mkinitcpio"
                echo "supported=yes"; echo "configured=yes"; echo "enabled=yes"; echo "user_disabled=no"; echo "active_theme_id=custom-theme" ;;
            unsupported)
                echo "plymouth=yes"; echo "script_plugin=yes"; echo "bootloader=unsupported"; echo "initramfs=mkinitcpio"
                echo "supported=no"; echo "configured=no"; echo "enabled=no"; echo "user_disabled=no"; echo "reason=Unsupported bootloader" ;;
        esac ;;
    plan) echo "Boot splash activation plan:" ;;
esac
BSHELPER
chmod +x "$bs_helper"

for bs_case in fresh disabled enabled unsupported; do
    scenario="bs_$bs_case"
    home="$sandbox/$scenario"
    mkdir -p "$home"
    : > "$log"
    env -i HOME="$home" USER=test PATH="$bin" LOG="$log" CASE="$scenario" BS_CASE="$bs_case" \
        KOHIKO_BOOTSPLASH_HELPER="$bs_helper" KOHIKO_BOOTSPLASH_THEME_DIR="$bs_theme" \
        SERVER=21.1.26-1 COMMON=21.1.26-1 DRIVER=1.5.0-1 \
        /bin/bash "$repo/scripts/install-arch.sh" > "$out" 2>&1 || fail "bootsplash case $bs_case failed"
    case $bs_case in
        fresh) grep -q 'bootsplash-helper apply' "$log" || fail "fresh install did not invoke helper apply" ;;
        disabled) grep -Fq 'previously disabled by user' "$out" || fail "did not preserve disabled state" ;;
        enabled) grep -Fq 'preserving existing active theme' "$out" || fail "did not preserve enabled theme" ;;
        unsupported) grep -Fq 'Skipping default boot splash activation' "$out" || fail "did not skip unsupported config" ;;
    esac
    echo "PASS installer bootsplash_$bs_case"
done
home="$sandbox/installed"


scenario=uninstall
: > "$log"
env -i HOME="$home" USER=test PATH="$bin" LOG="$log" CASE=uninstall \
    /bin/bash "$repo/scripts/uninstall-arch.sh" > "$out" 2>&1 || fail "uninstall failed"
if grep -Eq '^pacman |FORBIDDEN' "$log"; then fail "uninstall tried to manage packages"; fi
grep -qx 'sudo make uninstall' "$log" || fail "missing uninstall"
grep -qx custom "$home/.config/kohiko/kohiko.conf" || fail "config removed"
grep -qx existing "$home/.xinitrc" || fail "session removed"
echo "PASS installer uninstall"

# Even a typo changing the install rule into an all recipe must fail here.
# Both invocations are dry runs, with no privileges and a throwaway prefix.
make -C "$root" -Bn DESTDIR="$sandbox/stage" all > "$sandbox/plan"
if grep -Eq '(^|[[:space:]])(install|sudo|pacman)[[:space:]]|/usr/local/bin/kohiko' "$sandbox/plan"; then
    fail "build plan includes an installation or system command"
fi
make -C "$root" -Bn DESTDIR="$sandbox/stage" install > "$sandbox/plan"
grep -Fq "$sandbox/stage/usr/local/bin/kohiko-open" "$sandbox/plan" || fail "missing staged opener"
grep -Fq "$sandbox/stage/usr/local/libexec/kohiko/xdg-open" "$sandbox/plan" || fail "missing private bridge"
echo "PASS installer build separation"

# The previous release copied two files into the selected prefix, with
# no package database ownership. Exercise only the scoped migration.
retire="$root/scripts/retire-legacy-share.sh"
legacy_stage="$sandbox/legacy-stage"
legacy_prefix="$legacy_stage/usr/local"
mkdir -p "$legacy_prefix/bin" "$legacy_prefix/share/applications"
printf '_KOHIKO_SHARE_PREVIEW\n' > "$legacy_prefix/bin/kohiko-share"
printf '[Desktop Entry]\nComment=Choose and preview an X11 screen-sharing source\n' \
    > "$legacy_prefix/share/applications/kohiko-share.desktop"
printf 'keep me\n' > "$legacy_prefix/bin/kohikoctl"
sh "$retire" "$legacy_stage" /usr/local > "$out"
[[ ! -e $legacy_prefix/bin/kohiko-share && ! -e $legacy_prefix/share/applications/kohiko-share.desktop ]] ||
    fail "obsolete release files survived migration"
[[ $(cat "$legacy_prefix/bin/kohikoctl") == 'keep me' ]] || fail "migration changed a current binary"
sh "$retire" "$legacy_stage" /usr/local > "$out" || fail "migration is not repeatable"
echo "PASS installer legacy capture retirement"

printf 'unrelated executable\n' > "$legacy_prefix/bin/kohiko-share"
outside="$sandbox/not-in-stage"
mkdir -p "$outside" "$legacy_stage/opt"
printf 'Comment=Choose and preview an X11 screen-sharing source\n' > "$outside/kohiko-share.desktop"
ln -s "$outside/kohiko-share.desktop" "$legacy_prefix/share/applications/kohiko-share.desktop"
printf '_KOHIKO_SHARE_PREVIEW\n' > "$outside/kohiko-share"
mkdir -p "$legacy_stage/opt/escaped"
ln -s "$outside" "$legacy_stage/opt/escaped/bin"
sh "$retire" "$legacy_stage" /usr/local > "$out" 2>&1
sh "$retire" "$legacy_stage" /opt/escaped >> "$out" 2>&1
[[ -L $legacy_prefix/share/applications/kohiko-share.desktop && -f $outside/kohiko-share.desktop ]] ||
    fail "migration followed an unrecognized symlink"
[[ -f $outside/kohiko-share && $(cat "$legacy_prefix/bin/kohiko-share") == 'unrelated executable' ]] ||
    fail "migration modified an external or unrelated file"
echo "PASS installer legacy capture path isolation"
