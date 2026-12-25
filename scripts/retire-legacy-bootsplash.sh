#!/bin/bash
# Transactional retirement and restoration script for legacy KohikoDE Boot Splash.
# Restores pre-Kohiko bootloader, Plymouth, initramfs, systemd, and profile state
# without uninstalling Plymouth or touching unrelated user configuration.
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: retire-legacy-bootsplash.sh [OPTIONS]

Safely retires a legacy KohikoDE Plymouth Boot Splash configuration and restores
the pre-Kohiko boot configuration transactionally.

Options:
  --dry-run           Show planned actions without modifying any files.
  --root <dir>        Operate on an alternate root directory (for testing).
  --mock-bin <dir>    Prepend mock tool directory (only valid with --root != /).
  --user-home <dir>   User home directory to check for kohiko-startx (repeatable).
  --keep-backups      Keep /var/lib/kohiko/boot-splash-backup after success.
  -h, --help          Show this help message.

This script never uninstalls the plymouth package and never touches
~/.config/kohiko or unrelated bootloader entries.
EOF
}

die() {
    echo "retire-legacy-bootsplash: $*" >&2
    exit 1
}

DRY_RUN=false
ROOT="/"
MOCK_BIN=""
KEEP_BACKUPS=false
USER_HOMES=()

while [ $# -gt 0 ]; do
    case "$1" in
        --dry-run) DRY_RUN=true; shift ;;
        --root) [ $# -ge 2 ] || die "--root requires a directory"; ROOT="$2"; shift 2 ;;
        --mock-bin) [ $# -ge 2 ] || die "--mock-bin requires a directory"; MOCK_BIN="$2"; shift 2 ;;
        --user-home) [ $# -ge 2 ] || die "--user-home requires a directory"; USER_HOMES+=("$2"); shift 2 ;;
        --keep-backups) KEEP_BACKUPS=true; shift ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1" ;;
    esac
done

# Normalize ROOT: empty string means real root "/", otherwise no trailing slash.
if [ "$ROOT" = "/" ] || [ -z "$ROOT" ]; then
    ROOT_PREFIX=""
    IS_REAL_ROOT=true
else
    ROOT="${ROOT%/}"
    [ -d "$ROOT" ] || die "root directory does not exist: $ROOT"
    ROOT_PREFIX="$ROOT"
    IS_REAL_ROOT=false
fi

if [ -n "$MOCK_BIN" ]; then
    if "$IS_REAL_ROOT"; then
        die "--mock-bin is disallowed when operating on the real root /"
    fi
    [ -d "$MOCK_BIN" ] || die "mock-bin directory does not exist: $MOCK_BIN"
fi

if [ "${#USER_HOMES[@]}" -eq 0 ]; then
    if "$IS_REAL_ROOT"; then
        if [ -n "${SUDO_USER:-}" ] && [ "$SUDO_USER" != "root" ]; then
            sudo_home=$(getent passwd "$SUDO_USER" 2>/dev/null | cut -d: -f6 || true)
            if [ -n "$sudo_home" ] && [ -d "$sudo_home" ]; then
                USER_HOMES+=("$sudo_home")
            fi
        fi
        if [ "${#USER_HOMES[@]}" -eq 0 ] && [ -n "${HOME:-}" ] && [ -d "$HOME" ]; then
            USER_HOMES+=("$HOME")
        fi
    fi
fi

rp() {
    # Map an absolute logical path under ROOT_PREFIX.
    local logical="$1"
    printf '%s%s' "$ROOT_PREFIX" "$logical"
}

find_tool() {
    local name="$1"
    if [ -n "$MOCK_BIN" ] && [ -x "$MOCK_BIN/$name" ]; then
        printf '%s' "$MOCK_BIN/$name"
        return 0
    fi
    if ! "$IS_REAL_ROOT"; then
        return 1
    fi
    local dir
    for dir in /usr/bin /usr/sbin /bin /sbin; do
        if [ -x "$dir/$name" ]; then
            printf '%s' "$dir/$name"
            return 0
        fi
    done
    return 1
}

KOHIKO_SYSTEMD_FILES=(
    "/etc/systemd/system/plymouth-quit.service.d/60-kohiko-bootsplash.conf"
    "/etc/systemd/system/plymouth-quit-wait.service.d/60-kohiko-bootsplash.conf"
    "/etc/systemd/system/getty@tty1.service.d/61-kohiko-plymouth-handoff.conf"
    "/etc/systemd/system/kohiko-plymouth-finish.path"
    "/etc/systemd/system/kohiko-plymouth-finish.service"
    "/etc/systemd/system/kohiko-plymouth-fallback.timer"
    "/etc/systemd/system/kohiko-plymouth-fallback.service"
)

KOHIKO_OBSOLETE_FILES=(
    "/usr/local/libexec/kohiko/kohiko-bootsplash-helper"
    "/usr/lib/kohiko/kohiko-bootsplash-helper"
    "/usr/libexec/kohiko/kohiko-bootsplash-helper"
    "/usr/share/polkit-1/actions/org.kohikode.bootsplash.policy"
    "/usr/local/bin/kohiko-startx"
    "/usr/bin/kohiko-startx"
    "/usr/local/share/kohiko/BOOT_SPLASH.md"
    "/usr/share/kohiko/BOOT_SPLASH.md"
)

KOHIKO_OBSOLETE_DIRS=(
    "/usr/local/share/kohiko/boot-splash"
    "/usr/share/kohiko/boot-splash"
)

KOHIKO_THEME_DIRS=(
    "/usr/share/plymouth/themes/kohiko-active"
    "/usr/share/plymouth/themes/kohiko-active.staging"
    "/usr/share/plymouth/themes/kohiko-active.prev"
)

KNOWN_KOHIKO_TOKENS=(
    "quiet"
    "splash"
    "loglevel=3"
    "rd.udev.log_level=3"
    "vt.global_cursor_default=0"
    "systemd.show_status=auto"
    "rd.systemd.show_status=auto"
)

is_kohiko_plymouth_conf() {
    local path="$1"
    [ -f "$path" ] && [ ! -L "$path" ] || return 1
    grep -qE '^# Managed by KohikoDE Boot Splash|^Theme=kohiko-active([[:space:]]|$)' "$path"
}

is_linux_boot_entry() {
    local path="$1"
    [ -f "$path" ] && [ ! -L "$path" ] || return 1
    grep -qE '^[[:space:]]*linux[[:space:]]+' "$path" && grep -qE '^[[:space:]]*initrd[[:space:]]+' "$path"
}

profile_has_kohiko_startx() {
    local path="$1"
    [ -f "$path" ] && [ ! -L "$path" ] || return 1
    grep -qF 'kohiko-startx' "$path"
}

# --- 1. Strict detection -----------------------------------------------------
STATE_FILE=$(rp "/var/lib/kohiko/boot-splash-state.conf")
BACKUP_ROOT=$(rp "/var/lib/kohiko/boot-splash-backup")
LOCK_FILE=$(rp "/var/lib/kohiko/boot-splash.lock")
PLYMOUTH_CONF=$(rp "/etc/plymouth/plymouthd.conf")
MKINIT_CONF=$(rp "/etc/mkinitcpio.conf")
DRACUT_DROPIN=$(rp "/etc/dracut.conf.d/60-kohiko-bootsplash.conf")
GRUB_DEFAULT=$(rp "/etc/default/grub")
HANDOFF_RUN_DIR=$(rp "/run/kohiko-bootsplash")

FOUND_ANY=false
FOUND_BOOT_CONFIG=false

if [ -f "$STATE_FILE" ] && [ ! -L "$STATE_FILE" ]; then
    FOUND_ANY=true
    FOUND_BOOT_CONFIG=true
fi
if [ -d "$BACKUP_ROOT" ] && [ ! -L "$BACKUP_ROOT" ]; then
    FOUND_ANY=true
    FOUND_BOOT_CONFIG=true
fi
for rel in "${KOHIKO_SYSTEMD_FILES[@]}"; do
    p=$(rp "$rel")
    if [ -e "$p" ] || [ -L "$p" ]; then
        FOUND_ANY=true
        FOUND_BOOT_CONFIG=true
    fi
done
if is_kohiko_plymouth_conf "$PLYMOUTH_CONF"; then
    FOUND_ANY=true
    FOUND_BOOT_CONFIG=true
fi
for rel in "${KOHIKO_THEME_DIRS[@]}"; do
    p=$(rp "$rel")
    if [ -e "$p" ] || [ -L "$p" ]; then
        FOUND_ANY=true
        FOUND_BOOT_CONFIG=true
    fi
done
if [ -f "$DRACUT_DROPIN" ] && [ ! -L "$DRACUT_DROPIN" ]; then
    FOUND_ANY=true
    FOUND_BOOT_CONFIG=true
fi
for rel in "${KOHIKO_OBSOLETE_FILES[@]}"; do
    p=$(rp "$rel")
    if [ -f "$p" ] && [ ! -L "$p" ]; then
        FOUND_ANY=true
    fi
done
for rel in "${KOHIKO_OBSOLETE_DIRS[@]}"; do
    p=$(rp "$rel")
    if [ -d "$p" ] && [ ! -L "$p" ]; then
        FOUND_ANY=true
    fi
done
if [ -d "$HANDOFF_RUN_DIR" ] && [ ! -L "$HANDOFF_RUN_DIR" ]; then
    FOUND_ANY=true
fi

PROFILE_TARGETS=()
for home_dir in "${USER_HOMES[@]}"; do
    for name in .bash_profile .zprofile .profile; do
        pf="$home_dir/$name"
        if profile_has_kohiko_startx "$pf"; then
            PROFILE_TARGETS+=("$pf")
            FOUND_ANY=true
        fi
    done
done

if ! "$FOUND_ANY"; then
    echo "No KohikoDE Boot Splash configuration or legacy artifacts found. Nothing to do."
    exit 0
fi

# --- 2. Inspect state file and earliest backup snapshot ----------------------
state_get() {
    local key="$1"
    [ -f "$STATE_FILE" ] || return 0
    sed -n "s/^${key}=//p" "$STATE_FILE" | head -n 1
}

ADDED_MKINIT_STATE=$(state_get "added_mkinitcpio_hook")
ADDED_TOKENS_STATE=$(state_get "added_kernel_tokens")

EARLIEST_BACKUP=""
if [ -d "$BACKUP_ROOT" ] && [ ! -L "$BACKUP_ROOT" ]; then
    while IFS= read -r snap; do
        if [ -f "$snap/manifest.tsv" ] && [ -s "$snap/manifest.tsv" ]; then
            EARLIEST_BACKUP="$snap"
            break
        fi
    done < <(find "$BACKUP_ROOT" -mindepth 1 -maxdepth 1 -type d ! -name 'retire-rollback-*' | sort)
fi

resolve_saved_backup() {
    local snap="$1"
    local saved="$2"
    if [ -n "$saved" ] && [ -f "$saved" ] && [ ! -L "$saved" ]; then
        printf '%s' "$saved"
        return 0
    fi
    if [ -n "$saved" ]; then
        local base="${saved##*/}"
        if [ -n "$base" ] && [ -f "$snap/$base" ] && [ ! -L "$snap/$base" ]; then
            printf '%s' "$snap/$base"
            return 0
        fi
    fi
    return 1
}

# Lookup an entry in EARLIEST_BACKUP/manifest.tsv by logical target suffix.
# Outputs: existed|mode|saved_path
lookup_earliest_manifest() {
    local logical_target="$1"
    [ -n "$EARLIEST_BACKUP" ] || return 1
    local full_target
    full_target=$(rp "$logical_target")
    local line existed mode saved target col3
    while IFS= read -r line || [ -n "$line" ]; do
        [ -n "$line" ] || continue
        IFS=$'\t' read -r existed mode col3 saved target <<< "$line"
        if [ -z "${target:-}" ]; then
            # 4-column legacy format: existed \t mode \t saved \t target
            target="$saved"
            saved="$col3"
        fi
        if [ "$target" = "$full_target" ] || [ "$target" = "$logical_target" ]; then
            local resolved=""
            if [ "$existed" = "1" ]; then
                resolved=$(resolve_saved_backup "$EARLIEST_BACKUP" "$saved" || true)
            fi
            printf '%s|%s|%s' "$existed" "$mode" "$resolved"
            return 0
        fi
    done < "$EARLIEST_BACKUP/manifest.tsv"
    return 1
}

# Helper: check whether an active HOOKS=(...) line contains standalone token.
hooks_has_token() {
    local file="$1"
    local token="$2"
    [ -f "$file" ] || return 1
    local hooks_line
    hooks_line=$(grep -E '^[[:space:]]*HOOKS=\(' "$file" | tail -n 1 || true)
    [ -n "$hooks_line" ] || return 1
    local inner="${hooks_line#*(}"
    inner="${inner%%)*}"
    local item
    for item in $inner; do
        if [ "$item" = "$token" ]; then
            return 0
        fi
    done
    return 1
}

# Decide Plymouth config action: restore:<path>:<mode>, remove, or keep
PLYMOUTH_ACTION="keep"
if "$FOUND_BOOT_CONFIG"; then
    if entry=$(lookup_earliest_manifest "/etc/plymouth/plymouthd.conf"); then
        IFS='|' read -r p_existed p_mode p_saved <<< "$entry"
        if [ "$p_existed" = "1" ] && [ -n "$p_saved" ] && ! is_kohiko_plymouth_conf "$p_saved"; then
            PLYMOUTH_ACTION="restore:$p_saved:${p_mode:-644}"
        elif [ "$p_existed" = "0" ] && is_kohiko_plymouth_conf "$PLYMOUTH_CONF"; then
            PLYMOUTH_ACTION="remove"
        elif is_kohiko_plymouth_conf "$PLYMOUTH_CONF"; then
            PLYMOUTH_ACTION="remove"
        fi
    elif is_kohiko_plymouth_conf "$PLYMOUTH_CONF"; then
        PLYMOUTH_ACTION="remove"
    fi
fi

# Decide whether Kohiko added `plymouth` to mkinitcpio.conf HOOKS.
REMOVE_MKINIT_PLYMOUTH=false
if [ -f "$MKINIT_CONF" ] && [ ! -L "$MKINIT_CONF" ] && hooks_has_token "$MKINIT_CONF" "plymouth"; then
    if [ "$ADDED_MKINIT_STATE" = "true" ]; then
        REMOVE_MKINIT_PLYMOUTH=true
    elif entry=$(lookup_earliest_manifest "/etc/mkinitcpio.conf"); then
        IFS='|' read -r m_existed m_mode m_saved <<< "$entry"
        if [ "$m_existed" = "1" ] && [ -n "$m_saved" ] && ! hooks_has_token "$m_saved" "plymouth"; then
            REMOVE_MKINIT_PLYMOUTH=true
        fi
    fi
fi

# Helper: extract option tokens from a systemd-boot entry or GRUB file.
entry_option_tokens() {
    local file="$1"
    [ -f "$file" ] || return 0
    grep -E '^[[:space:]]*options[[:space:]]+' "$file" | sed -E 's/^[[:space:]]*options[[:space:]]+//' | tr ' ' '\n' | sed '/^$/d'
}

grub_cmdline_tokens() {
    local file="$1"
    [ -f "$file" ] || return 0
    local line
    line=$(grep -E '^[[:space:]]*GRUB_CMDLINE_LINUX_DEFAULT=' "$file" | tail -n 1 || true)
    [ -n "$line" ] || return 0
    line="${line#*=}"
    line="${line#\"}"
    line="${line%\"}"
    line="${line#\'}"
    line="${line%\'}"
    printf '%s\n' $line
}

token_in_list() {
    local needle="$1"
    shift
    local item
    for item in "$@"; do
        [ "$item" = "$needle" ] && return 0
    done
    return 1
}

# Build Kohiko-added kernel token removal list.
TOKENS_TO_REMOVE=()
if [ -n "$ADDED_TOKENS_STATE" ]; then
    IFS=',' read -r -a raw_tokens <<< "$ADDED_TOKENS_STATE"
    for t in "${raw_tokens[@]}"; do
        [ -n "$t" ] || continue
        TOKENS_TO_REMOVE+=("$t")
    done
elif "$FOUND_BOOT_CONFIG"; then
    # Fallback: diff against earliest backup if available.
    if [ -n "$EARLIEST_BACKUP" ]; then
        sample_orig=""
        for entry_dir in /boot/loader/entries /efi/loader/entries /boot/efi/loader/entries; do
            d=$(rp "$entry_dir")
            [ -d "$d" ] || continue
            for f in "$d"/*.conf; do
                [ -f "$f" ] || continue
                logical="${f#"$ROOT_PREFIX"}"
                if be=$(lookup_earliest_manifest "$logical"); then
                    IFS='|' read -r b_ex b_md b_sv <<< "$be"
                    if [ "$b_ex" = "1" ] && [ -n "$b_sv" ]; then
                        sample_orig="$b_sv"
                        break 2
                    fi
                fi
            done
        done
        if [ -n "$sample_orig" ]; then
            orig_tokens=()
            while IFS= read -r ot; do orig_tokens+=("$ot"); done < <(entry_option_tokens "$sample_orig")
            for kt in "${KNOWN_KOHIKO_TOKENS[@]}"; do
                if ! token_in_list "$kt" "${orig_tokens[@]+"${orig_tokens[@]}"}"; then
                    TOKENS_TO_REMOVE+=("$kt")
                fi
            done
        elif be=$(lookup_earliest_manifest "/etc/default/grub"); then
            IFS='|' read -r g_ex g_md g_sv <<< "$be"
            if [ "$g_ex" = "1" ] && [ -n "$g_sv" ]; then
                orig_tokens=()
                while IFS= read -r ot; do orig_tokens+=("$ot"); done < <(grub_cmdline_tokens "$g_sv")
                for kt in "${KNOWN_KOHIKO_TOKENS[@]}"; do
                    if ! token_in_list "$kt" "${orig_tokens[@]+"${orig_tokens[@]}"}"; then
                        TOKENS_TO_REMOVE+=("$kt")
                    fi
                done
            fi
        fi
    fi
    if [ "${#TOKENS_TO_REMOVE[@]}" -eq 0 ]; then
        TOKENS_TO_REMOVE=("splash")
    fi
fi

# Discover systemd-boot Linux entries that would actually change.
strip_tokens_from_string() {
    local input="$1"
    local out=()
    local tok
    for tok in $input; do
        if ! token_in_list "$tok" "${TOKENS_TO_REMOVE[@]+"${TOKENS_TO_REMOVE[@]}"}"; then
            out+=("$tok")
        fi
    done
    local IFS=' '
    printf '%s' "${out[*]:-}"
}

BOOT_ENTRIES_TO_UPDATE=()
if "$FOUND_BOOT_CONFIG" && [ "${#TOKENS_TO_REMOVE[@]}" -gt 0 ]; then
    for entry_dir in /boot/loader/entries /efi/loader/entries /boot/efi/loader/entries; do
        d=$(rp "$entry_dir")
        [ -d "$d" ] || continue
        for f in "$d"/*.conf; do
            is_linux_boot_entry "$f" || continue
            needs_change=false
            while IFS= read -r line; do
                if [[ "$line" =~ ^[[:space:]]*options[[:space:]]+(.*)$ ]]; then
                    orig_opts="${BASH_REMATCH[1]}"
                    new_opts=$(strip_tokens_from_string "$orig_opts")
                    if [ "$new_opts" != "$orig_opts" ]; then
                        needs_change=true
                        break
                    fi
                fi
            done < "$f"
            if "$needs_change"; then
                BOOT_ENTRIES_TO_UPDATE+=("$f")
            fi
        done
    done
fi

GRUB_NEEDS_UPDATE=false
if "$FOUND_BOOT_CONFIG" && [ "${#TOKENS_TO_REMOVE[@]}" -gt 0 ] && [ -f "$GRUB_DEFAULT" ] && [ ! -L "$GRUB_DEFAULT" ]; then
    g_line=$(grep -E '^[[:space:]]*GRUB_CMDLINE_LINUX_DEFAULT=' "$GRUB_DEFAULT" | tail -n 1 || true)
    if [ -n "$g_line" ]; then
        g_val="${g_line#*=}"
        g_val="${g_val#\"}"
        g_val="${g_val%\"}"
        g_val="${g_val#\'}"
        g_val="${g_val%\'}"
        g_new=$(strip_tokens_from_string "$g_val")
        if [ "$g_new" != "$g_val" ]; then
            GRUB_NEEDS_UPDATE=true
        fi
    fi
fi

# Discover mkinitcpio presets dynamically (active/default kernel first).
MKINIT_PRESETS=()
MKINIT_IMAGES=()
ACTIVE_KREL=""
if "$IS_REAL_ROOT"; then
    ACTIVE_KREL=$(uname -r 2>/dev/null || true)
fi
if [ -d "$(rp /etc/mkinitcpio.d)" ] && find_tool mkinitcpio >/dev/null 2>&1; then
    all_presets=()
    for p in "$(rp /etc/mkinitcpio.d)"/*.preset; do
        [ -f "$p" ] && [ ! -L "$p" ] || continue
        all_presets+=("$p")
    done
    # Prioritize preset matching active kernel release first (e.g. linux-zen for *-zen*).
    first_presets=()
    other_presets=()
    for p in "${all_presets[@]+"${all_presets[@]}"}"; do
        pname=$(basename "$p" .preset)
        if [ -n "$ACTIVE_KREL" ] && [ "$pname" != "linux" ] && [[ "$ACTIVE_KREL" == *"${pname#linux-}"* ]]; then
            first_presets+=("$p")
        else
            other_presets+=("$p")
        fi
    done
    # Sort remaining presets deterministically.
    sorted_others=()
    if [ "${#other_presets[@]}" -gt 0 ]; then
        while IFS= read -r sp; do sorted_others+=("$sp"); done < <(printf '%s\n' "${other_presets[@]}" | sort)
    fi
    MKINIT_PRESETS=("${first_presets[@]+"${first_presets[@]}"}" "${sorted_others[@]+"${sorted_others[@]}"}")

    for p in "${MKINIT_PRESETS[@]+"${MKINIT_PRESETS[@]}"}"; do
        for key in default_image fallback_image; do
            raw_img=$(sed -nE "s/^[[:space:]]*${key}=[\"']?([^\"'#[:space:]]+)[\"']?.*/\1/p" "$p" | head -n 1 || true)
            if [ -n "$raw_img" ]; then
                img_path=$(rp "$raw_img")
                if [ -f "$img_path" ] && [ ! -L "$img_path" ]; then
                    MKINIT_IMAGES+=("$img_path")
                fi
            fi
        done
    done
fi

THEME_EXISTS=false
for rel in "${KOHIKO_THEME_DIRS[@]}"; do
    p=$(rp "$rel")
    if [ -e "$p" ] || [ -L "$p" ]; then
        THEME_EXISTS=true
        break
    fi
done

DRACUT_DROPIN_EXISTS=false
if [ -f "$DRACUT_DROPIN" ] && [ ! -L "$DRACUT_DROPIN" ]; then
    DRACUT_DROPIN_EXISTS=true
fi

NEED_MKINIT_REBUILD=false
if [ "${#MKINIT_PRESETS[@]}" -gt 0 ] && { "$REMOVE_MKINIT_PLYMOUTH" || [ "$PLYMOUTH_ACTION" != "keep" ] || "$THEME_EXISTS"; }; then
    NEED_MKINIT_REBUILD=true
fi

NEED_DRACUT_REBUILD=false
if find_tool dracut >/dev/null 2>&1 && { "$DRACUT_DROPIN_EXISTS" || { [ ! -d "$(rp /etc/mkinitcpio.d)" ] && { [ "$PLYMOUTH_ACTION" != "keep" ] || "$THEME_EXISTS"; }; }; }; then
    NEED_DRACUT_REBUILD=true
fi

SYSTEMD_REMOVE_LIST=()
for rel in "${KOHIKO_SYSTEMD_FILES[@]}"; do
    p=$(rp "$rel")
    if [ -e "$p" ] || [ -L "$p" ]; then
        SYSTEMD_REMOVE_LIST+=("$p")
    fi
done

OBSOLETE_REMOVE_FILES=()
for rel in "${KOHIKO_OBSOLETE_FILES[@]}"; do
    p=$(rp "$rel")
    if [ -f "$p" ] && [ ! -L "$p" ]; then
        OBSOLETE_REMOVE_FILES+=("$p")
    fi
done

OBSOLETE_REMOVE_DIRS=()
for rel in "${KOHIKO_OBSOLETE_DIRS[@]}"; do
    p=$(rp "$rel")
    if [ -d "$p" ] && [ ! -L "$p" ]; then
        OBSOLETE_REMOVE_DIRS+=("$p")
    fi
done

print_plan() {
    echo "KohikoDE Boot Splash retirement plan (root=$ROOT):"
    if [ -n "$EARLIEST_BACKUP" ]; then
        echo "  - Earliest backup snapshot: $EARLIEST_BACKUP"
    fi
    echo "  - Plymouth config action: $PLYMOUTH_ACTION"
    echo "  - Remove plymouth hook from mkinitcpio.conf: $REMOVE_MKINIT_PLYMOUTH"
    echo "  - Remove dracut drop-in: $DRACUT_DROPIN_EXISTS"
    echo "  - Remove kohiko-active theme dir(s): $THEME_EXISTS"
    if [ "${#TOKENS_TO_REMOVE[@]}" -gt 0 ]; then
        echo "  - Kernel tokens to remove: ${TOKENS_TO_REMOVE[*]}"
    fi
    for f in "${BOOT_ENTRIES_TO_UPDATE[@]+"${BOOT_ENTRIES_TO_UPDATE[@]}"}"; do
        echo "  - Update systemd-boot entry: $f"
    done
    if "$GRUB_NEEDS_UPDATE"; then
        echo "  - Update GRUB cmdline and regenerate grub.cfg: $GRUB_DEFAULT"
    fi
    if "$NEED_MKINIT_REBUILD"; then
        for p in "${MKINIT_PRESETS[@]+"${MKINIT_PRESETS[@]}"}"; do
            echo "  - Rebuild initramfs preset: $(basename "$p" .preset)"
        done
    fi
    if "$NEED_DRACUT_REBUILD"; then
        echo "  - Rebuild initramfs via dracut --regenerate-all --force"
    fi
    for f in "${SYSTEMD_REMOVE_LIST[@]+"${SYSTEMD_REMOVE_LIST[@]}"}"; do
        echo "  - Remove systemd file: $f"
    done
    for f in "${PROFILE_TARGETS[@]+"${PROFILE_TARGETS[@]}"}"; do
        echo "  - Revert kohiko-startx -> startx in profile: $f"
    done
    for f in "${OBSOLETE_REMOVE_FILES[@]+"${OBSOLETE_REMOVE_FILES[@]}"}"; do
        echo "  - Remove obsolete file: $f"
    done
    for d in "${OBSOLETE_REMOVE_DIRS[@]+"${OBSOLETE_REMOVE_DIRS[@]}"}"; do
        echo "  - Remove obsolete dir: $d"
    done
    echo "  - Note: plymouth package is NOT uninstalled; ~/.config/kohiko is untouched."
}

if "$DRY_RUN"; then
    if "$IS_REAL_ROOT" && [ "$(id -u)" -ne 0 ] && [ -d "$BACKUP_ROOT" ]; then
        echo "Warning: running --dry-run unprivileged; root-only backup manifests under" >&2
        echo "         $BACKUP_ROOT/ cannot be read. For an exact plan run:" >&2
        echo "         sudo $0 --dry-run" >&2
    fi
    print_plan
    echo "Dry run complete. No files were modified."
    exit 0
fi

if "$IS_REAL_ROOT" && [ "$(id -u)" -ne 0 ]; then
    die "must be run as root (use sudo) when modifying /"
fi

# --- 3. Lock, rollback snapshot, and atomic helpers --------------------------
mkdir -p "$(dirname "$LOCK_FILE")"
exec 9>"$LOCK_FILE"
if command -v flock >/dev/null 2>&1; then
    flock -n 9 || die "another KohikoDE boot splash operation is currently running"
fi

STATE_DIR=$(rp "/var/lib/kohiko")
ROLLBACK_DIR="$STATE_DIR/retire-rollback-$(date -u +%Y%m%dT%H%M%SZ)-$$"
ROLLBACK_MANIFEST="$ROLLBACK_DIR/manifest.tsv"
COMMITTED=false
TEMP_FILES=()

# Preflight disk space check when backing up initramfs images.
if "$NEED_MKINIT_REBUILD" && [ "${#MKINIT_IMAGES[@]}" -gt 0 ]; then
    required_kb=0
    for img in "${MKINIT_IMAGES[@]}"; do
        sz=$(stat -c '%s' "$img" 2>/dev/null || echo 0)
        required_kb=$((required_kb + (sz / 1024) + 1024))
    done
    avail_kb=$(df -Pk "$STATE_DIR" 2>/dev/null | awk 'NR==2 {print $4}' || echo 0)
    if [ "$avail_kb" -gt 0 ] && [ "$avail_kb" -lt "$required_kb" ]; then
        die "insufficient disk space in $STATE_DIR for initramfs rollback backups (need ${required_kb}K, have ${avail_kb}K)"
    fi
fi

mkdir -m 0700 -p "$ROLLBACK_DIR"
: > "$ROLLBACK_MANIFEST"

BACKUP_SEQ=0
record_backup() {
    local target="$1"
    local mode=""
    if [ -e "$target" ] && [ ! -L "$target" ]; then
        mode=$(stat -c '%a' "$target")
        local saved="$ROLLBACK_DIR/${BACKUP_SEQ}.bak"
        BACKUP_SEQ=$((BACKUP_SEQ + 1))
        cp -p -- "$target" "$saved"
        printf '1\t%s\t%s\t%s\n' "$mode" "$saved" "$target" >> "$ROLLBACK_MANIFEST"
    elif [ ! -e "$target" ] && [ ! -L "$target" ]; then
        printf '0\t0\t-\t%s\n' "$target" >> "$ROLLBACK_MANIFEST"
    fi
}

atomic_write_file() {
    local target="$1"
    local content="$2"
    local mode="${3:-644}"
    local uid="" gid=""
    if [ -e "$target" ] && [ ! -L "$target" ]; then
        uid=$(stat -c '%u' "$target")
        gid=$(stat -c '%g' "$target")
    fi
    local dir
    dir=$(dirname "$target")
    mkdir -p "$dir"
    local tmp
    tmp=$(mktemp "$dir/.kohiko-retire.XXXXXX")
    TEMP_FILES+=("$tmp")
    printf '%s' "$content" > "$tmp"
    chmod "$mode" "$tmp"
    if [ -n "$uid" ] && [ -n "$gid" ] && [ "$(id -u)" -eq 0 ]; then
        chown "$uid:$gid" "$tmp"
    fi
    mv -f -- "$tmp" "$target"
}

atomic_copy_file() {
    local src="$1"
    local target="$2"
    local mode="${3:-644}"
    local dir
    dir=$(dirname "$target")
    mkdir -p "$dir"
    local tmp
    tmp=$(mktemp "$dir/.kohiko-retire.XXXXXX")
    TEMP_FILES+=("$tmp")
    cp -p -- "$src" "$tmp"
    chmod "$mode" "$tmp"
    mv -f -- "$tmp" "$target"
}

rollback_all() {
    local rc=$?
    trap - EXIT INT TERM
    for tf in "${TEMP_FILES[@]+"${TEMP_FILES[@]}"}"; do
        [ -f "$tf" ] && rm -f -- "$tf" || true
    done
    if ! "$COMMITTED" && [ -f "$ROLLBACK_MANIFEST" ]; then
        echo "retire-legacy-bootsplash: error or signal detected; rolling back all changes..." >&2
        local existed mode saved target
        while IFS=$'\t' read -r existed mode saved target || [ -n "${target:-}" ]; do
            [ -n "${target:-}" ] || continue
            if [ "$existed" = "1" ] && [ -f "$saved" ]; then
                local dir
                dir=$(dirname "$target")
                mkdir -p "$dir" || true
                local tmp="$dir/.kohiko-rollback.$$"
                if cp -p -- "$saved" "$tmp" 2>/dev/null; then
                    chmod "$mode" "$tmp" 2>/dev/null || true
                    mv -f -- "$tmp" "$target" 2>/dev/null || true
                else
                    rm -f -- "$tmp" 2>/dev/null || true
                fi
            elif [ "$existed" = "0" ]; then
                rm -f -- "$target" 2>/dev/null || true
            elif [ "$existed" = "D" ] && [ -d "$saved" ]; then
                mkdir -p "$(dirname "$target")" 2>/dev/null || true
                rm -rf -- "$target" 2>/dev/null || true
                mv -- "$saved" "$target" 2>/dev/null || true
            fi
        done < "$ROLLBACK_MANIFEST"
        rm -rf -- "$ROLLBACK_DIR" 2>/dev/null || true
        echo "retire-legacy-bootsplash: rollback complete; original boot state preserved." >&2
        if [ "$rc" -eq 0 ]; then rc=1; fi
    fi
    exit "$rc"
}
trap rollback_all EXIT INT TERM

# Back up every file and initramfs image before any mutation.
for f in "${BOOT_ENTRIES_TO_UPDATE[@]+"${BOOT_ENTRIES_TO_UPDATE[@]}"}"; do
    record_backup "$f"
done
if "$GRUB_NEEDS_UPDATE"; then
    record_backup "$GRUB_DEFAULT"
    [ -f "$(rp /boot/grub/grub.cfg)" ] && record_backup "$(rp /boot/grub/grub.cfg)"
fi
if [ "$PLYMOUTH_ACTION" != "keep" ]; then
    record_backup "$PLYMOUTH_CONF"
fi
if "$REMOVE_MKINIT_PLYMOUTH"; then
    record_backup "$MKINIT_CONF"
fi
if "$DRACUT_DROPIN_EXISTS"; then
    record_backup "$DRACUT_DROPIN"
fi
if "$NEED_MKINIT_REBUILD"; then
    for img in "${MKINIT_IMAGES[@]+"${MKINIT_IMAGES[@]}"}"; do
        record_backup "$img"
    done
fi
for f in "${SYSTEMD_REMOVE_LIST[@]+"${SYSTEMD_REMOVE_LIST[@]}"}"; do
    record_backup "$f"
done
for f in "${PROFILE_TARGETS[@]+"${PROFILE_TARGETS[@]}"}"; do
    record_backup "$f"
done

run_with_inhibit() {
    local inhibit=""
    if "$IS_REAL_ROOT" && inhibit=$(find_tool systemd-inhibit); then
        "$inhibit" --what=shutdown:sleep --mode=block --who=kohiko-retire --why="Restoring boot configuration" "$@"
    else
        "$@"
    fi
}

# --- 4. Apply restoration steps ----------------------------------------------
print_plan

# 4a. systemd-boot entries
for f in "${BOOT_ENTRIES_TO_UPDATE[@]+"${BOOT_ENTRIES_TO_UPDATE[@]}"}"; do
    mode=$(stat -c '%a' "$f")
    new_content=""
    re_opts='^([[:space:]]*options[[:space:]]+)(.*)$'
    while IFS= read -r line || [ -n "$line" ]; do
        if [[ "$line" =~ $re_opts ]]; then
            prefix="${BASH_REMATCH[1]}"
            orig_opts="${BASH_REMATCH[2]}"
            new_opts=$(strip_tokens_from_string "$orig_opts")
            if [ -n "$new_opts" ]; then
                new_content+="${prefix}${new_opts}"$'\n'
            fi
        else
            new_content+="${line}"$'\n'
        fi
    done < "$f"
    atomic_write_file "$f" "$new_content" "$mode"
done

# 4b. GRUB cmdline + grub-mkconfig
if "$GRUB_NEEDS_UPDATE"; then
    mode=$(stat -c '%a' "$GRUB_DEFAULT")
    new_content=""
    re_grub='^([[:space:]]*GRUB_CMDLINE_LINUX_DEFAULT=)(.*)$'
    while IFS= read -r line || [ -n "$line" ]; do
        if [[ "$line" =~ $re_grub ]]; then
            prefix="${BASH_REMATCH[1]}"
            rhs="${BASH_REMATCH[2]}"
            q_open=""
            q_close=""
            inner="$rhs"
            if [[ "$rhs" == \"*\" ]]; then
                q_open='"'; q_close='"'; inner="${rhs#\"}"; inner="${inner%\"}"
            elif [[ "$rhs" == \'*\' ]]; then
                q_open="'"; q_close="'"; inner="${rhs#\'}"; inner="${inner%\'}"
            fi
            new_inner=$(strip_tokens_from_string "$inner")
            new_content+="${prefix}${q_open}${new_inner}${q_close}"$'\n'
        else
            new_content+="${line}"$'\n'
        fi
    done < "$GRUB_DEFAULT"
    atomic_write_file "$GRUB_DEFAULT" "$new_content" "$mode"
    grub_tool=$(find_tool grub-mkconfig) || die "grub-mkconfig not found"
    grub_cfg=$(rp /boot/grub/grub.cfg)
    mkdir -p "$(dirname "$grub_cfg")"
    run_with_inhibit "$grub_tool" -o "$grub_cfg"
fi

# 4c. Plymouth config
case "$PLYMOUTH_ACTION" in
    restore:*)
        rest="${PLYMOUTH_ACTION#restore:}"
        p_mode="${rest##*:}"
        p_src="${rest%:*}"
        atomic_copy_file "$p_src" "$PLYMOUTH_CONF" "$p_mode"
        ;;
    remove)
        rm -f -- "$PLYMOUTH_CONF"
        ;;
    keep)
        ;;
esac

# 4d. Stage Kohiko theme dir(s) into rollback dir (deleted only after commit).
if "$THEME_EXISTS"; then
    theme_seq=0
    for rel in "${KOHIKO_THEME_DIRS[@]}"; do
        p=$(rp "$rel")
        if [ -e "$p" ] || [ -L "$p" ]; then
            tname=$(basename "$p")
            tsaved="$ROLLBACK_DIR/${tname}.${theme_seq}.dir"
            theme_seq=$((theme_seq + 1))
            if [ -d "$p" ] && [ ! -L "$p" ]; then
                mv -- "$p" "$tsaved"
                printf 'D\t0\t%s\t%s\n' "$tsaved" "$p" >> "$ROLLBACK_MANIFEST"
            else
                rm -rf -- "$p"
            fi
        fi
    done
fi

# 4e. Initramfs hooks & multi-kernel rebuild
if "$REMOVE_MKINIT_PLYMOUTH"; then
    mode=$(stat -c '%a' "$MKINIT_CONF")
    new_content=""
    re_hooks='^([[:space:]]*HOOKS=\()([^)]*)(\).*)$'
    while IFS= read -r line || [ -n "$line" ]; do
        if [[ "$line" =~ $re_hooks ]]; then
            p_open="${BASH_REMATCH[1]}"
            inner="${BASH_REMATCH[2]}"
            p_close="${BASH_REMATCH[3]}"
            filtered=()
            for tok in $inner; do
                if [ "$tok" != "plymouth" ]; then
                    filtered+=("$tok")
                fi
            done
            IFS=' '
            new_content+="${p_open}${filtered[*]:-}${p_close}"$'\n'
        else
            new_content+="${line}"$'\n'
        fi
    done < "$MKINIT_CONF"
    atomic_write_file "$MKINIT_CONF" "$new_content" "$mode"
fi

if "$DRACUT_DROPIN_EXISTS"; then
    rm -f -- "$DRACUT_DROPIN"
fi

if "$NEED_MKINIT_REBUILD"; then
    mkinit_tool=$(find_tool mkinitcpio) || die "mkinitcpio not found"
    for p in "${MKINIT_PRESETS[@]}"; do
        pname=$(basename "$p" .preset)
        run_with_inhibit "$mkinit_tool" -p "$pname"
    done
fi

if "$NEED_DRACUT_REBUILD"; then
    dracut_tool=$(find_tool dracut) || die "dracut not found"
    run_with_inhibit "$dracut_tool" --regenerate-all --force
fi

# 4f. Remove the 7 Kohiko-managed systemd units/drop-ins (never 60-kohiko-autologin.conf)
if [ "${#SYSTEMD_REMOVE_LIST[@]}" -gt 0 ]; then
    for f in "${SYSTEMD_REMOVE_LIST[@]}"; do
        rm -f -- "$f"
    done
    for d in /etc/systemd/system/plymouth-quit.service.d /etc/systemd/system/plymouth-quit-wait.service.d; do
        dp=$(rp "$d")
        if [ -d "$dp" ]; then
            rmdir -- "$dp" 2>/dev/null || true
        fi
    done
    if systemctl_tool=$(find_tool systemctl); then
        "$systemctl_tool" daemon-reload
    fi
fi

if [ -d "$HANDOFF_RUN_DIR" ] && [ ! -L "$HANDOFF_RUN_DIR" ]; then
    rm -rf -- "$HANDOFF_RUN_DIR"
fi

# 4g. Revert kohiko-startx -> startx in user shell profiles
for pf in "${PROFILE_TARGETS[@]+"${PROFILE_TARGETS[@]}"}"; do
    mode=$(stat -c '%a' "$pf")
    new_content=$(awk '
        BEGIN { in_if = 0; seen_kohiko = 0; seen_else = 0; seen_startx = 0 }
        /^[[:space:]]*if[[:space:]]+command[[:space:]]+-v[[:space:]]+kohiko-startx([[:space:]]|>|$)/ {
            in_if = 1
            seen_kohiko = 0
            seen_else = 0
            seen_startx = 0
            indent = $0
            sub(/[^ \t].*$/, "", indent)
            next
        }
        in_if {
            if ($0 ~ /exec[[:space:]]+kohiko-startx/) seen_kohiko = 1
            else if ($0 ~ /^[[:space:]]*else[[:space:]]*$/) seen_else = 1
            else if ($0 ~ /exec[[:space:]]+startx/) seen_startx = 1
            else if ($0 ~ /^[[:space:]]*fi[[:space:]]*$/) {
                if (seen_kohiko && seen_else && seen_startx) {
                    print indent "exec startx"
                } else {
                    print indent "exec startx"
                }
                in_if = 0
                next
            }
            next
        }
        {
            sub(/exec[[:space:]]+kohiko-startx/, "exec startx")
            print
        }
    ' "$pf")
    atomic_write_file "$pf" "${new_content}"$'\n' "$mode"
done

# --- 5. Commit & remove obsolete artifacts -----------------------------------
COMMITTED=true
trap - EXIT INT TERM
rm -rf -- "$ROLLBACK_DIR"

for f in "${OBSOLETE_REMOVE_FILES[@]+"${OBSOLETE_REMOVE_FILES[@]}"}"; do
    rm -f -- "$f"
done
for d in "${OBSOLETE_REMOVE_DIRS[@]+"${OBSOLETE_REMOVE_DIRS[@]}"}"; do
    rm -rf -- "$d"
done
if [ -f "$STATE_FILE" ] && [ ! -L "$STATE_FILE" ]; then
    rm -f -- "$STATE_FILE"
fi
if ! "$KEEP_BACKUPS" && [ -d "$BACKUP_ROOT" ] && [ ! -L "$BACKUP_ROOT" ]; then
    rm -rf -- "$BACKUP_ROOT"
fi
exec 9>&-
if [ -f "$LOCK_FILE" ] && [ ! -L "$LOCK_FILE" ]; then
    rm -f -- "$LOCK_FILE"
fi

echo "KohikoDE Boot Splash retirement completed cleanly."
echo "Note: the plymouth package was not uninstalled and ~/.config/kohiko was untouched."
echo "Reboot to confirm your restored boot configuration."
