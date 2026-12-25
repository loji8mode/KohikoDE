#!/bin/bash
set -euo pipefail

ROOT_REPO="$(cd "$(dirname "$0")/.." && pwd)"
SCRIPT="$ROOT_REPO/scripts/retire-legacy-bootsplash.sh"
PASS=0

fail() {
    echo "FAIL: $*" >&2
    exit 1
}

ok() {
    PASS=$((PASS + 1))
    echo "  PASS: $*"
}

TMP=$(mktemp -d -t kohiko-retire-bs-XXXXXX)
trap 'rm -rf "$TMP"' EXIT

make_mock_bin() {
    local mb="$1"
    mkdir -p "$mb"
    cat > "$mb/mkinitcpio" <<'MOCK_MK'
#!/bin/bash
echo "mkinitcpio $*" >> "$MOCK_LOG"
preset=""
if [ "${1:-}" = "-p" ]; then preset="${2:-}"; fi
if [ -n "${FAIL_ON_PRESET:-}" ] && [ "$preset" = "$FAIL_ON_PRESET" ]; then
    echo "simulated failure on preset $preset" >&2
    exit 1
fi
if [ -n "$preset" ] && [ -f "$MOCK_ROOT/boot/initramfs-${preset}.img" ]; then
    echo "rebuilt-${preset}" > "$MOCK_ROOT/boot/initramfs-${preset}.img"
fi
exit 0
MOCK_MK

    cat > "$mb/systemctl" <<'MOCK_SC'
#!/bin/bash
echo "systemctl $*" >> "$MOCK_LOG"
exit 0
MOCK_SC

    cat > "$mb/grub-mkconfig" <<'MOCK_GRUB'
#!/bin/bash
echo "grub-mkconfig $*" >> "$MOCK_LOG"
if [ "${1:-}" = "-o" ] && [ -n "${2:-}" ]; then
    echo "# regenerated grub.cfg" > "$2"
fi
exit 0
MOCK_GRUB

    cat > "$mb/dracut" <<'MOCK_DRACUT'
#!/bin/bash
echo "dracut $*" >> "$MOCK_LOG"
exit 0
MOCK_DRACUT

    cat > "$mb/pacman" <<'MOCK_PAC'
#!/bin/bash
echo "FORBIDDEN pacman $*" >> "$MOCK_LOG"
exit 99
MOCK_PAC

    chmod +x "$mb"/*
}

populate_host_mirror() {
    local r="$1"
    local home="$2"
    mkdir -p \
        "$r/boot/loader/entries" \
        "$r/etc/mkinitcpio.d" \
        "$r/etc/plymouth" \
        "$r/usr/share/plymouth/themes/kohiko-active" \
        "$r/usr/share/plymouth/themes/spinner" \
        "$r/etc/systemd/system/plymouth-quit.service.d" \
        "$r/etc/systemd/system/plymouth-quit-wait.service.d" \
        "$r/etc/systemd/system/getty@tty1.service.d" \
        "$r/var/lib/kohiko/boot-splash-backup/20261225T164146Z" \
        "$r/var/lib/kohiko/boot-splash-backup/20261225T184928Z" \
        "$r/usr/local/bin" \
        "$r/usr/local/libexec/kohiko" \
        "$r/usr/share/polkit-1/actions" \
        "$r/usr/local/share/kohiko/boot-splash/themes/kohiko" \
        "$r/run/kohiko-bootsplash" \
        "$home"

    # 3 kernel presets and images
    for k in linux linux-lts linux-zen; do
        printf 'default_image="/boot/initramfs-%s.img"\n' "$k" > "$r/etc/mkinitcpio.d/${k}.preset"
        printf 'orig-%s' "$k" > "$r/boot/initramfs-${k}.img"
    done

    # Active mkinitcpio.conf HAS plymouth (added by interrupted first apply) + custom user hook
    cat > "$r/etc/mkinitcpio.conf" <<'EOF'
MODULES=(amdgpu)
HOOKS=(base systemd plymouth autodetect microcode modconf kms keyboard sd-vconsole block filesystems fsck customhook)
EOF

    # 2 Linux entries + 1 unrelated Windows entry
    cat > "$r/boot/loader/entries/arch-zen.conf" <<'EOF'
title Arch Linux (zen)
linux /vmlinuz-linux-zen
initrd /amd-ucode.img
initrd /initramfs-linux-zen.img
options root=UUID=e672c54d rootflags=subvol=@ rw usbcore.autosuspend=-1 quiet splash loglevel=3 rd.udev.log_level=3 vt.global_cursor_default=0 systemd.show_status=auto rd.systemd.show_status=auto
EOF

    cat > "$r/boot/loader/entries/arch-lts.conf" <<'EOF'
title Arch Linux (lts)
linux /vmlinuz-linux-lts
initrd /amd-ucode.img
initrd /initramfs-linux-lts.img
options root=UUID=e672c54d rootflags=subvol=@ rw usbcore.autosuspend=-1 quiet splash loglevel=3 rd.udev.log_level=3 vt.global_cursor_default=0 systemd.show_status=auto rd.systemd.show_status=auto
EOF

    cat > "$r/boot/loader/entries/windows.conf" <<'EOF'
title Windows Boot Manager
efi /EFI/Microsoft/Boot/bootmgfw.efi
options quiet splash
EOF

    # Kohiko-managed plymouthd.conf
    cat > "$r/etc/plymouth/plymouthd.conf" <<'EOF'
# Managed by KohikoDE Boot Splash
[Daemon]
Theme=kohiko-active
ShowDelay=0
UseSimpledrmNoLuks=1
EOF

    echo "script" > "$r/usr/share/plymouth/themes/kohiko-active/kohiko-active.script"
    echo "stock" > "$r/usr/share/plymouth/themes/spinner/spinner.plymouth"

    # 7 Kohiko systemd files + 60-kohiko-autologin.conf (must survive!)
    echo "[Service]" > "$r/etc/systemd/system/plymouth-quit.service.d/60-kohiko-bootsplash.conf"
    echo "[Service]" > "$r/etc/systemd/system/plymouth-quit-wait.service.d/60-kohiko-bootsplash.conf"
    echo "[Service]" > "$r/etc/systemd/system/getty@tty1.service.d/61-kohiko-plymouth-handoff.conf"
    echo "[Path]" > "$r/etc/systemd/system/kohiko-plymouth-finish.path"
    echo "[Service]" > "$r/etc/systemd/system/kohiko-plymouth-finish.service"
    echo "[Timer]" > "$r/etc/systemd/system/kohiko-plymouth-fallback.timer"
    echo "[Service]" > "$r/etc/systemd/system/kohiko-plymouth-fallback.service"
    cat > "$r/etc/systemd/system/getty@tty1.service.d/60-kohiko-autologin.conf" <<'EOF'
[Service]
ExecStart=
ExecStart=-/usr/bin/agetty --autologin alice --noclear %I $TERM
EOF

    # State file falsely records added_mkinitcpio_hook=false due to interrupted first run!
    cat > "$r/var/lib/kohiko/boot-splash-state.conf" <<'EOF'
transaction=complete
enabled=true
user_disabled=false
theme_id=kohiko
theme_name=KohikoDE Default
added_mkinitcpio_hook=false
added_kernel_tokens=quiet,splash,loglevel=3,rd.udev.log_level=3,vt.global_cursor_default=0,systemd.show_status=auto,rd.systemd.show_status=auto
EOF

    # Earliest backup (4-col legacy manifest.tsv!) has mkinitcpio.conf WITHOUT plymouth and stock plymouthd.conf
    local snap="$r/var/lib/kohiko/boot-splash-backup/20261225T164146Z"
    cat > "$snap/0.bak" <<'EOF'
[Daemon]
ShowDelay=5
EOF
    cat > "$snap/2.bak" <<'EOF'
MODULES=(amdgpu)
HOOKS=(base systemd autodetect microcode modconf kms keyboard sd-vconsole block filesystems fsck customhook)
EOF
    printf '1\t644\t%s/0.bak\t%s/etc/plymouth/plymouthd.conf\n' "$snap" "$r" > "$snap/manifest.tsv"
    printf '1\t644\t%s/2.bak\t%s/etc/mkinitcpio.conf\n' "$snap" "$r" >> "$snap/manifest.tsv"

    # Later backup snapshot (must NOT override earliest!)
    local snap2="$r/var/lib/kohiko/boot-splash-backup/20261225T184928Z"
    cp "$r/etc/plymouth/plymouthd.conf" "$snap2/0.bak"
    cp "$r/etc/mkinitcpio.conf" "$snap2/2.bak"
    printf '1\t644\t1\t%s/0.bak\t%s/etc/plymouth/plymouthd.conf\n' "$snap2" "$r" > "$snap2/manifest.tsv"
    printf '1\t644\t1\t%s/2.bak\t%s/etc/mkinitcpio.conf\n' "$snap2" "$r" >> "$snap2/manifest.tsv"

    # Obsolete installed binaries/assets
    echo "#!/bin/sh" > "$r/usr/local/bin/kohiko-startx"
    echo "helper" > "$r/usr/local/libexec/kohiko/kohiko-bootsplash-helper"
    echo "<policy/>" > "$r/usr/share/polkit-1/actions/org.kohikode.bootsplash.policy"
    echo "{}" > "$r/usr/local/share/kohiko/boot-splash/themes/kohiko/theme.json"
    echo "ready" > "$r/run/kohiko-bootsplash/ready"

    # Shell profile with kohiko-startx block and custom user alias
    cat > "$home/.bash_profile" <<'EOF'
alias ll='ls -la'
# >>> kohiko console-autologin >>>
if [ -z "${DISPLAY:-}" ] && [ "$(tty)" = "/dev/tty1" ]; then
    if command -v kohiko-startx >/dev/null 2>&1; then
        exec kohiko-startx
    else
        exec startx
    fi
fi
# <<< kohiko console-autologin <<<
export EDITOR=vim
EOF
}

# === Scenario 1: Exact physical host mirror (dry-run + migrate + idempotency) ===
echo "Scenario 1: Host mirror (interrupted first run + 3 kernels + dry-run + idempotency)"
R1="$TMP/r1"
H1="$TMP/h1"
MB1="$TMP/mb1"
LOG1="$TMP/log1"
: > "$LOG1"
make_mock_bin "$MB1"
populate_host_mirror "$R1" "$H1"

win_before=$(cat "$R1/boot/loader/entries/windows.conf")
auto_before=$(cat "$R1/etc/systemd/system/getty@tty1.service.d/60-kohiko-autologin.conf")

# Dry-run modifies nothing
MOCK_ROOT="$R1" MOCK_LOG="$LOG1" bash "$SCRIPT" --dry-run --root "$R1" --mock-bin "$MB1" --user-home "$H1" > "$TMP/dry1.out"
grep -q 'Dry run complete' "$TMP/dry1.out" || fail "dry-run did not report completion"
grep -q 'plymouth' "$R1/etc/mkinitcpio.conf" || fail "dry-run modified mkinitcpio.conf"
grep -q 'splash' "$R1/boot/loader/entries/arch-zen.conf" || fail "dry-run modified arch-zen.conf"
[ ! -s "$LOG1" ] || fail "dry-run executed mock tools"
ok "dry-run leaves everything untouched"

# Actual migration
MOCK_ROOT="$R1" MOCK_LOG="$LOG1" bash "$SCRIPT" --root "$R1" --mock-bin "$MB1" --user-home "$H1" > "$TMP/mig1.out"

! grep -q 'plymouth' "$R1/etc/mkinitcpio.conf" || fail "plymouth hook was not removed from mkinitcpio.conf"
grep -q 'customhook' "$R1/etc/mkinitcpio.conf" || fail "custom user hook lost from mkinitcpio.conf"
grep -q 'MODULES=(amdgpu)' "$R1/etc/mkinitcpio.conf" || fail "MODULES line lost"
grep -q '^ShowDelay=5$' "$R1/etc/plymouth/plymouthd.conf" || fail "pre-Kohiko plymouthd.conf not restored"
! grep -q 'kohiko-active' "$R1/etc/plymouth/plymouthd.conf" || fail "kohiko-active still in plymouthd.conf"
[ ! -e "$R1/usr/share/plymouth/themes/kohiko-active" ] || fail "kohiko-active theme dir not removed"
[ -f "$R1/usr/share/plymouth/themes/spinner/spinner.plymouth" ] || fail "non-Kohiko theme was removed"

for entry in arch-zen.conf arch-lts.conf; do
    ! grep -qE 'quiet|splash|loglevel=3|rd\.udev\.log_level=3|vt\.global_cursor_default=0|systemd\.show_status=auto|rd\.systemd\.show_status=auto' \
        "$R1/boot/loader/entries/$entry" || fail "Kohiko token remained in $entry"
    grep -q 'root=UUID=e672c54d rootflags=subvol=@ rw usbcore.autosuspend=-1' \
        "$R1/boot/loader/entries/$entry" || fail "unrelated options lost in $entry"
done
[ "$(cat "$R1/boot/loader/entries/windows.conf")" = "$win_before" ] || fail "Windows entry was modified"

for k in linux linux-lts linux-zen; do
    grep -q "mkinitcpio -p $k" "$LOG1" || fail "preset $k was not rebuilt"
    [ "$(cat "$R1/boot/initramfs-${k}.img")" = "rebuilt-${k}" ] || fail "initramfs-${k}.img not rebuilt"
done
grep -q 'systemctl daemon-reload' "$LOG1" || fail "systemctl daemon-reload not called"
! grep -q 'FORBIDDEN pacman' "$LOG1" || fail "pacman must never be invoked"

for rel in \
    etc/systemd/system/plymouth-quit.service.d/60-kohiko-bootsplash.conf \
    etc/systemd/system/plymouth-quit-wait.service.d/60-kohiko-bootsplash.conf \
    etc/systemd/system/getty@tty1.service.d/61-kohiko-plymouth-handoff.conf \
    etc/systemd/system/kohiko-plymouth-finish.path \
    etc/systemd/system/kohiko-plymouth-finish.service \
    etc/systemd/system/kohiko-plymouth-fallback.timer \
    etc/systemd/system/kohiko-plymouth-fallback.service \
    usr/local/bin/kohiko-startx \
    usr/local/libexec/kohiko/kohiko-bootsplash-helper \
    usr/share/polkit-1/actions/org.kohikode.bootsplash.policy \
    usr/local/share/kohiko/boot-splash \
    var/lib/kohiko/boot-splash-state.conf \
    var/lib/kohiko/boot-splash-backup \
    run/kohiko-bootsplash; do
    [ ! -e "$R1/$rel" ] || fail "leftover artifact: $rel"
done
[ "$(cat "$R1/etc/systemd/system/getty@tty1.service.d/60-kohiko-autologin.conf")" = "$auto_before" ] || fail "60-kohiko-autologin.conf was altered"

! grep -q 'kohiko-startx' "$H1/.bash_profile" || fail "kohiko-startx remained in .bash_profile"
grep -q 'exec startx' "$H1/.bash_profile" || fail "exec startx missing in .bash_profile"
grep -q "alias ll='ls -la'" "$H1/.bash_profile" || fail "user alias lost from .bash_profile"
grep -q 'export EDITOR=vim' "$H1/.bash_profile" || fail "user export lost from .bash_profile"
ok "full host mirror migrated cleanly"

# Idempotency
: > "$LOG1"
out2=$(MOCK_ROOT="$R1" MOCK_LOG="$LOG1" bash "$SCRIPT" --root "$R1" --mock-bin "$MB1" --user-home "$H1")
echo "$out2" | grep -q 'Nothing to do' || fail "second run was not a clean no-op"
[ ! -s "$LOG1" ] || fail "second run executed tools"
ok "migration is idempotent"

# === Scenario 2: Pre-existing non-Kohiko Plymouth preservation ===
echo "Scenario 2: Pre-existing non-Kohiko Plymouth preservation"
R2="$TMP/r2"
H2="$TMP/h2"
LOG2="$TMP/log2"
: > "$LOG2"
mkdir -p "$R2/boot/loader/entries" "$R2/etc/mkinitcpio.d" "$R2/etc/plymouth" \
    "$R2/usr/share/plymouth/themes/kohiko-active" "$R2/var/lib/kohiko/boot-splash-backup/20261220T000000Z" "$H2"

echo 'default_image="/boot/initramfs-linux.img"' > "$R2/etc/mkinitcpio.d/linux.preset"
echo 'orig-linux' > "$R2/boot/initramfs-linux.img"
echo 'HOOKS=(base systemd plymouth autodetect filesystems)' > "$R2/etc/mkinitcpio.conf"
cat > "$R2/boot/loader/entries/arch.conf" <<'EOF'
title Arch
linux /vmlinuz-linux
initrd /initramfs-linux.img
options root=UUID=1234 rw quiet splash loglevel=3
EOF
cat > "$R2/etc/plymouth/plymouthd.conf" <<'EOF'
# Managed by KohikoDE Boot Splash
[Daemon]
Theme=kohiko-active
EOF
cat > "$R2/var/lib/kohiko/boot-splash-state.conf" <<'EOF'
added_mkinitcpio_hook=false
added_kernel_tokens=splash,loglevel=3
EOF
snap2="$R2/var/lib/kohiko/boot-splash-backup/20261220T000000Z"
cat > "$snap2/ply.bak" <<'EOF'
[Daemon]
Theme=bgrt
EOF
cp "$R2/etc/mkinitcpio.conf" "$snap2/mk.bak"
printf '1\t644\t1\t%s/ply.bak\t%s/etc/plymouth/plymouthd.conf\n' "$snap2" "$R2" > "$snap2/manifest.tsv"
printf '1\t644\t1\t%s/mk.bak\t%s/etc/mkinitcpio.conf\n' "$snap2" "$R2" >> "$snap2/manifest.tsv"

MOCK_ROOT="$R2" MOCK_LOG="$LOG2" bash "$SCRIPT" --root "$R2" --mock-bin "$MB1" --user-home "$H2" >/dev/null
grep -q 'plymouth' "$R2/etc/mkinitcpio.conf" || fail "pre-existing plymouth hook was wrongly removed"
grep -q '^Theme=bgrt$' "$R2/etc/plymouth/plymouthd.conf" || fail "pre-existing Theme=bgrt was not restored"
grep -q 'quiet' "$R2/boot/loader/entries/arch.conf" || fail "pre-existing quiet token was removed"
! grep -qE 'splash|loglevel=3' "$R2/boot/loader/entries/arch.conf" || fail "Kohiko tokens not removed"
ok "pre-existing user Plymouth hook, theme, and quiet preserved"

# === Scenario 3: Unrelated third-party Plymouth system (no Kohiko footprint) ===
echo "Scenario 3: Unrelated third-party Plymouth system"
R3="$TMP/r3"
H3="$TMP/h3"
LOG3="$TMP/log3"
: > "$LOG3"
mkdir -p "$R3/boot/loader/entries" "$R3/etc/plymouth" "$H3"
echo 'HOOKS=(base udev plymouth filesystems)' > "$R3/etc/mkinitcpio.conf"
printf '[Daemon]\nTheme=spinner\n' > "$R3/etc/plymouth/plymouthd.conf"
printf 'title Arch\nlinux /vmlinuz\ninitrd /initrd\noptions root=/dev/sda1 quiet splash\n' > "$R3/boot/loader/entries/arch.conf"
before3=$(cat "$R3/etc/plymouth/plymouthd.conf" "$R3/etc/mkinitcpio.conf" "$R3/boot/loader/entries/arch.conf")

out3=$(MOCK_ROOT="$R3" MOCK_LOG="$LOG3" bash "$SCRIPT" --root "$R3" --mock-bin "$MB1" --user-home "$H3")
echo "$out3" | grep -q 'Nothing to do' || fail "unrelated system was not skipped"
after3=$(cat "$R3/etc/plymouth/plymouthd.conf" "$R3/etc/mkinitcpio.conf" "$R3/boot/loader/entries/arch.conf")
[ "$before3" = "$after3" ] || fail "unrelated system was modified"
[ ! -s "$LOG3" ] || fail "unrelated system ran mock tools"
ok "unrelated third-party Plymouth system untouched"

# === Scenario 4: Failed preset #2 triggers full rollback (configs + initramfs) ===
echo "Scenario 4: Failed preset #2 rollback"
R4="$TMP/r4"
H4="$TMP/h4"
LOG4="$TMP/log4"
: > "$LOG4"
populate_host_mirror "$R4" "$H4"
mk_before=$(cat "$R4/etc/mkinitcpio.conf")
ply_before=$(cat "$R4/etc/plymouth/plymouthd.conf")
zen_before=$(cat "$R4/boot/loader/entries/arch-zen.conf")
prof_before=$(cat "$H4/.bash_profile")

set +e
MOCK_ROOT="$R4" MOCK_LOG="$LOG4" FAIL_ON_PRESET=linux-lts \
    bash "$SCRIPT" --root "$R4" --mock-bin "$MB1" --user-home "$H4" > "$TMP/fail4.out" 2>&1
rc4=$?
set -e
[ "$rc4" -ne 0 ] || fail "failed preset should return non-zero"
[ "$(cat "$R4/etc/mkinitcpio.conf")" = "$mk_before" ] || fail "mkinitcpio.conf not rolled back"
[ "$(cat "$R4/etc/plymouth/plymouthd.conf")" = "$ply_before" ] || fail "plymouthd.conf not rolled back"
[ "$(cat "$R4/boot/loader/entries/arch-zen.conf")" = "$zen_before" ] || fail "arch-zen.conf not rolled back"
[ "$(cat "$H4/.bash_profile")" = "$prof_before" ] || fail ".bash_profile not rolled back"
[ "$(cat "$R4/boot/initramfs-linux.img")" = "orig-linux" ] || fail "initramfs-linux.img not rolled back byte-for-byte"
[ "$(cat "$R4/boot/initramfs-linux-lts.img")" = "orig-linux-lts" ] || fail "initramfs-linux-lts.img altered"
[ "$(cat "$R4/boot/initramfs-linux-zen.img")" = "orig-linux-zen" ] || fail "initramfs-linux-zen.img not rolled back"
[ -f "$R4/usr/local/libexec/kohiko/kohiko-bootsplash-helper" ] || fail "helper deleted despite failed migration"
[ -f "$R4/var/lib/kohiko/boot-splash-state.conf" ] || fail "state file deleted despite failed migration"
[ -f "$R4/etc/systemd/system/plymouth-quit.service.d/60-kohiko-bootsplash.conf" ] || fail "systemd drop-in not rolled back"
[ -f "$R4/usr/share/plymouth/themes/kohiko-active/kohiko-active.script" ] || fail "kohiko-active theme dir not rolled back"
ok "failed preset #2 rolled back configs, initramfs, theme dir, units, and left recovery artifacts intact"

# === Scenario 5: GRUB + dracut fixture ===
echo "Scenario 5: GRUB + dracut fixture"
R5="$TMP/r5"
H5="$TMP/h5"
LOG5="$TMP/log5"
: > "$LOG5"
mkdir -p "$R5/etc/default" "$R5/boot/grub" "$R5/etc/dracut.conf.d" "$R5/var/lib/kohiko" "$H5"
cat > "$R5/etc/default/grub" <<'EOF'
GRUB_DEFAULT=0
GRUB_CMDLINE_LINUX_DEFAULT="loglevel=3 quiet splash custom=1"
EOF
echo 'add_dracutmodules+=" plymouth "' > "$R5/etc/dracut.conf.d/60-kohiko-bootsplash.conf"
cat > "$R5/var/lib/kohiko/boot-splash-state.conf" <<'EOF'
added_mkinitcpio_hook=false
added_kernel_tokens=quiet,splash,loglevel=3
EOF

MOCK_ROOT="$R5" MOCK_LOG="$LOG5" bash "$SCRIPT" --root "$R5" --mock-bin "$MB1" --user-home "$H5" >/dev/null
grep -qx 'GRUB_CMDLINE_LINUX_DEFAULT="custom=1"' "$R5/etc/default/grub" || fail "GRUB cmdline not cleaned properly: $(cat "$R5/etc/default/grub")"
grep -q 'grub-mkconfig -o' "$LOG5" || fail "grub-mkconfig not called"
[ ! -e "$R5/etc/dracut.conf.d/60-kohiko-bootsplash.conf" ] || fail "dracut drop-in not removed"
grep -q 'dracut --regenerate-all --force' "$LOG5" || fail "dracut not invoked"
ok "GRUB and dracut cleaned and regenerated"

# Verify --mock-bin is rejected against real root /
if bash "$SCRIPT" --mock-bin "$MB1" >/dev/null 2>&1; then
    fail "--mock-bin should be rejected on real root /"
fi
ok "--mock-bin rejected on real root /"

echo "ALL retire-legacy-bootsplash checks passed ($PASS assertions)."
