# KohikoDE Boot Splash Guide

KohikoDE includes a branded Plymouth boot splash (`kohiko`) and a declarative, script-free custom theme format. On Arch Linux, `plymouth`, `polkit`, and `polkit-gnome` are included in the standard package dependencies so the desktop ships ready for Boot Splash out of the box, while the core `kohiko` window manager remains completely independent of Plymouth at runtime.

## System requirements & supported configurations

- **Packages (included in Arch `PKGBUILD` `depends`):** `plymouth` (including `script.so`), `polkit` (`pkexec`), and a Polkit authentication agent (`polkit-gnome`; `kohiko-session` automatically reuses any already-running agent and never launches duplicates).
- **Supported bootloaders:**
  - `systemd-boot` (`/boot/loader/entries/*.conf` or `/efi/loader/entries/*.conf`)
  - `GRUB` (`/etc/default/grub` + `grub-mkconfig`)
- **Supported initramfs generators:**
  - `mkinitcpio` (`systemd` or `udev` hook; inserts `plymouth` directly after it)
  - `dracut` (`/etc/dracut.conf.d/60-kohiko-bootsplash.conf`)
- **Unsupported configurations** are detected and clearly reported in **Settings → Startup → Boot Splash** without touching system files.

> **Important:** The boot splash never replaces startup authentication security. KohikoDE's startup lock cover maps immediately before bars, wallpaper, notifications, or applications are exposed, even when Plymouth is disabled or unavailable.

## Enabling, disabling, and previewing

1. Open **Kohiko Settings → Startup → Boot Splash**.
2. Inspect the reported Plymouth, bootloader, and initramfs status.
3. Click **Live preview** to run an unprivileged animated preview (`Escape` or click closes it).
4. Toggle **Enable branded boot splash** on and click **Apply changes** (shield icon).
   - Settings never runs as root; only the minimal `kohiko-bootsplash-helper` runs via `pkexec` (`org.kohikode.bootsplash.manage`).
   - Reboot after apply completes successfully to see the splash.
5. To disable, toggle **Enable branded boot splash** off and click **Apply changes**.
   - Restores visible boot logs by removing `splash` and only kernel tokens KohikoDE added.
   - Removes KohikoDE's `plymouth` initramfs hook/drop-in only if KohikoDE added it.
   - Records `user_disabled=true` so future upgrades never silently re-enable it.
   - Preserves unrelated kernel parameters, your selected theme, and installed packages.

### Installation methods

- **Arch Linux package (`pacman` / `makepkg -si` / AUR helper):** `plymouth`, `polkit`, and `polkit-gnome` are declared in `PKGBUILD` `depends` and resolved automatically.
- **Standalone script (`./scripts/install-arch.sh`):** Checks dependencies, asks authorization (or pass `--yes`) before running `sudo pacman -Syu --needed <missing...>` (never performs partial upgrades and never reinstalls already-installed packages), builds, installs, and activates the default `kohiko` boot splash on fresh supported installs. Use `--check` for read-only verification.
- **`make install`:** Developer-oriented install target only (never invokes `pacman`).

### Fresh installs vs upgrades

- On **fresh supported installations**, `scripts/install-arch.sh` displays the boot configuration plan and enables the built-in `kohiko` theme under installation authorization.
- On **upgrades**, existing enabled themes and explicit disabled preferences (`user_disabled=true` or `bootsplash.enabled=false`) are always preserved.
- On **partially configured installations** (e.g. an interrupted update), Settings reports the exact missing components and offers a one-click **Repair boot splash** action.
- On **unsupported configurations** or if helper activation fails, KohikoDE finishes installing normally with visible boot logs intact.

### Revealing boot logs & early prompts

- Press **`Escape`** during boot (Plymouth built-in behavior) to switch between the splash and live kernel/systemd boot logs.
- Encrypted root (LUKS) password prompts and critical messages remain visible and interactive inside the generated Plymouth theme.

## Declarative custom theme format (`schema_version: 1`)

Custom themes are stored unprivileged under `~/.local/share/kohiko/boot-splash/themes/<id>/` and contain only `theme.json` and `.png` assets. Arbitrary user scripts (`.script`, `.plymouth`, `.sh`, etc.) are **never** imported or executed.

```text
my-theme/
├── theme.json
├── background.png
├── wordmark.png
├── glows/           # optional, for background.mode = "ambient"
│   ├── glow-blue.png
│   └── glow-purple.png
├── animation/       # optional, for animation.mode = "bsp_tiles" or "frames"
│   ├── tile-0.png
│   └── ...
└── preview.png      # optional static fallback/thumbnail
```

### Key manifest fields

| Field | Values / Limits | Description |
| --- | --- | --- |
| `schema_version` | `1` | Required declarative format version |
| `id` | `^[a-z0-9][a-z0-9_-]{0,47}$` | Unique theme id (`kohiko` is reserved) |
| `name`, `author`, `version`, `description` | UTF-8 strings (no control chars) | Display metadata |
| `background.mode` | `"static"` or `"ambient"` | Static background or orbiting glow sprites |
| `background.image` | relative `.png` (≤ 3840×2160) | Background image |
| `background.color` | `#RRGGBB` | Solid fill / fallback color |
| `background.scale` | `"cover"`, `"contain"`, `"stretch"`, `"center"` | Aspect-preserving scaling (supports ultrawide) |
| `background.fps`, `period_ms` | `1–60`, `500–60000` | Ambient glow cadence (default `15 FPS`, `9000 ms`) |
| `background.glows[]` | 0–4 entries (`image`, `width`, `height`, `orbit_x`, `orbit_y`, `phase`) | Soft radial glow PNGs |
| `wordmark` | `image`, `scale`, `offset_x`, `offset_y` | Stationary centered wordmark PNG (≤ 1920×1080) |
| `animation.mode` | `"none"`, `"bsp_tiles"`, `"frames"` | Loading animation mode |
| `animation.fps`, `period_ms` | `1–60`, `300–30000` | Animation cadence (default `30 FPS`, `2800 ms`) |
| `animation.tiles[]` | 1–8 entries (`image`, `x`, `y`, `width`, `height`) | Rounded tile sprites (≤ 512×512) |
| `animation.frames[]` | 1–60 relative `.png` paths | Pre-rendered animation frames (≤ 512×512) |
| `fallback.preview` | relative `.png` | Static fallback / Settings thumbnail |

### Working examples

- **Animated default theme:** `assets/boot-splash/themes/kohiko/`
- **Minimal static template:** `docs/examples/minimal-boot-splash-theme/`

## Security restrictions enforced on import & apply

- Rejects symlinks, hardlinks, hidden dotfiles, special device files, and executable bits.
- Rejects path traversal (`..`, absolute paths, backslashes, control characters).
- Rejects all extensions except `theme.json` and `.png` (blocks `.script`, `.plymouth`, `.sh`, `.so`).
- Enforces limits: 16 MiB total size, 80 files, 64 KiB `theme.json`, 60 animation frames, 64 MiB total decoded RGBA memory (validated from PNG `IHDR` before decoding).
- Reserved built-in theme id `kohiko` cannot be overwritten or deleted.
- Privileged apply re-validates the theme with `O_NOFOLLOW`, generates a trusted Plymouth script strictly from numeric constants and sanitized asset filenames, and refuses custom `--root` or `--mock-bin` when running as root.

## Recovery & rollback

Before every apply or disable operation, `kohiko-bootsplash-helper` backs up every modified file under `/var/lib/kohiko/boot-splash-backup/<timestamp>/` and records the latest snapshot in `/var/lib/kohiko/boot-splash-backup/latest`.

- **Automatic rollback:** If `mkinitcpio`, `dracut`, or `grub-mkconfig` fails, previous configuration files and the previous active Plymouth theme are restored automatically before reporting failure.
- **Manual rollback:**
  ```bash
  sudo /usr/lib/kohiko/kohiko-bootsplash-helper rollback
  ```
  (On manual `/usr/local` installs, use `/usr/local/libexec/kohiko/kohiko-bootsplash-helper`.)
- **Emergency boot edit:** In `systemd-boot` or `GRUB`, edit the kernel command line for one boot and remove `quiet splash`, or add `systemd.unit=multi-user.target` to inspect logs directly.

## Known limitations

- Automated CI/Xvfb tests verify theme validation, security rejection, Plymouth script generation, mocked initramfs/bootloader transactions, rollback, and Cairo preview rendering, but **cannot** replace real bare-metal KMS/early-boot verification.
- Plymouth's `script` module runs at ~50 Hz; the generated script throttles ambient glow updates to ~15 FPS and loading animation updates to ~30 FPS inside that callback.
- Third-party display managers (SDDM, LightDM, GDM) keep their own backgrounds; KohikoDE does not modify third-party DM themes.
- On systems using console `agetty --autologin` + `startx` (without a DM), a drop-in `/etc/systemd/system/getty@tty1.service.d/61-kohiko-plymouth-handoff.conf` orders getty after `plymouth-quit-wait.service`.
