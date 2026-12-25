# KohikoDE Unified changelog

## Version 1.1.0

Release date: 2026-12-22

KohikoDE Unified 1.1.0 adds a native system-wide Emoji Picker, upgrades the built-in minimal Notepad scratchpad, fixes Settings parent rendering corruption during secondary dialogs, simplifies the Input settings page, eliminates premature desktop exposure before startup authentication, and adds an optional branded Plymouth boot splash with safe declarative custom theme support.

- **Secure startup (no premature desktop exposure):**
  - Reorder `WindowManager::Initialize()` to configure wallpaper/lock screen/notification center and lock the session (mapping the opaque fullscreen cover and acquiring active keyboard/pointer grabs) **before** creating/mapping panel bars, painting the root wallpaper, starting the D-Bus notification server, adopting windows, or running autostart.
  - Keep `Bar` windows unmapped while locked at startup and show them immediately upon unlock; defer root wallpaper painting until unlock.
  - Skip PAM's ~2 s fail-delay strictly on `LockScreen`'s empty-password probe under the held cover (`PAM_FAIL_DELAY` untouched for real password attempts).
  - Fail closed if startup `LockScreen::Lock()` cannot create its window or acquire keyboard/pointer grabs (returning `1` without calling `RecoveryMode::MarkStartupSucceeded()` or mapping any desktop content).
  - Preserve `lockscreen.after=always` during `RecoveryMode` crash-recovery fallbacks by probing only that key before applying defaults.
  - Reposition `LockScreen` first during monitor topology changes and skip root wallpaper recomposition while locked; re-raise `LockScreen` on `MapNotify`, `ConfigureNotify`, and `VisibilityNotify` events so override-redirect popups cannot cover it.
- **Continuous Boot Splash & secure graphical handoff:**
  - Fix late splash appearance by enabling native Plymouth `UseSimpledrmNoLuks=1` in `/etc/plymouth/plymouthd.conf` (starts immediately on `simpledrm` when no LUKS prompt is present; zero vendor-specific hardcoding, automatically ignored on LUKS).
  - Add non-destructive quiet boot kernel parameters (`quiet`, `splash`, `loglevel=3`, `rd.udev.log_level=3`, `vt.global_cursor_default=0`, `systemd.show_status=auto`, `rd.systemd.show_status=auto`) without overwriting user-supplied `key=` values; `Disable` removes only KohikoDE-added tokens to restore full verbose logs.
  - Replace premature `plymouth quit` on console-autologin systems (no display manager) with a two-phase event-driven handoff across 7 transactionally backed-up systemd files (removed cleanly when disabled or when a display manager is active): `plymouth-quit.service.d/60-kohiko-bootsplash.conf` (`plymouth deactivate`, dropping DRM master while retaining the live splash framebuffer), `plymouth-quit-wait.service.d/60-kohiko-bootsplash.conf`, `getty@tty1.service.d/61-kohiko-plymouth-handoff.conf` (`Type=simple` eliminating the 2.26 s `Type=idle` black screen, `TTYReset=no`, `TTYVTDisallocate=no`, `--noissue`, `/run/kohiko-bootsplash` setup, `ExecStopPost` cleanup), `kohiko-plymouth-finish.{path,service}` (inotify trigger on `ready`/`failed`), and `kohiko-plymouth-fallback.{timer,service}` (bounded 20 s recovery if graphical startup hangs).
  - Add `kohiko-bootsplash-helper finish-handoff [--timeout]` and `restore-vt [ttyN]` (using `int` `KDGETMODE` ABI, `KD_TEXT`, keyboard mode, and cursor restoration), plus `handoff_configured` / `incomplete=console_handoff` detection for seamless upgrade repair.
  - Add `scripts/kohiko-startx` (installed to `<prefix>/bin/kohiko-startx`) passing `-background none -quiet` to Xorg (copying the retained Plymouth framebuffer via `bgNoneRoot` + `drmModeGetFB`), logging Xorg stdout/stderr to `startx.log`, signalling `/run/kohiko-bootsplash/failed` on error, restoring VT1, and printing the last 25 log lines so graphical failures never produce an indefinite black screen. Update `ConsoleAutologinConfigurator::ProfileBlock()` to prefer `kohiko-startx` with `startx` fallback, and add `SignalBootSplashReady()` in `WindowManager::Initialize()` (after `XSync` on the locked cover or unlocked desktop; zero Plymouth runtime dependency).
  - Remove the accidental duplicated `polkit_pid` / `start_polkit_agent` block inside `scripts/kohiko-session`'s loop so started Polkit agents clean up reliably on logout.
  - Verified live in QEMU TCG (`bochs-drm`, `1280×800`): `plymouth deactivate` kept 100% non-black KohikoDE splash pixels alive while `DRM_SET_MASTER=OK` succeeded, `finish-handoff` exited `plymouthd` cleanly (`0`), and `restore-vt tty1` returned `KDGETMODE` `1 → 0` with crisp visible console diagnostics. Added `KohikoStartx` test suite (Make + CMake).
- **Boot Splash multi-kernel integration, transactional safety & real Plymouth verification:**
  - Fix the physical multi-kernel integration failure (interrupted `mkinitcpio -P` leaving active `initramfs-linux-zen.img` without Plymouth, missing `splash` in `systemd-boot` entries, missing state file, and false-positive `enabled=yes` reported from `plymouthd.conf` alone).
  - Dynamically discover Linux boot entries across ESP/XBOOTLDR (`/boot/loader/entries`, `/efi/loader/entries`, `/boot/efi/loader/entries`, skipping non-Linux OS entries) and `mkinitcpio` presets (`/etc/mkinitcpio.d/*.preset`), never hardcoding kernel names, and rebuild the active/default kernel preset first.
  - Add `flock` mutual exclusion (`/var/lib/kohiko/boot-splash.lock`), `systemd-inhibit --what=shutdown:sleep --mode=block` during privileged regeneration, `statvfs` disk-space preflight, `SIGTERM`/`SIGINT` rollback guard, `transaction=in_progress` marker and `backup/latest` written before mutation, full backup & atomic restore of both config files and initramfs images (5-column `manifest.tsv` with 4-column backward compatibility), and `lsinitcpio` verification checking `plymouthd`, `script.so`, `plymouthd.conf`, and `<theme>.script` inside every targeted initramfs.
  - Remove the false-positive `plymouthd.conf` `enabled=true` fallback and add granular status fields (`theme_selected`, `hook_configured`, `boot_params_configured`, `initramfs_verified`, `current_boot_splash`, `pending_reboot`, `transaction_in_progress`, `partially_configured`, `incomplete`) plus `status --verify` and one-click **Repair boot splash** in Settings (keeping repaint probes fast via `stat()` stamps).
  - Replace unsupported `Math.Pow(w, power)` (silent `NULL` in Plymouth `script.so`) with `w * Math.Sqrt(w)` / multiplication helpers, replace `+=` with `dots = dots + "*"`, and initialize frame-0 BSP tile opacities immediately after `SetRefreshFunction`. Verified live inside isolated QEMU TCG (`1280×800`, real `plymouthd` + `script.so` + `bochs` DRM/fbdev, `SHOW_SPLASH_RC=0`, `QUIT_RC=0`, `DAEMON_EXIT_RC=0`, 98.32% pixel animation delta between frames, zero script errors; `sendkey esc` did not switch to `details` in the no-udev QEMU fixture).
- **Boot Splash installation integration, Polkit agent & Settings UX:**
  - Move `plymouth`, `polkit`, and `polkit-gnome` into standard Arch package `depends` in `packaging/arch/PKGBUILD` and add `plymouth` and `polkit` (plus `polkit-gnome` when no agent is installed) to `scripts/install-arch.sh`. `--check` stays strictly read-only; normal install prompts `[y/N]` (or `--yes`) and runs coherent `sudo pacman -Syu --needed <missing...>` (never partial upgrades, never reinstalling already-installed packages). Core `kohiko` remains completely independent of Plymouth at runtime.
  - Track `configured=` and `user_disabled=` state in `/var/lib/kohiko/boot-splash-state.conf` and add `plan` subcommand to `kohiko-bootsplash-helper`; `scripts/install-arch.sh` activates the built-in `kohiko` theme only on fresh supported installs while preserving existing themes, explicit disabled preferences, and visible boot logs on unsupported or failed setups.
  - Update `scripts/kohiko-session` to reuse any already-running Polkit authentication agent (never launching duplicates) and start an available installed agent only when needed in a graphical session, stopping it cleanly on exit.
  - Improve **Settings → Startup → Boot Splash**: non-duplicated status summary separating dependencies, active state, pending changes, reboot requirement, and last failure/rollback; disable the toggle when Plymouth or a supported boot setup is unavailable (while keeping theme preview/import/remove/guide usable unprivileged); rename the action button to **Apply changes** with a `shield-check` icon and contextual authorization hint, disabled whenever no changes are pending.
- **Unified application identity & icon infrastructure:**
  - Add pure, reusable two-layer shared subsystem (`include/AppIdentity.h` / `src/AppIdentity.cpp` and `include/IconSurfaceCache.h` / `src/IconSurfaceCache.cpp`; documented in `docs/ICON_ARCHITECTURE.md`) with zero hardcoded app mappings and zero Qt/GTK dependencies.
  - `AppIdentity` resolves desktop IDs (preserving reverse-DNS IDs like `org.telegram.desktop`), case-insensitive `execBinary`, `StartupWMClass`, unique `Icon=` basenames, `flatpak run <id>`, symlinks (`realpath`), and static read-only `#!` wrapper script `exec` targets (`O_RDONLY | O_NOFOLLOW`, ≤ 4 KiB, never executed), while rejecting compound shell commands and ambiguous matches.
  - `IconSurfaceCache` unifies aspect-ratio-preserving `.svg`/`.svgz`/`librsvg`, `.png`/`Cairo`, and `.xpm`/raster `gdk-pixbuf` decoding, theme-aware `-symbolic` tinting (never tinting full-color app icons), bounded LRU caching, negative-lookup caching, zero-polling `Invalidate()`, legacy `Pixmap`+mask conversion, and EWMH `_NET_WM_ICON` publishing (`SetWindowIconFromName`).
  - Refactor `LauncherIcons`, `UiIconCache`, `UiWindow`, `NotificationPopup`, `ChooseWindowDialog`, `SettingsAutostart`, and `SettingsWindow` (replacing the last uncached `imlib_load_image` in `Default Applications`, adding resolved app icons to `Notifications` and `Window Rules`, invalidating icons on theme reload, and publishing `_NET_WM_ICON` on native KohikoDE windows).
  - Add `.svgz` lookup to `IconResolver`.
  - Add `test_app_identity_icons` (registered in both Make and CMake) covering command parsing, wrapper canary safety, ambiguity rejection, real host wrapped tool inspection, formats, aspect ratio, symbolic tint, LRU, invalidation, and `_NET_WM_ICON`.
- **PAM startup security hardening:**
  - Separate `Authenticator::Authenticate()` (strictly interactive; never bypasses `PAM_FAIL_DELAY` even when the user submits an empty password) from `Authenticator::ProbePasswordless()` (sole path allowed to skip `PAM_FAIL_DELAY` under the locked cover in `LockScreen::Lock()`).
  - Add `Authenticator::ShouldBypassFailDelay()` policy helper and extend `tests/test_lock_privacy_live.py` to assert `probe:empty` vs `interactive:empty`.
- **Optional branded Boot Splash (Plymouth) & custom themes:**
  - Add built-in declarative theme (`assets/boot-splash/themes/kohiko/`, ~195 KiB total) generated reproducibly from the approved prototype (`tools/generate_bootsplash_assets.py`): dark indigo gradient (`#101019`–`#181625`), subtle dual ambient glows (`#303454`, `#30233F`, ~15 FPS, 9 s loop), stationary `KohikoDE` wordmark (`#F0EFF8`/`#91B3F5`), and three-tile BSP rounded opacity animation (~30 FPS, 2.8 s loop). Includes minimal static example template (`docs/examples/minimal-boot-splash-theme/`).
  - Add script-free declarative theme engine & validator (`BootSplashThemeEngine`, `schema_version: 1`) enforcing `O_NOFOLLOW`, no symlinks/hardlinks/executables/dotfiles/non-PNG files, path traversal protection, PNG `IHDR` dimension & 64 MiB decoded memory limits, 16 MiB total size, 80 files, and 60 frames.
  - Generate trusted Plymouth `script` themes from validated numeric constants and sanitized asset filenames with authentic LUKS/password prompt handling and `Escape` log reveal (zero fake percentages or boot text; user scripts never executed).
  - Add minimal `kohiko-bootsplash-helper` + polkit policy (`org.kohikode.bootsplash.manage`) supporting `systemd-boot` / `GRUB` and `mkinitcpio` / `dracut` with full backup snapshots, staged theme swap, initramfs-first updates, automatic rollback on failure, idempotent enable/disable preserving unrelated kernel options, and manual `rollback` recovery.
  - Rename Settings sidebar category `Autostart` → `Startup` (preserving index, config keys, and Startup applications UI) and add **Boot Splash** management with status reporting, enable toggle, theme picker, inline Cairo thumbnail, unprivileged animated **Live preview**, import/remove/restore default, guide link, and `pkexec` apply/disable.
  - Add `docs/BOOT_SPLASH.md` and add `BootSplash` and `BootSplashPreviewLive` regression tests (including a multi-kernel physical failure fixture, byte-for-byte initramfs rollback on failed preset #2, silent Plymouth omission caught by `lsinitcpio`, active-first build order, pending-reboot detection, and interrupted transaction markers).

- **Native Emoji Picker (`Super+H`):**
  - Compact native popup (`396×356`) following `UiTheme` (dark/light/custom), double-buffered to an off-screen backing `Pixmap` and presented atomically with `XCopyArea` (eliminating mid-frame blank/partial redraws during hover sweeps, scrolling, category switches, and forced exposure), with `MotionNotify` coalescing and `ConfigureNotify` handling.
  - Default top-right placement inside the active monitor's usable work area (respecting bar/reserved areas and margins), movable with the configurable floating-window move binding (`mouse.swap`, default `Super+LMB`), and persisted atomically to `emoji_geometry` with multi-monitor, negative-coordinate, resolution-change, work-area, disconnected-monitor, and corrupt-file recovery.
  - Offline Unicode 16.0 + CLDR dataset (`assets/emoji/emoji.tsv`, 2,293 unique entries, zero skin-tone modifiers `U+1F3FB`–`U+1F3FF`) generated reproducibly by `tools/generate_emoji_data.py` with full English and Ukrainian search metadata, unmodified gender/profession/family/ZWJ sequences (248 ZWJ sequences), flags, classic emoticons, kaomoji, and Unicode symbols (see `THIRD_PARTY_NOTICES.md`). Existing `emoji_recent` skin-tone variants (including the 6 multi-tone ZWJ families) are safely migrated, normalized to unmodified entries, deduplicated in MRU order, and invalid lines discarded without crashing.
  - Opens **Recently used** automatically when it contains at least 5 unique valid entries (after normalization/deduplication), otherwise opens **Smileys and people**, highlighting item 0 and resetting scroll without changing categories while already open.
  - Single icon-based horizontal category row (11 categories including Recently used, Kaomoji, and Symbols) with density-tuned grids (8 cols standard emoji, 3–4 dynamic cols kaomoji, 11 cols Unicode symbols).
  - Copy-and-close selection model: left-clicking an item or pressing `Enter` copies the exact Unicode sequence to the normal system `CLIPBOARD` (persisted by `kohiko-clipboard` and included in clipboard history), shows a compact transient native `"Copied to clipboard"` toast (~1.5 s, zero sound, no focus steal, non-stacking replacement ID, respects `notifications.enabled` / DND), updates the bounded local MRU recently-used list (`emoji_recent`), and closes the picker immediately while restoring previous focus. `Escape`, cancellation, and failed copies never show a success toast. Removes XTest synthetic `Ctrl+V`, Notepad auto-insertion, and transient clipboard preservation (`libxtst` / `-ldl` no longer required by `kohiko`).
  - Full keyboard navigation without `XGrabKeyboard`: selects the first available item on open with a theme-aware highlight, supports `Left`/`Right`/`Up`/`Down` respecting category-specific and variable-width kaomoji layouts, `Home`/`End`/`PageUp`/`PageDown`, auto-scrolling, `Down` from the search field into results, `Up` from row 0 back into search, safe empty-search handling, and `Enter` to copy & close.
  - Global priority `Escape` interception using a targeted `XK_Escape` grab with key-repeat suppression closes the picker without modifying the clipboard or leaking `Escape` to underlying windows; clicking outside keeps the picker open and yields focus; session lock, logout, and shutdown safely dismiss it.
- **Built-in Notepad improvements (`Super+N`):**
  - Preserves the minimal frameless scratchpad interface while upgrading rendering and editing to PangoCairo line wrapping, color emoji rendering, smooth vertical scrolling, and extended grapheme-cluster cursor editing (`TextEdit`).
  - Integrates with KohikoDE's configurable `mouse.swap` / `mouse.resize` bindings (default `Super+LMB` / `Super+RMB`, minimum `220×140`), multi-monitor dragging, debounced atomic note persistence (`notepad.txt`), and geometry persistence (`notepad_geometry`) with disconnected-monitor recovery clamping.
  - Allows global shortcuts (such as `Super+H` and `Super+N`) to dispatch while Notepad is open; keeps first-Escape priority for Emoji Picker when both are open.
- **Settings rendering fix & Input page simplification:**
  - Fix parent window black-region/full-black rendering corruption during secondary and nested modal dialogs via `UiWindow::ScopedModalParent` RAII `Expose`/`ConfigureNotify` forwarding (with explicit clip resets before `XCopyArea`) and `XSetWindowBackground` theme initialization in `SettingsWindow::ConfigureTheme()`.
  - Remove the extra `Manage shortcuts` layer from the Input settings page and display all native shortcuts (including unassigned actions and `Open emoji picker`) directly in 6 logical groups, keeping `Restore defaults`, `Advanced bindings`, existing `EditShortcut` dialog editing, conflict checks, scrolling, and global Settings search.
  - Clicking **Apply** in the keyboard shortcut editor immediately validates, checks conflicts, atomically persists only that single shortcut change, refreshes the live WM bindings via `kohikoctl reloadbindings`, updates the Settings row, and closes the dialog—without requiring the main Settings **Save** button and without committing unrelated pending Settings edits.
- **Wallpaper disappearance fix:**
  - `ImageRenderer::Render()` now decodes via `imlib_load_image_without_cache()` before creating an X11 pixmap and returns `0` on load, dimension, or X11 errors instead of returning a solid-black fallback pixmap that overwrote the active background and poisoned `WallpaperManager`'s cache.
  - Track `XConnection::ErrorCount()` / `LastXErrorCode()`, validate `m_currentRootPixmap` via `XGetGeometry` on refresh transitions, never mark `m_cacheValid` true after a failed render, and preserve the last valid root pixmap when rendering fails.
  - Publish `_XROOTPMAP_ID` (never `ESETROOT_PMAP_ID`) on the root window, recover from external root background replacement/deletion via burst-limited `PropertyNotify` handling, and refresh the root background on monitor topology and lock-screen unlock transitions without polling or periodic recomposition.
  - Expand `tests/test_wallpapermanager.cpp` with real PNG rendering, corrupt-file preservation/cache recovery, external `_XROOTPMAP_ID` replacement, and invalidated-pixmap recovery tests.
- **Default bindings & packaging:**
  - Update shipped `config/default.conf` to bind `SUPER+H emoji_toggle` and move directional focus defaults to `SUPER+LEFT/RIGHT/UP/DOWN` (existing user configs are preserved untouched).
  - Add `pangocairo` and `emoji.tsv` install rules to `Makefile` and `CMakeLists.txt`; wrap `test_wallpapermanager` and `test_uidrawing` in `env -u DISPLAY xvfb-run` so tests never depend on a live desktop `DISPLAY`; update `packaging/arch/PKGBUILD` (`pango`, `Unicode-3.0`, optdepends `noto-fonts-emoji`; no `libxtst` or `-ldl` required for `kohiko`) and `.github/workflows/ci.yml` (`noto-fonts-emoji`).
  - Add `EmojiData`, `EmojiPickerLive`, and `NotepadLive` automated regression tests and expand `TextEdit` grapheme tests.

## Version 1.0.0

Release date: 2026-12-21

KohikoDE Unified 1.0.0 promotes the physically accepted 0.23.8.3 desktop to the first stable release without changing core window-management behavior, visual design, or configuration compatibility.

- Promote accepted 0.23.8.3 (unified focus policy, Rules & Adaptive modes, smart-border preservation, lock-screen privacy, compact notifications, grouped panel & tray recovery, non-blocking IPC, and Telegram X11 enumeration compatibility) to stable 1.0.0.
- Parameterize `Makefile` and `CMakeLists.txt` with `PREFIX` (default `/usr/local`) and `LIBEXECDIR` / `KOHIKO_LIBEXECDIR` to support native Arch Linux `/usr` packaging while keeping `/usr/local` installs byte-identical.
- Install KohikoDE's MIT license and bundled Lucide/Feather notices to `<prefix>/share/licenses/kohikode/` in both Make and CMake builds.
- Update `scripts/kohiko-session` to locate the private `xdg-open` bridge under either `../lib/kohiko` (Arch package) or `../libexec/kohiko` (`/usr/local` install).
- Add a seamless wallpaper path fallback in `WallpaperManager::ResolveFor()` between `/usr/local/share/kohiko/wallpapers/` and `/usr/share/kohiko/wallpapers/` so existing user configs keep working across manual-to-package migration.
- Exclude repository-maintenance files (`AGENTS.md`, `.gitattributes`) from release source archives via `.gitattributes`.
- Add native Arch Linux packaging definitions (`packaging/arch/`), manual-to-package migration documentation, third-party license notices (`THIRD_PARTY_NOTICES.md`), and GitHub Actions workflows (`.github/workflows/`, with package and release workflows strictly manual).
- Verify against the full Make, CTest, Clang ASan/UBSan, version-consistency, mocked Arch installer, paired benchmark, and isolated disposable-root Pacman installation/upgrade/removal suites.

## Version 0.23.8.3

Release date: 2026-12-21

- Unify focus policy behind shared helpers (`FocusFollowsMouse()`, `ActiveModalWindow()`, `PointerFocusTarget()`) across `Manage`, `Focus`, `FocusNextAvailableOn`, `HandleEnterNotify`, `HandlePointerMotion`, `UpdateFocusedMonitorFromPointer`, `SyncFocusToPointer`, `ProtectPointerFocusFrom`, `HandleFocusIn`, `FocusMonitor`, `FocusMonitorCommand`, `EndFloatingDrag`, `EndFloatingResize`, `ApplyState`, `BeginPointerAction`, and lock-screen unlock.
- Fix the workspace-switching focus regression under `focus_follows_mouse=true`: `FocusNextAvailableOn` now resolves focus against the current pointer position after mapping and arranging the destination workspace, using workspace focus history as the fallback when no eligible client is under the pointer (and always in click-to-focus mode).
- Warp pointer before resolving destination focus in `FocusMonitorCommand`, preserve lock-screen and modal focus guards consistently, keep `m_lastPointerX`/`m_lastPointerY` synchronized across motion/map/sync/focus transitions, and reconcile pointer focus after floating drag/resize and un-fullscreen/un-maximize state changes.
- Expand live X11 regression coverage across `test_new_window_focus_live.py`, `test_workspace_focus_live.py`, and `test_notifications_live.py` covering the full Stage 8.3 matrix including workspace pointer moves, history fallback, keyboard directional focus, minimize/restore, move-to-workspace, close, dual-output `focusmonitor`, click-to-focus borders, inactive-workspace Discord notifications/urgency, and blocked unsolicited source-1 activation.

## Version 0.23.8.2

Release date: 2026-12-21

- Set the focused window's border color even when smart borders hide it, so the active color appears when a second tile opens.
- Apply focus-follows-mouse to timestamped startup activation after launcher selection, including application requests from FeatherPad.

## Version 0.23.8.1

Release date: 2026-12-21

- Keep keyboard focus under the stationary pointer when a newly launched application sends an untimestamped startup activation request. Restore focus before dispatching launcher selections.
- Stack managed windows below the lock cover before mapping or raising them, including when autostart runs while locked.
- Pause visible notification timeouts, queue incoming notifications and native Audio toasts while the desktop is locked, and resume delivery after unlocking.

## Version 0.23.8

Release date: 2026-12-21

- Resolve focus for newly opened windows from the actual X11 pointer when focus follows the mouse. Preserve dialogs, explicit activation and workspace focus history.
- Give the keyboard-driven window rule chooser modal focus on its target client.
- Group native panel controls at the right of third-party tray icons and keep power at the far edge.
- Preserve embedded tray windows across window manager restarts.
- Keep X11 events and other commands responsive while an IPC client is still writing its request or reading its reply.

## Version 0.23.7.2

Release date: 2026-12-21

- Publish the standard NORMAL type first for managed X11 windows with Qt's KDE frameless hint and NORMAL fallback. The change restores Telegram enumeration in the tested Discord Electron 44.13.2 runtime in both Rules and Adaptive modes while preserving both atoms.
- Expand live X11 and unit regression coverage (`test_windowclassification`, `test_native_capture_live`) verifying dialogs, utilities, notifications, docks, 3-atom lists and override-redirect helpers remain untouched and properly classified.
- Complete isolated off-screen parking and native workspace-sharing investigations (including real Telegram, Zen Browser, Electron, `ShapeInput`, `XGrabKeyboard`/`XGrabPointer`, `HandleFocusIn` child-subwindow focus escape, dual-output coordinates and XRandR screen enumeration), retain workspace unmapping, and benchmark against `0.23.7.1`. See `docs/STAGE-7.2.md`.

## Version 0.23.7.1

Release date: 2026-12-21

- Centered the lock password mask and placeholder by their rendered glyph bounds.
- Removed the 0.23.7 capture relay and added cleanup for its two known install files.
- Publish current EWMH desktop membership and clear stale ICCCM/EWMH properties when a client withdraws.
- Documented the observed Telegram metadata, X11 capture lifecycle and remaining Discord verification gaps.

## Version 0.23.7

Release date: 2026-12-20

- Added opt-in X11 monitor, window and visible-workspace previews with the active cursor theme and cooperative lock-screen exclusion.
- Redesigned the clock’s date popup, removed CPU and keyboard hover details, and adjusted right-hand panel spacing.
- Redesigned the lock screen’s typography and rounded password field, with contrast measured behind the larger clock and date.
- Sized desktop notifications from their actual message, icons and actions, with compact avatars and cached visuals.
- Synchronized X11 and EWMH focus during workspace changes, restored per-workspace focus and preserved focus on unaffected outputs.
- Added dual-output X11 capture and focus tests. Discord preview and receiver verification remain pending.

## Version 0.23.6.1

Release date: 2026-12-20

- Added live clock and date format selectors and a custom format editor.
- Added XKB layout and variant selection, structured keyboard and mouse bindings, shortcut recording and conflict checks.
- Added startup application and workspace selection, with verified tray launch support and process-tracked minimization.
- Added wallpaper previews, a local image browser and graphical monitor and workspace overrides.

## Version 0.23.6

Release date: 2026-12-20

- Center the panel clock on each output and add configurable CPU, temperature and keyboard indicators.
- Render workspace, system tray and power controls with Cairo and Lucide.
- Keep Audio, Bluetooth and Network tray popups live and preserve per-stream Audio controls.
- Select lock-clock and date colors from the rendered wallpaper behind them.

## Version 0.23.5.2

Release date: 2026-12-20

- Render native controls and popup surfaces with Cairo coverage and use cached Lucide icons.
- Serve desktop notifications over the session bus with rounded cards, application icons, images, actions and dismissal.
- Add live global and per-application notification preferences, timeout override, preview and defaults.

## Version 0.23.5.1

Release date: 2026-12-19

- Add proportional native typography, theme-derived controls and outline device icons.
- Redesign Settings pages and add a native chooser for search locations and exclusions.
- Refine the compact launcher and group device controls in Audio, Bluetooth and Network.
- Anchor keyboard-accessible device popups to their corresponding tray icons.
- Refresh native chooser, password and notification presentation.

## Version 0.23.5

Release date: 2026-12-19

- Restore the compact launcher and keep explicit dimensions. Separate application ranking from cancellable local filename queries.
- Index personal storage asynchronously with SQLite, inotify and mount notifications. Configure locations, exclusions and rebuilding in Settings.
- Add an immediate **Search files and folders** switch in **Launcher & Search**. Applications-only mode stops file work and preserves the index for resume.
- Share Unicode editing, clipboard handling, keyboard navigation and colors. Add the native HEX, RGB and HSV picker.
- Add a native Open With dialog for explicit requests, with Just Once and Always.
- Update audio sliders in place, show playback streams, defer device snapshots and confirm Bluetooth pairing and removal.
- Validate SQLite in the existing read-only installer preflight.

## Version 0.23.4

Release date: 2026-12-19

- Publish launcher results independently from the file scan and refresh open views after app changes.
- Search localized and original names, desktop IDs and keywords with Unicode folding and stronger exact-match priority.
- Resolve layered icon themes and physical sizes. Rasterize visible icons off the X11 thread with bounded caching and live invalidation.
- Reuse a backing pixmap, clip text, preserve icon aspect and restore only the blinking caret. Keep navigation within visible rows.
- Exercise one-time and remembered file choices through the existing Open With interface.

## Version 0.23.3

Release date: 2026-12-18

- Share desktop ID discovery, localized metadata, Flatpak exports, icons and incremental cache refresh between the launcher, Settings and Open With.
- Add Default Applications and `kohiko-open` for MIME types, external links, explicit handler selection, registered actions and D-Bus activation.
- Publish the X11 session environment to activation services and route ordinary session calls to xdg-open through a private bridge. Preserve explicit user defaults and custom openers.
- Keep Arch dependency checks local and test the separation of build and install targets.

## Version 0.23.2

Release date: 2026-12-18

- Order overlapping floating clients by their geometry and stable focus history. Keep dialogs above their parents across workspace and mode changes.
- Handle maximization, fullscreen, activation and iconification through shared X11 state and input routing. Restore the original floating rectangle or BSP slot.
- Remember manual floating sizes across sessions in both modes. Match application, instance, role and type. Use `kohikoctl preferences` to inspect, edit and reset stored preferences.
- Learn workspace, monitor, mode, size, floating alignment and relative tiled placement independently from recent manual choices. Keep the existing class data compatible and manual rules separate.
- Added Xvfb tests for real focus, stacking, geometry and input delivery. Retained the local-only Arch installer checks.

## Version 0.23.1

Release date: 2026-12-18

- Removed package transactions from the Arch installer after a server-only Xorg upgrade disrupted graphical input. Dependencies are provisioned separately. Run `scripts/install-arch.sh --check` for a read-only report.
- Added local dependency, Xorg and build checks before installation, plus mocked installer tests in Make and CTest. See [the incident report](docs/INSTALLATION-INCIDENT.md).

## Version 0.23.0

Release date: 2026-12-18

- Combined Rules 0.22.1 with the clipboard keeper and Adaptive 0.21.13. Settings now selects Rules or Adaptive live. The mode persists in the existing config.
- Kept window rules and the workspace, monitor, session and BSP machinery shared. Preserved per-client Adaptive votes across switches and cleared them on unmanage.
- Replaced the old deletion of Adaptive settings and data with backed-up migration. Added bounded numeric validation and private atomic writes.
- Preserved the candidate config and state path overrides. Retained the standalone clipboard keeper and removed duplicate owner polling on XFixes.
- Fixed native UI font teardown and missing test link dependencies. Added mode switching, migration, lifecycle and native app regressions. Removed the obsolete prohibition on Adaptive code.
- Excluded nested sessions, transfer bridges and private input experiments. See ARCHITECTURE.md and TESTING.md for scope and limitations.

## Earlier Rules history

## Clipboard keeper patch (based on Rules 0.22.1)

- Added standalone `kohiko-clipboard` X11 session manager: clipboard retention
  after the copying application exits; common text/image/file-reference MIME
  targets, XFixes notifications, INCR, CLIPBOARD_MANAGER SAVE_TARGETS.
- Added 20-item RAM-only clipboard history with `--history`, `--pick`,
  `--status` and `--clear` commands; no disk persistence of copied contents.
- Added XDG autostart and Make/CMake install support without modifying WM
  input handling. Added controlled Xvfb owner-exit and INCR regression tests.

## Version 0.22.1

Release date: 2026-10-29

Kohiko Rules - the 0.22.0 line (explicit Window Rules; nothing learns
from where you put windows). A fix-and-polish release: independent rules
for a browser and its Picture-in-Picture window, the Launcher and
workspace switching, the native tray apps, and floating-window stacking.
No setting was added or removed, existing `windowrule=` lines behave as
before, and no adaptive placement came back.

### Fixed
- **A browser and its Picture-in-Picture window can now have independent
  Window Rules - through the normal dialog and Settings, not only by
  hand-editing.** The matching engine was already correct (a role/type
  rule only matches a window that really has that role/type; the more
  specific rule wins whatever the file order). The two windows collided
  in the *user-facing* layer: the shipped `Super+Shift+W choose_window`
  binding opened the dialog with no way to say *which windows* the rule
  was for, so it always edited the single application-wide
  `app:zen` rule - from the normal window and from the
  Picture-in-Picture window alike, each overwriting the other. Choosing
  a kind existed only as a `--scope` command-line option / a
  `choose_window role` binding that no default config had; the dialog
  showed neither the window's role/type nor the selectors it was about
  to write; and Settings had no role/type cells at all. Now:
  - The dialog has an **Applies to** row - `All windows`, `role <R>`,
    `type <T>`, `role <R> + type <T>`, offered according to what the
    window actually declared - and shows the window's class, instance,
    role and type plus the exact selectors being written
    (`Rule matches: app:zen role:PictureInPicture ...`), updating as you
    change the kind. Each kind keeps its own saved values; **Save and
    Reset act on the selected kind only** and never touch another kind's
    rule or the application-wide one. It opens on the rule that applies
    to the window (the most specific saved one); if the application
    already has role/type rules and this window's kind has none, on that
    window's own role rather than on the application-wide rule;
    otherwise on `All windows`, as before.
  - **Settings > Window Rules** has a `role:` cell and a `Type:` button
    per rule (and a `Window kind:` caption), so a normal-window rule, a
    Picture-in-Picture rule and an application-wide rule can be created,
    edited and deleted there. Editing any other cell keeps the rule's
    role and type; deleting one rule leaves the others.
  - Kohiko now re-reads a window's `WM_CLASS`, `WM_WINDOW_ROLE` and
    `_NET_WM_WINDOW_TYPE` when the client changes them, and again when
    the dialog is opened for it. It used to keep the values it saw when
    the window first appeared, so a dialog could be opened with a stale
    role. (Rules themselves are still decided once, when a window is
    first managed - a window is not moved because its role changed
    later.)
  - `WM_WINDOW_ROLE` written with a trailing NUL byte (some toolkits do)
    no longer yields a role that differs invisibly from the one in a
    rule.
  - Diagnosis: `kohikoctl clients` and `kohikoctl activewindow` now
    report each window's `role` and `type` (what Kohiko read from X11),
    and the log says which rules matched a newly managed window and
    which rules written for the same application did *not* (a role/type
    mismatch is the usual reason), e.g. `window 123 (class "zen",
    instance "Toolkit", role "PictureInPicture", type "utility") matched
    2 window rule(s), least specific first: ...`.
- **Floating windows no longer vanish under a tile you carried across
  them.** Dragging a tiled window (Super+drag) raises it above everything
  so it can be carried; when it was dropped with no swap target - on its
  own slot, on a gap, on a floating window - the snap-back never restacked
  it, so it stayed above every floating window it overlapped. The floating
  window's geometry had not changed and it came back the moment anything
  else triggered a layout (a workspace switch, another window opening),
  which looked like a repaint bug. It was stacking: the tile is now put
  back under the floating tier at the drop (one `ConfigureWindow`, no
  round trip, no floating window touched). Along the way the floating
  windows now keep a stable order of their own (most recently raised on
  top) instead of being re-raised in repository order on every layout -
  two overlapping floating windows used to swap places on a workspace
  round trip - and Super+drag grabs the floating window that is actually
  on top.
- **Global shortcuts work while the Launcher is open.** SUPER+3 typed a
  "3" into the Launcher instead of switching workspace: every key press
  was offered to the Launcher first, including the shortcuts Kohiko had
  grabbed. A key that is one of your configured `bind=` shortcuts now goes
  to Kohiko; everything else - digits, letters, Enter, Escape, arrows -
  is still the Launcher's.
- **The Launcher follows a workspace switch.** Switching workspace with it
  open keeps its query, selection and keyboard focus, moves it to the
  monitor that is focused now, and - this was the stale state - gives
  focus back, when it closes, to a window on the workspace you are on, not
  to the (now hidden) window from where it was opened. A window started
  from the Launcher opens on the workspace you are on when the window
  appears (never on the Launcher's original one); an explicit
  `workspace:` Window Rule still wins.
- **The Launcher launches exactly what Enter accepted.** The selection is
  captured once as an immutable `LaunchRequest` (command/path as values)
  and submitted exactly once; nothing typed afterwards can change it.
- **Taskbar workspace numbers are clickable.** Left-click number N =
  workspace N, through the same transition as SUPER+N (an open Launcher
  follows). Hit boxes tile the strip exactly (`BarLayout.h`, shared by
  drawing and hit testing); right/middle clicks and clicks beside the
  numbers do nothing.
- **Native tray icons share one mouse contract**: left click opens or
  raises the main window, right click opens the quick-action menu
  (`TrayInteraction`). Network and Bluetooth had the two swapped relative
  to audio. Also: a tray menu action no longer runs while the menu still
  holds the pointer and keyboard grabs (a slow action froze the whole
  desktop's input with the menu on screen); the menu is kept on screen and
  is not shown if it cannot take the pointer; a quick second click on the
  icon no longer runs the menu's first item; the single-instance lock is
  atomic (`flock`) - eight simultaneous starts used to occasionally leave
  two instances, and three quick clicks on a tray icon started three
  processes; the tray no longer leaves its icon blank for up to a timer
  interval after a menu closes (events parked in Xlib's queue by an X
  round trip in a timer callback were only noticed after the next
  `poll()` wake-up).
- **Native control windows stay usable during slow operations.**
  Bluetooth pair/connect/forget/trust/power/scan and NetworkManager
  connect/disconnect/VPN/radio/scan ran as synchronous D-Bus calls on the
  window's event loop (a Bluetooth connect can take 15 s, pairing 30 s;
  connecting to a Wi-Fi network reads every saved profile and may wait on
  a keyring prompt) and swallowed every error. They now run on worker
  threads with private D-Bus connections (`OperationWorker`,
  `DBusOperationQueue`), complete through an eventfd the loop already
  polls (no timer), show "Working..." and disable the control meanwhile,
  refuse a duplicate of an operation already running, and report failures
  on the device/network and as a desktop notification. The adapter/radio
  controls run on their own lane so a connect never delays them. Closing
  the window never waits for a running operation. PipeWire (audio) was
  not the problem: its operations are already asynchronous and
  fd-driven.
- `UiWindow::Run()` only looked at Xlib's event queue after `poll()`
  reported new socket data, so a close request (or move/resize) parked
  there by an X round trip inside a timer/fd callback was ignored until
  some unrelated event arrived. It now drains the queue before blocking
  as well, and timer waits are rounded up to a whole millisecond (they
  were truncated, so the loop spun for up to 1 ms before every timer).
- The audio window's notification ticker (100 ms) now runs only while a
  toast is on screen instead of for the life of the window; Bluetooth and
  Network windows' 300 ms rebuild timers likewise exist only while a
  rebuild is pending.

### Added
- **Window Rules can target one kind of window of an application**: new
  `role:` (exact `WM_WINDOW_ROLE`, case-insensitive) and `type:` (primary
  `_NET_WM_WINDOW_TYPE`) selectors, e.g.
  `windowrule=app:zen role:PictureInPicture mode:floating`. A rule asking
  for a role/type the window lacks never matches (it is not widened into
  an application-wide rule). Matching rules apply least specific first
  (by number of selectors; equally specific ones in file order) and each
  property comes from the most specific rule that sets it, so the order of
  the lines never decides between a role rule and the plain `app:` rule,
  and a specific rule that leaves a property at Default inherits it from
  the less specific one. `kohiko-choose-window` also takes `--role R
  --type T --scope app|role|type|role+type` for scripting. Existing rules
  are unaffected. (A `role:` selector used to be rejected as unsupported,
  so a line using one was skipped; it now takes effect.)
- `kohikoctl launcher` (read-only): whether the Launcher is open, its
  query, selection, position and the workspace you are on.
- Tests: the real chooser dialog driven with real (XTEST) key events under
  Xvfb for the two Zen window kinds (`tests/test_zen_chooser_dialog_live.sh`),
  the Settings editing model (`tests/test_windowruledraft.cpp`), kind
  selection and per-kind save/reset in the chooser model, precedence and
  mismatched-metadata cases in `tests/test_windowrule.cpp`, a late role
  change and the rule-match log in `tests/test_zen_window_rules_live.sh`,
  and `tests/test_version_consistency.sh` (the version in `Version.h`,
  the newest changelog heading, the README's current-version line and the
  startup banner must agree). Earlier in this release: real XTEST input
  and an X-server-side probe (stacking order, pixels, grabs) for the
  live tests, a scripted fake D-Bus for the native apps, and regression
  tests for the fixes above.

### Known limitations and how this release was verified
- **Not verified against a real Zen Browser.** The two window kinds are
  reproduced by synthetic X11 clients carrying exactly the properties
  collected from a real Zen on Arch/KohikoDE (`WM_CLASS` `Navigator`/`zen`
  with role `browser`, type normal; `Toolkit`/`zen` with role
  `PictureInPicture`, type utility). That shows Kohiko handles windows
  with those properties correctly; it does not show that Zen presents
  them to the window manager at the moment of mapping. To check a real
  window: `xprop WM_CLASS WM_WINDOW_ROLE _NET_WM_WINDOW_TYPE` (click it),
  or `kohikoctl clients` / the log lines above for what Kohiko read.
- Everything was tested under Xvfb with synthetic clients and mock
  services (a scripted fake D-Bus, no real BlueZ/NetworkManager/PipeWire),
  on a single virtual screen. Real Bluetooth hardware, a real
  NetworkManager, a real PipeWire graph and multi-monitor behaviour were
  not exercised. In the build environment used (no Xft/Imlib2/PAM
  development files, no network) the font and image libraries were
  replaced by stubs that draw nothing, so how the dialog and Settings
  *look*, and the eight pixel checks of the taskbar workspace-number
  test, were not verified there; the same eight checks fail identically
  on the unmodified 0.22.0 source in that environment.
- The Settings editor's behaviour is covered at the editing-model level
  (`WindowRuleDraft`); its window is not driven by an automated test, only
  started and left running under Xvfb. The chooser dialog's key handling
  is driven end to end; its drawing is not checked.
- Rules are decided when a window is first mapped; changing a rule does
  not move windows that are already open, and a window that changes its
  role afterwards is not re-placed.
- Equally specific rules that both match (say `role:` and `type:` alone)
  are ordered by file position, the later line winning per property.
  The legacy `nofullscreen` word is cumulative across matching rules: a
  more specific rule cannot lift it.
- Clearing the `role:` cell of a rule in Settings is an explicit edit and
  turns it into a rule for every window of the application (the
  `Window kind:` caption says so as you do it).

## Version 0.22.0

### Changed (behaviour change - please read)
- **Adaptive placement has been removed and replaced by explicit
  Window Rules.** Kohiko no longer learns anything from where you put
  windows. The old system counted how often you moved an application to
  a workspace or side by hand (3 votes at a 70% share was enough) and
  then placed its windows there automatically - which could turn a
  temporary, one-off move into a permanent placement, with no way to
  see or change why. `PlacementHabitStore` and everything that fed it
  or read it are deleted (`include/PlacementHabitStore.h`,
  `src/PlacementHabitStore.cpp`, `tests/test_placementhabits.cpp`, the
  `general.adaptive_placement` setting, the vote calls in
  `SwapWindows()`/`MoveFocusedToWorkspace()`, the prediction in
  `Manage()`).
  - Moving, dragging, resizing, swapping a window or sending it to
    another workspace is now always just that one action. It never
    creates, changes or removes a rule.
  - **Migration.** On the first start Kohiko deletes the old
    `$XDG_DATA_HOME/kohiko/placement_habits` file and removes
    `general.adaptive_placement` from `kohiko.conf` (the previous config
    is saved to `kohiko.conf.bak` first; each removal is logged). The old
    data is deliberately **not** converted into rules: it recorded
    accidents as much as intentions. Nothing replaces it automatically;
    write the rules you want (below).
  - A `bind=SUPER+SHIFT+W choose_window` line is in `config/default.conf`.
    The config migration only adds missing *settings*, never
    keybindings, so an existing config needs that line added by hand.

### Added
- **Explicit window rules** - `windowrule=` was extended, not
  duplicated. A rule is whitespace-separated `key:value` tokens in any
  order, with at least one selector and one property:
  - selectors: `app:<key>` (exact, case-insensitive match on the
    window's `WM_CLASS` class, falling back to its instance only if the
    class is empty - what the dialog writes), and the existing
    `class:`/`instance:`/`title:` substring selectors;
  - properties, each optional and independent: `workspace:<N>`,
    `horizontal:left|right`, `vertical:top|bottom`,
    `mode:tiled|floating|fullscreen`.
  - Every legacy form still parses (`tile`, `float`, `fullscreen`,
    `nofullscreen`, `workspace:N`, selectors in any order, a trailing
    `# comment`).
  - Several matching rules are applied least- to most-specific (number
    of selectors), ties in file order, later overriding earlier per
    property - so a general app rule plus a `class:`+`title:` rule for
    one window of it compose. Matching/resolution is a pure function,
    `ResolveWindowRules()` in `WindowRule.cpp`.
  - Parsing is strict: an unknown key, a bad value, no selector or no
    property is skipped with a logged warning instead of being applied
    in part. (A bare `windowrule=tile` used to be accepted by nothing in
    particular; one with an unsupported selector such as `role:` used to
    silently apply to *every* window of the class.)
  - Position: `horizontal:`/`vertical:` walk a newly opened tiled window
    toward that edge by swapping with its neighbours (the mechanism the
    old nudge used); a floating window is placed flush to that edge of
    the screen. Fixed along the way: that walk read neighbours before
    the layout had been computed, so for a freshly opened window it
    found none and silently did nothing - the old adaptive nudge's
    position half could never actually have moved a new window.
- **`kohiko-choose-window`** and the `choose_window` command
  (`Super+Shift+W`, or `kohikoctl dispatch choose_window`): a small
  keyboard- and mouse-driven dialog for the focused window's
  application - Workspace, Horizontal, Vertical, Mode, each with an
  explicit Default - that opens on the saved rule and can Save, Cancel
  or Reset (delete) it. A plain X11/Xft program like `kohiko-settings`
  (not the D-Bus/PipeWire `Ui*` toolkit), so it exists on every
  install. Also `--list`, `--show`, `--set "..."`, `--delete` for
  scripting, built on the same `WindowRuleStore` code. It never creates
  a config (one fabricated from scratch has no `bind=` lines and would
  remove every keybinding) and edits only its own `app:` line, leaving
  every other line byte-for-byte alone.
- **Settings reorganised** so each tab has one responsibility:
  - **Autostart** (new tab): everything that launches programs -
    `auto_start_programs` (moved out of General) and the per-workspace
    `workspace<N>=` fields (moved out of Workspaces).
  - **Workspaces**: just `workspace.count`.
  - **Window Rules**: the rules, now a two-line row per rule
    (application/instance/title, then Workspace and click-to-cycle
    Horizontal/Vertical/Mode buttons), plus `session.restore_priority`
    (moved out of General). A rule Kohiko would refuse to load is
    flagged with the parser's own error message (the editor validates
    with `WindowRule::Parse()`, so the two can never disagree).
  - Removed: `general.adaptive_placement`. Help texts rewritten to say
    what each setting does and does not do.

### Fixed
- **Qt applications (FeatherPad, Telegram, ...) appeared 2-3 seconds
  after launch.** Measured with a real FeatherPad (Qt 5.15) under a real
  `kohiko`: window creation to map was **2273, 2378, 2374 ms**; now
  **104, 105, 104 ms**. Root cause: `Manage()` holds back any window
  carrying `_XEMBED_INFO` for a possible tray-dock request (added in
  0.20.4, correctly, to stop genuine tray icons flashing as a full tile).
  But every Qt top-level window carries that property (a FeatherPad main
  window does) and none of them dock, so every Qt window paid the full
  deadline - a fixed 2 s that was only checked on the ~1 Hz `Tick()`,
  i.e. 2-3 s. Not an X11 round trip, `XIfEvent`, polling or retry loop:
  a plain deadline plus tick quantization.
  - The deadline is now `kXEmbedDockGrace` = 100 ms and is serviced by
    `EventLoop::Run()` itself (`NextXEmbedDeadline()` folded into the
    `select()` timeout via `TickSchedule::EarliestWake()`), not by
    `Tick()`. A one-shot wakeup that exists only while such a window is
    pending - no new timer, idle wake-ups unchanged (measured 1.6-1.7/s
    for `kohiko`, 0.5/s for `kohiko-audio-tray`, identical to 0.21.4).
  - The tray fix is not reverted: real GTK3 (`GtkStatusIcon`) and Qt tray
    icons dock without ever reaching this branch (dock-before-map, or
    override-redirect), and a client that maps first and docks a moment
    later is still docked with no root-level map ("flash"), including one
    40 ms late; one arriving 400 ms late is still docked and visible
    (it may flash once - the reverse-race path in `HandleClientMessage()`).
- **Tray icons redrew up to ~2 s late, or never.** `TrayIconClient::
  Redraw()` queued its drawing in Xlib's output buffer and `Run()` then
  blocked in `poll()` on the raw socket, which does not flush Xlib; the
  redraw reached the X server only at the next unrelated wake-up
  (`XPending()` flushes as a side effect). For `kohiko-audio-tray` that
  was its 2 s PipeWire-reconnect timer. The detection side was fine
  (`PipeWireClient::Iterate()` is non-blocking and notifies
  synchronously); the 100 ms ticker removed in 0.21.4 had been masking
  this. Measured with the real `TrayIconClient` docked in a real tray,
  state change to visible pixels: **31-1851 ms (median 590 ms)** with a
  2 s timer registered and **never** with no other wake-up; now
  **0.1-1.4 ms** both ways. Fix: one `XFlush()` at the end of
  `Redraw()`. No polling, no timer.
- **Duplicate launches at startup.** The same program could start
  twice. Reproduced: the shipped config launches `zen-browser`,
  `discord Telegram` and `steam` from `workspace<N>=` lines, while the
  config migration appended the *schema default* for a missing
  `auto_start_programs` - `Telegram discord zen-browser flameshot` - so
  Telegram, discord and zen-browser each started twice. Three
  mechanisms (`workspace<N>=`, `auto_start_programs`, XDG autostart) ran
  as three unrelated loops with no knowledge of each other. Now
  `PlanAutostart()` (`AutostartPlan.cpp`) merges them: one launch per
  program across mechanisms, the most explicit wins (`workspace<N>=` >
  `auto_start_programs` > XDG), each skipped duplicate is logged;
  duplicates *within* one mechanism are honoured (no global dedup by
  name). The schema default is now `flameshot`, matching
  `config/default.conf`, and a test compares the two.
- **Restarting Kohiko relaunched every autostart program.**
  `kohiko-session` restarts `kohiko` after a crash inside the same X
  session, and each start ran the whole list again on top of the running
  applications. Autostart now runs once per login session (a marker on
  the X root window, keyed on `$XDG_SESSION_ID`).
- **A new window could inherit a dead window's placement.** Session
  Restore matched saved records by the bare X11 window id, which X11
  recycles (the same client got window `0x200001` on three launches in a
  row) and which were never expired - so after one restart any new
  window landing on a recycled id inherited a dead window's workspace/
  floating/fullscreen state, and with `session.restore_priority=session`
  even overrode its window rules. A record now applies only to a window
  that existed when Kohiko started, and only once.
- `config/default.conf` shipped `session.restore_priority=session`
  although the setting's own default and recommendation is `config`, so
  a fresh install let a saved session outrank an explicit rule. It now
  ships `config` (existing configs keep their value).
- **`kohikoctl dispatch exec ...` did not return until the launched
  program exited** (measured 6013 ms for a 6 s program): `IPCServer`
  created its sockets without `SOCK_CLOEXEC`, so every program Kohiko
  spawned inherited the IPC listener and the live client connection.
  Now 12 ms. (Needed for `kohikoctl dispatch choose_window`.)
- A newly opened floating window now comes to the top, and the focused
  floating window is raised last in each arrange pass - stacking among
  floating windows had been decided by hash-table iteration order, so
  the rule dialog could open hidden behind the very window it was for.

### Tests
- New: `test_windowrule` (86), `test_windowrulestore` (42),
  `test_autostartplan` (28), `test_choosewindowmodel` (40),
  `test_no_adaptive_placement.sh` (structural guard), live end-to-end
  `test_window_rules_live.sh` (63), `test_autostart_live.sh` (21),
  `test_session_restore_live.sh` (6), `test_tray_redraw_latency.sh` (2),
  plus new checks in `test_configmigration` and `test_eventloop`.
- Replaced: `test_placementhabits` (deleted with the feature);
  `test_xembed_dock_timeout.sh` is now `test_xembed_dock_grace.sh` - the
  old script asserted the 2 s hold as correct behaviour.
- Each regression test was run against the 0.21.4 binaries and fails
  there for the right reason (e.g. FeatherPad-style window mapped after
  2831 ms vs 103 ms; learned window opens on workspace 3 and writes
  `placement_habits`; Telegram/discord/zen-browser launched twice).

### Known limitations
- A position rule only reorders a window among the tiles that already
  exist (a lone window has nothing to move), and moving it displaces its
  neighbours, as a manual `Super+Shift+h/j/k/l` would.
- Two differently named launchers for one application (`Telegram` and
  `telegram-desktop`) are not recognised as the same program by the
  autostart plan.
- Verified under Xvfb and real Qt/GTK clients, not yet on a physical
  display (see the final report for what to run).

## Version 0.21.4

Release date: 2026-09-26

### Fixed
- **Idle `kohiko-audio-tray` woke its whole process roughly 10 times a
  second, forever** - confirmed live via `strace` on a real machine: a
  `poll()`+`recvmsg()` cycle repeating every ~100ms with nothing at all
  going on, while `kohiko-network-tray` and `kohiko-bluetooth-tray`
  (otherwise built on the exact same `TrayIconClient` event loop) sat
  correctly idle, waking roughly once every two seconds. Root cause,
  mapped directly to source: `tools/kohiko-audio-tray.cpp` registered
  `tray.SetInterval(100, [&]{ notifications.Tick(); })` once,
  unconditionally, at startup, for the entire process lifetime - a
  cadence that's only actually needed for the ~2.5 seconds a device-
  connect/disconnect toast notification is showing, which is the
  overwhelming minority of an idle tray icon's runtime. Confirmed *not*
  to be PipeWire's own protocol or event loop: `PipeWireClient`
  registers no timer of its own anywhere in it.
  - `TrayIconClient` gained a way to actually cancel a previously-
    registered interval: `SetInterval()` now returns an opaque
    `TimerId`, and a new `CancelInterval(id)` stops it for good. Timers
    cancelled from inside another timer's own callback (the real case
    this exists for) are marked, not erased, until the current firing
    pass finishes - erasing mid-iteration would invalidate `Run()`'s
    own reference into the timer list it's in the middle of walking.
  - `kohiko-audio-tray.cpp` no longer starts the 100ms ticker at
    startup. It starts only the first time `NotificationCenter::Post()`
    actually creates a toast, and the ticker cancels itself the moment
    `NotificationCenter::HasActive()` goes false again - so an idle
    audio tray now registers nothing shorter than the existing 2000ms
    PipeWire reconnect-retry timer, matching network/bluetooth's own
    profile, and only tightens to ~100ms for the brief window a toast
    is actually alive.
  - No change to PipeWire's own dispatch (`WatchFd`/`Iterate()`), the
    XEmbed/rendering fixes from 0.21.2/0.21.3, or either of the other
    two tray tools.
  - New regression coverage in `tests/test_trayiconclient_timers.cpp`:
    measures real wall-clock time spent inside a single `Run()` call
    (not just a call-count assertion) to prove the loop genuinely
    blocks for the full ~700ms of an idle window rather than waking
    every ~100ms, then wires up the exact real `NotificationCenter` +
    `TrayIconClient` combination `kohiko-audio-tray.cpp` itself uses to
    confirm the ticker starts only on `Post()` and stops itself once
    the toast expires - proven, against a version with the ticker
    registered unconditionally the old way, to fail specifically at
    the "never started before anything is posted" assertion.

## Version 0.21.3

Release date: 2026-09-24

### Fixed
- **Kohiko's own tray icons went blank immediately after their own popup
  closed** - confirmed live: the icon glyph disappeared completely,
  leaving only the correct (0.21.2-fixed) background, and stayed that
  way until some later, unrelated interaction with the icon (e.g.
  opening its full GUI window instead of the small popup) happened to
  restore it. Root cause was two compounding issues, both in the path
  between `TrayIconClient` and the `PopupMenu` each tray tool opens on
  click:
  - `PopupMenu::Show()` runs its own blocking loop
    (`XNextEvent(display, ...)`) directly on the same shared X
    connection as the tray icon's own window, with no filter for which
    window an event actually belongs to. An `Expose` for the tray icon
    - the ordinary result of the popup (which necessarily overlaps the
    icon it dropped down from) being destroyed and uncovering it again
    - arriving while `Show()`'s loop still owned the connection was
    silently misattributed to "the popup needs a redraw" and lost for
    good, along with whatever else needed the icon to actually redraw.
  - `TrayIconClient::Run()`'s event loop only checked `XPending()` when
    `poll()` reported its raw connection fd as readable - but Xlib
    keeps its own internal event queue in front of that fd, and any
    blocking round-trip call anywhere in the process (`XGetImage`,
    `XQueryPointer`, `XGrabPointer`, and so on - including ones deep
    inside `PopupMenu::Show()`'s own cleanup) can silently drain bytes
    off the socket and park unrelated events there as a side effect,
    invisible to `poll()`. An event stranded that way stayed stranded
    until some *unrelated* later socket activity happened to wake
    `poll()` again for a different reason - exactly the "another click
    restores it" symptom reported live.
  - Fixed both, independently: `PopupMenu::Show()` now waits
    specifically for events addressed to its own window (`XIfEvent`
    with a window-matching predicate) rather than blindly acting on
    whatever `XNextEvent()` hands back next, so anything else is left
    exactly where it is in Xlib's queue - not consumed, not reordered -
    for whoever reads the connection next. `TrayIconClient::Run()` now
    checks `XPending()` unconditionally on every loop iteration, rather
    than only when `poll()` reported new socket data, so anything left
    waiting there is never more than one iteration from being noticed.
  - Also fixed, from the same investigation and confirmed independently
    harmless to this specific bug: `SystemTray::Reposition()` called
    `XMoveResizeWindow()` on the tray container unconditionally on
    every single Bar redraw, identical geometry or not. Given its own
    change-detection guard, matching the pattern `Bar::Redraw()`
    already uses for itself, to stop the redundant X11 traffic.
  - No change to the XEmbed dock handshake, the fallback-glyph
    behaviour, icon lookup/resolution, SVG rasterization, or 0.21.2's
    background fix itself - all confirmed correct and untouched.
  - New regression coverage in `tests/test_trayiconclient.cpp`: opens a
    real `PopupMenu` from a real click on a docked `TrayIconClient`,
    positioned so it does *not* overlap the icon (isolating the
    mechanism from the popup's own, separate cover/uncover cycle),
    clears the icon's window and delivers a synthetic `Expose` for it
    while the popup's loop is confirmed still running, then dismisses
    the popup and confirms the icon's glyph is back - proven to fail
    against the pre-fix code and pass against the fix, run repeatedly
    for determinism.

## Version 0.21.2

Release date: 2026-09-22

### Fixed
- **Kohiko's own tray icons (`kohiko-audio-tray`, `kohiko-network-tray`,
  `kohiko-bluetooth-tray`) rendered on a small, visibly wrong-coloured
  square on the real desktop**, distinct from the Bar's own actual
  background - easy to mistake for the unrelated 0.20.8 fallback-glyph
  finding, but confirmed (matching the reported screenshots pixel-for-
  pixel) to be a different mechanism: every one of these three tools'
  `DrawCallback`s painted their window's background with
  `tray.Theme().background` - `UiTheme::Default()`'s own hardcoded
  constant (`0x121318`), which this codebase deliberately does not read
  from config (see `UiTheme.h`'s own comment on why) - rather than
  whatever the Bar's own, actually-configured `bar.background` is
  (`0x1e1e2e` by default). A standalone control-panel window
  (`AudioWindow` and friends) not matching the Bar exactly is fine and
  intentional; a tray icon reparented flush against the Bar itself is
  not the same case, and the two only ever looked the same on a desktop
  where both constants happened to coincide.
  - `TrayIconClient::Create()` now gives its window a `ParentRelative`
    background instead of a solid fill of its own, so it always shows
    whatever its real parent - the tray host's container, itself
    already `ParentRelative` all the way up to the Bar's own real
    `background_pixel` (see `SystemTray.cpp`) - actually has, and keeps
    tracking it live across a `bar.background`-changing config reload
    with no extra work.
  - `TrayIconClient::Redraw()` (now public - see below) explicitly
    clears to that background before every draw, since this can just
    as easily run from a state-change `RequestRedraw()` with no real
    `Expose` behind it at all as from a real one.
  - All three tray tools' `DrawCallback`s no longer paint their own
    background fill at all - `Redraw()` above already has.
  - No change to the fallback-glyph behaviour itself (`DrawText()`),
    the XEmbed dock handshake, icon lookup/resolution, or SVG
    rasterization - all confirmed correct and untouched; see this
    fix's own investigation notes for how each was ruled out.
  - `TrayIconClient::Redraw()` moved from private to public, so it can
    be triggered synchronously (a test included) without going through
    `Run()`'s blocking event loop.
  - New regression coverage in `tests/test_trayiconclient.cpp`: docks a
    real `TrayIconClient` window into a hand-built stand-in for a real
    Bar/tray-container pair whose background is deliberately *not*
    `UiTheme::Default()`'s constant, and confirms the docked window's
    own background matches the stand-in Bar's real colour - both at
    dock time and after that colour changes live, with no re-dock.

## Version 0.21.1

Release date: 2026-09-21

### Fixed
- **`configure-console-autologin` accepted anything at all for the
  console name, with no validation.** Found from real-machine testing
  of 0.21.0: a user typed their account password into the "Console
  tty" prompt by mistake, and the tool accepted it without complaint -
  interpolating it verbatim into a systemd unit instance name (part of
  a directory path under `/etc/systemd/system/`, world-readable by
  default) and into the appended profile block's own content. `--undo`
  afterward only cleans up the exact tty value it's given, so running
  it with the correct `tty1` (having caught the mistake and re-run
  correctly) left the mis-named directory from the first attempt
  behind on disk. This is a real credential-exposure defect, not a
  cosmetic one, and is being disclosed as such: **anyone who ran
  0.21.0's `configure-console-autologin` and typed anything other than
  a plain `ttyN` value into that prompt should check
  `/etc/systemd/system/` for a leftover `getty@<unexpected-name>
  .service.d` directory and remove it, and should treat whatever they
  typed there as compromised.**
  - New `ConsoleAutologinConfigurator::LooksLikeConsoleTty()`: strict
    "`tty` followed by one or more digits and nothing else" validation,
    since that's genuinely the only thing a systemd virtual console is
    ever named. `Configure()` now refuses anything else outright, and
    `tools/kohikoctl.cpp` checks it immediately after the prompt too -
    before ever computing or printing a preview built from the value,
    so a bad entry is rejected on the spot rather than surviving all
    the way to a confirmation screen someone might click past.
  - 9 new checks covering the validator itself (accepts `tty1`/`tty12`/
    `tty0`; rejects empty, `tty` with no digits, trailing non-digit
    junk, uppercase, an embedded space, and an arbitrary non-tty string
    standing in for "something mistyped into this prompt") plus
    `Configure()` refusing outright for a bad value and creating
    nothing at all - not even the drop-in directory named after it.
  - Reproduced the actual real-world sequence directly against the
    compiled `kohikoctl` binary (an arbitrary non-tty string at the
    prompt) and confirmed it now stops immediately, before touching the
    filesystem at all, rather than only asserting this from the unit
    tests.
- **The same real-machine run also surfaced a second, unrelated gap**:
  the reporting user's `~/.bash_profile` already had its own
  hand-written, unmarked `exec startx` guard from before this feature
  existed, so `configure-console-autologin` (only ever having checked
  for its *own* marker) appended a second, differently-worded one on
  top - harmless in practice (the first one already unconditionally
  reaches `exec startx` first, making the second dead code), but a
  needless, confusing duplicate. New
  `ConsoleAutologinConfigurator::ProfileAlreadyAutostartsX()` checks
  for the plain substring `exec startx` anywhere in the profile,
  separately from the marker-based check. When it's true, `Configure()`
  now skips appending its own block - leaving that existing setup
  completely untouched - while still writing the getty drop-in, since
  the autologin half is genuinely new and worth doing either way; it
  only refuses outright (as before) when its *own* marker is already
  present (`ProfileHasBlock()`), meaning there's nothing left to do at
  all. `--undo` correspondingly only ever removes a block bounded by
  Kohiko's own markers - a pre-existing, unmarked block was never
  something it could find in the first place, so it was never at risk
  of being removed by this. 4 new checks cover, by name: an existing
  equivalent block present (getty added, profile left byte-for-byte
  untouched, no marker added), no existing block at all (the marker
  block *is* added, per the existing 0.21.0 coverage), and `--undo`
  after the skip case (removes only the getty drop-in, the pre-existing
  user block still completely untouched afterward).
  - Total: 86 checks in `test_consoleautologinconfigurator.cpp`, up
    from 64 at 0.21.0.

## Version 0.21.0

Release date: 2026-09-20

### Added
- **Console autologin: `kohikoctl configure-console-autologin`** - the
  counterpart to 0.20.0's `configure-autologin` for a machine with no
  display manager at all, running Kohiko via a plain console `login:`
  prompt plus `startx` by hand. `AutologinConfigurator`'s own
  `DisplayManager::None` case has documented this as "a real
  alternative [it] doesn't attempt to automate" since it was written;
  this closes that specific, previously-acknowledged gap rather than
  reworking anything already in place. Prompted by a real report from
  exactly that setup: entering a password twice on every boot - once
  at the console `login:` prompt, once again at Kohiko's own lock
  screen a moment later - with no display manager anywhere in the
  picture for the existing autologin feature to attach to.
  - New `ConsoleAutologinConfigurator` (`include/`+`src/`), matching
    `AutologinConfigurator`'s own conventions throughout: every method
    takes the same testable `root` parameter, detection/existing-check/
    configure/undo/preview are cleanly separated, and `Configure()`
    itself has no notion of "confirmed" - `tools/kohikoctl.cpp` remains
    the only place that ever asks a question or writes anything.
  - Automates exactly two things, and nothing past them: a
    `getty@<tty>.service.d/60-kohiko-autologin.conf` drop-in (the
    standard systemd "clear then redefine `ExecStart=`" override,
    passing `agetty --autologin <user>` - never edits the vendor
    `getty@.service` unit itself, so `--undo` is always exactly
    "delete the one file this created", the same guarantee
    `AutologinConfigurator`'s own drop-ins already give), and a
    guarded block appended to that user's own login-shell profile
    (`~/.bash_profile`, `~/.zprofile`, or `~/.profile` - detected from
    `/etc/passwd`, not assumed) that runs `exec startx` only when
    `$DISPLAY` is unset *and* the shell is genuinely on the specific
    console `tty` this was configured for - never over SSH, a nested
    `su`, or a different virtual console. Kohiko's own lock screen
    remains the one real authentication step either way, exactly as
    with the display-manager version: this skips a redundant console
    password, never the actual one.
  - Same safety posture as 0.20.0's feature, applied consistently: only
    ever runs after an explicit `y` at a confirmation prompt that
    **defaults to No**, refuses outright (no changes at all) if a getty
    autologin already exists for that `tty` (from this tool or anyone
    else's), if its own drop-in file already exists, or if the target
    profile already has a Kohiko-added block, and never touches a
    password. A login shell this has no specific profile-file
    knowledge for (fish, csh/tcsh, ...) is refused with the one manual
    line to add by hand instead of guessing at unfamiliar syntax.
  - `Configure()` writes both halves or neither: if the profile append
    fails for any reason after the getty drop-in already succeeded
    (disk full, a permissions problem, `/home` itself not being a
    directory), the getty drop-in just written is removed again before
    reporting failure - verified directly by forcing exactly that
    failure in a test rather than only asserting it from reading the
    code. `Undo()` removes precisely the marked block it can find
    (bounded by `# >>> kohiko console-autologin >>>`/`# <<< ... <<<`
    comment markers) from the profile file, leaving every line the
    user had before and after it completely untouched - verified with
    a profile containing the user's own content on both sides of the
    block.
  - Also flags (advisory only, never edited automatically - the same
    "never touch a file that might be hand-customized" restraint
    `install-arch.sh` already applies to `~/.xinitrc`) when the target
    user's own `~/.xinitrc` execs `kohiko` directly rather than
    `kohiko-session`, since that silently loses `kohiko-session`'s
    crash-restart supervision (see [Fixed] below for how that specific
    gap was actually found) with nothing else to indicate it.
  - `tests/test_consoleautologinconfigurator.cpp` - 64 checks, the same
    real-throwaway-fake-filesystem-tree approach as
    `test_autologinconfigurator.cpp` (no mocking, no X11 needed):
    detection with/without a `getty@.service` template present,
    `/etc/passwd` lookup (found, not found, and a malformed too-short
    line handled without crashing), shell classification and its
    per-shell profile path, the block/marker round-trip, the getty
    drop-in path/content and its existing-autologin check (an active
    line, a commented-out one correctly ignored, a flag-less
    `ExecStart=` correctly not counted), the `.xinitrc`-bypass
    detection, and `Configure()`/`Undo()` across every success and
    refusal path above, including the rollback-on-partial-failure and
    undo-preserves-surrounding-content cases. Wired into both
    `Makefile`'s and `CMakeLists.txt`'s `test`/`ctest` targets
    alongside the existing autologin test.
  - Beyond the fake-filesystem test suite: also exercised the actual
    compiled `kohikoctl` binary directly against this sandbox's real
    (if unused-as-PID-1) systemd `getty@.service` template and a real
    account, end to end - configure, a repeat run correctly refusing
    against the now-existing drop-in, and `--undo` cleanly restoring
    the exact prior state - then removed everything created by hand
    immediately afterward so the sandbox itself was left as found. A
    real boot through a real getty prompt on real hardware still can't
    be verified from here (no `systemd` as PID 1 in this sandbox,
    the same category of limitation this project already discloses for
    Bluetooth/display-manager testing elsewhere) - see the README's own
    new section for exactly what that step looks like on a real
    machine.
  - Documented in a new "No display manager? (console + `startx`)"
    part of README.md's existing "Automatic login" section, right
    alongside the display-manager version it complements, with the
    same full boot-to-desktop flow spelled out and the same explicit
    physical-security caveat.

### Fixed
- **`install-arch.sh`'s `~/.xinitrc` detection was matching on the
  substring `"kohiko"` alone**, which also matches `exec kohiko` and
  `exec /usr/local/bin/kohiko` - both of which start Kohiko, but bypass
  `kohiko-session`'s crash-restart supervision entirely - and reported
  "already starts kohiko, leaving it alone" with no further comment
  either way. Found while investigating the real report above: the
  user's own `~/.xinitrc` predated `kohiko-session`'s introduction in
  0.20.0, and every `install-arch.sh` run since had silently treated it
  as already correctly configured. Now checks for `kohiko-session`
  specifically, and prints a clear, specific warning (not a silent
  rewrite of a file that might have other hand-made customization
  around that one line - the same restraint this script's `.xinitrc`
  handling already applied to the "doesn't mention kohiko at all"
  case) when it finds the direct-`kohiko` form instead.
- **`include/Version.h` had drifted to 0.20.8** while five further
  releases (0.20.9 through 0.20.12) shipped without it being updated
  alongside them - only ever printed once, in `Application.cpp`'s own
  startup log line, which is presumably why this went unnoticed for so
  long. Corrected to 0.21.0.

### Documentation
- **Kohiko is now consistently documented as a lightweight Linux desktop
  environment built around its own X11 tiling window manager**, rather
  than described as just a window manager. This is a documentation-wide
  terminology/description migration, not a code, architecture, or
  behavior change: no source files, binaries, package names, commands,
  configuration keys, or APIs were touched, and `WindowManager` remains
  the name of the internal window-manager subsystem (see
  `PROJECT_HISTORY.md`'s new "Naming: window manager vs desktop
  environment" section for the full explanation). README.md's opening
  description, `desktop/kohiko.desktop`'s session `Comment=`,
  `docs/ARCHITECTURE.md`'s intro and a new component-hierarchy diagram,
  and `docs/AUDIO_NETWORK_BLUETOOTH.md`'s two references to an informal
  "KohikoWM desktop" phrase (not an actual identifier anywhere in the
  codebase) were updated accordingly. Historical documentation -
  `CHANGELOG.md` entries below this one and the phase-by-phase history
  in `PROJECT_HISTORY.md` - is deliberately left describing Kohiko as a
  window manager wherever that was accurate for the release or phase in
  question, rather than being rewritten to current terminology
  retroactively.

## Version 0.20.12

Release date: 2026-09-17

### Added
- **The 0.20.11 Blueman fix is now fully automatic** - a normal install
  no longer requires anyone to manually install `bluez-tools`, write a
  `~/.config/autostart/blueman.desktop` override, create or enable a
  `systemd --user` service, or configure Bluetooth by hand just to get
  working `kohiko-bluetooth` pairing with no competing Blueman UI.
  Investigated Kohiko's existing packaging/session-startup mechanisms
  first, per the request's own instruction, rather than inventing a
  new one: `scripts/install-arch.sh` (there is no PKGBUILD - this
  one-shot, user-run script *is* Kohiko's install mechanism on Arch)
  already does system-wide steps via `sudo` and per-user steps
  (config, `~/.xinitrc`) directly, as the actual logged-in user, in
  the same run - exactly the "system-wide package installation vs.
  per-user session activation" split this feature needed, already
  established, not something to add a second version of. Extended
  rather than replaced:
  - `bluez` and `bluez-tools` added to `install-arch.sh`'s existing
    `pacman -S --needed` dependency list.
  - New `systemd/kohiko-bt-agent.service` (a `systemd --user` unit
    wrapping `bt-agent --capability=DisplayYesNo`) installed system-
    wide to `/usr/lib/systemd/user/` by `make install`/`cmake --install`
    - the exact same location third-party packages like `blueman` ship
    their own user units, so any user on the machine can have it
    enabled for their own session. Installing the *unit file* is a
    root-context, system-wide step; *enabling* it is not, and isn't
    done here.
  - `install-arch.sh` itself now also creates the
    `~/.config/autostart/blueman.desktop` override (idempotent - marker-
    based, so a reinstall/upgrade re-run neither duplicates it nor
    clobbers a user's own customization of that file, verified by
    directly exercising all three cases: first install, idempotent
    reinstall, and a customized file left untouched) and runs
    `systemctl --user enable --now kohiko-bt-agent.service` - both as
    the actual logged-in user this script already requires (it refuses
    to run as root), never from a root-context package hook. That
    distinction matters mechanically, not just stylistically:
    `systemctl --user` only means anything inside a real user's own
    systemd session, which a privileged installer process may have no
    connection to at all - confirmed by testing that a failed
    `systemctl --user enable` (simulating exactly that "no session"
    case) is reported clearly and doesn't abort the rest of the
    install under `set -e`.
  - New `scripts/uninstall-arch.sh`, the mirror image: disables
    `kohiko-bt-agent.service` and removes the autostart override
    (restoring `blueman-applet`'s normal behavior) - only if it's
    still exactly the file `install-arch.sh` itself wrote - then
    `sudo make uninstall` (new: the `Makefile` had an `install`/
    `install-desktop-apps` pair and no uninstall counterpart at all
    before this) removes every system-wide file those two targets
    create. Verified file-for-file symmetric with `install`/
    `install-desktop-apps` via `make install DESTDIR=... && make
    uninstall DESTDIR=...` leaving zero files behind. Never removes
    `bluez`/`bluez-tools` themselves or a user's own
    `~/.config/kohiko/kohiko.conf`/`~/.xinitrc` - this cleans up what
    Kohiko's own installer put in place, not general system Bluetooth
    infrastructure or personal configuration.
  - `CMakeLists.txt` gained the matching `install(FILES
    systemd/kohiko-bt-agent.service DESTINATION /usr/lib/systemd/user)`
    rule, kept in sync with the `Makefile` the same way every other
    install rule in this project already is (CMake has no built-in
    `uninstall` target of its own, and none was added here - the
    actual, user-facing install/uninstall flow on Arch goes through
    `install-arch.sh` and plain `make`, not CMake).
  Every new piece was tested as directly as this environment allows:
  `systemd-analyze verify` on the shipped unit, both new shell scripts
  syntax-checked and their root-refusal behavior confirmed, the
  idempotency/non-clobbering logic exercised directly against a fake
  `$HOME` for all three cases above, and the `install`/`uninstall`
  Makefile symmetry verified via `DESTDIR`. Real package installation
  (`pacman`), a real `systemd --user` session, and real BlueZ pairing
  still need a real Arch machine to verify end to end - this sandbox
  has neither `pacman` nor `systemd` as PID 1, the same category of
  limitation as the real-Bluetooth-hardware testing in the 0.20.10/
  0.20.11 investigations.

## Version 0.20.11

Release date: 2026-09-15

### Fixed
- **The actual "old device connect/disconnect windows" mechanism,
  found and removed** - after 0.20.10 shipped, a real user reported the
  old UI was still appearing, and specifically that it was not merely
  the visual effect of the duplicate/expiry bugs 0.20.10 fixed. That
  correction was right: `AudioWindow::MaybeNotifyDefaultChanged()`
  (the "Notify when the default device changes" toggle in Kohiko
  Audio's settings, opt-in but real and persistently stored once
  switched on) had been left completely untouched through both 0.20.9
  and 0.20.10, still calling `NotificationClient::Notify()` - a D-Bus
  method call to `org.freedesktop.Notifications`, an external daemon
  Kohiko doesn't ship or control the window classification of. Whatever
  third-party notification daemon a real user's session happens to be
  running renders that call however it renders any notification, with
  no guarantee it's override-redirect or correctly typed - exactly "an
  old, normal X11 window" from Kohiko's own point of view, running in
  parallel with the new, native `NotificationCenter` mechanism this
  whole feature was supposed to replace it with. This was found by
  re-reading every caller of `NotificationClient` across the codebase
  from scratch (not stopping at `NotificationClient.cpp` itself, which
  was correctly cleared of blame in 0.20.10 but is not the only place
  that matters) and specifically re-checking `AudioWindow.cpp`'s own
  settings page for a toggle that could make an already-known code path
  actually fire in a way the previous investigation had reasoned past.
  Fixed by replacing the call with the same native `NotificationCenter`
  class `kohiko-audio-tray` already uses - `AudioWindow` (`kohiko-audio`)
  now owns its own instance, sharing its own X connection/theme, ticked
  via `UiWindow::SetInterval()` (a new method, mirroring
  `TrayIconClient::SetInterval()`) and repainted via a new
  `UiWindow::SetEventHandler()` hook (mirroring
  `TrayIconClient::SetEventHandler()`, including the same latent
  `HandleEvent()` Expose-routing imprecision that class's own 0.20.10
  fix already covers, now fixed here too since `UiWindow` shares the
  identical structure). The "notify on default change" setting/toggle
  itself is unchanged - same key, same UI, same trigger condition -
  only the presentation mechanism underneath it changed, from an
  external, uncontrolled D-Bus call to Kohiko's own consistent native
  toast.
  **Verified live**, not merely by an Xvfb window-tree check: a real
  `dunst` (a genuine, independent, third-party notification daemon,
  not Kohiko's own code) registered on a real session D-Bus, alongside
  a `dbus-monitor` recording every method call on that bus for the
  entire session. With "notify_default_change" explicitly enabled and
  a real device connect/disconnect/default-output-change cycle
  exercised against real `pipewire`+`wireplumber`, zero
  `org.freedesktop.Notifications.Notify` calls were made and dunst's
  own log shows zero notification activity - the old mechanism is
  provably inert, not merely unlikely to fire. `tests/test_audio_notification_live.sh`
  (new, following the established `test_xembed_dock_timeout.sh`/
  `test_networkmanager_live.sh` shell-script-integration-test
  convention, gracefully skipped if the required optional runtime
  tools aren't available) makes this a permanent regression test: a
  real `kohiko`+`kohiko-audio-tray`+`kohiko-audio` session against real
  `pipewire`+`wireplumber`, confirming one connect and one disconnect
  each produce exactly one new, override-redirect,
  `_NET_WM_WINDOW_TYPE_NOTIFICATION`-typed window that actually expires
  (checked by that specific window's own id, not by a fragile total-
  window-count comparison - `kohiko-audio`'s own UI has legitimate,
  unrelated internal window churn as it settles against PipeWire, which
  a naive count comparison flagged as a false failure during this fix's
  own testing), that zero Kohiko-notification-typed windows are ever
  left orphaned, and - the actual regression - zero
  `org.freedesktop.Notifications.Notify` calls at any point, including
  with the setting on and a forced default-output change.

## Version 0.20.10

Release date: 2026-09-14

### Fixed
- **0.20.9's native notifications failed on a real, installed session in
  three concrete ways**, reported after real-world use: the popup never
  disappeared after 2.5 seconds, one physical device connecting/
  disconnecting showed two toasts instead of one, and small windows
  from before the toasts got in the way were described as still
  hanging around. All three were investigated by actually reproducing
  them - a real `pipewire`+`wireplumber`+`pipewire-pulse` session (not
  a synthetic `Post()` call), a real `kohiko`/`kohiko-audio-tray`,
  `pactl load-module module-null-sink`/`unload-module` to fire genuine
  PipeWire registry add/remove events, and `xwininfo`/`xprop`/`ps`
  tracked across real elapsed wall-clock time - specifically because
  0.20.9's own Xvfb-only test pass had missed all of this.
  **Root cause 1, "doesn't disappear after 2.5 seconds":**
  `NotificationPopup`'s destructor called `XDestroyWindow()` but never
  `XFlush()`'d. Xlib buffers requests client-side; `TrayIconClient::Run()`'s
  own loop only drains/flushes the connection when its `poll()` already
  saw incoming data on the X socket, which an idle tray process with
  nothing else generating X traffic may simply never do again on its
  own - the destroy request sat unsent indefinitely, so the window
  stayed mapped and visible forever even after `NotificationCenter` had
  already destroyed the object and forgotten about it. Confirmed live
  with a `SetInterval()`-driven debug trace: `NotificationCenter::Tick()`
  was firing correctly every ~100ms and correctly reached
  `ActiveCount() == 0` right on schedule - the X *server* just never
  found out. `Show()`/`Redraw()` already called `XFlush()` (which is
  why creation/showing never had this problem), so `NotificationPopup`'s
  destructor, `Hide()`, and `MoveTo()` (used when restacking after a
  sibling expires) now do too. The original test suite missed this
  specifically because its own verification calls (`XGetWindowAttributes()`
  etc.) flush the connection as an unavoidable side effect of making
  any round-trip query at all on the *same* connection as the popup -
  masking exactly the bug being tested for. `tests/test_notificationcenter.cpp`
  now includes two regression tests built on a second, independent X
  connection that never touches the popup's own connection at all
  (the same topology as `kohiko-audio-tray` vs. an external observer
  like `kohiko`/`xwininfo` in production) - reverting the fix locally
  and re-running confirmed these two tests do fail without it, and
  pass with it.
  **Root cause 2, "the notification is duplicated":** confirmed against
  a real PipeWire session (`pactl list short sources`) that *every*
  `Audio/Sink` node - virtual or a real headphone/USB/Bluetooth device
  alike - automatically gets a paired `Audio/Source` "monitor"
  companion node (PipeWire/PulseAudio's universal `<name>.monitor`
  convention). `kohiko-audio-tray`'s device diff, added in 0.20.9,
  treated that companion as a second, separate new device, so one
  physical output connecting posted two "connected" toasts. Fixed by
  filtering `.monitor`-suffixed source nodes out before anything is
  ever diffed (`IsMonitorSource()`) - applied only in the notification-
  specific code path, not inside `PipeWireClient` itself, so the
  right-click device menu and every other existing consumer of
  `PipeWireClient::Nodes()` are unaffected. The inline, ad hoc diffing
  logic this bug lived in - previously untested, buried in
  `kohiko-audio-tray.cpp`'s `main()` - is now `include/DeviceNotificationDiff.h`'s
  pure, dependency-free `IsMonitorSource()`/`ComputeDeviceChanges()`,
  with `tests/test_devicenotificationdiff.cpp` covering the exact
  field bug directly, one-event-one-notification, repeated connect/
  disconnect cycles (including the same physical device reconnecting
  under a new PipeWire node id, which never reuses ids), and that an
  unrelated `SetChangeHandler()` firing (volume, default-device swap)
  never re-posts a stale change.
  **"The old connect/disconnect windows are still appearing":**
  investigated thoroughly - re-read `NotificationClient.cpp` end to
  end (confirmed it is a pure D-Bus call with no window-creating
  fallback of its own), re-checked every `AppInstanceLock::LaunchOrRaise()`
  call site (confirmed manual-click-only, nothing auto-launches
  `kohiko-audio` on a device event), and confirmed `kohiko-audio.desktop`
  itself is not autostarted. Found no separate code path creating a
  literal, BSP-tiled "old" window, in this codebase, before or after
  0.20.9. The most likely explanation, given the other two confirmed
  bugs: root cause 1 meant popups never went away, and root cause 2
  meant they arrived in twos - together, exactly what a user plugging
  in and unplugging a device a few times over a session would
  reasonably describe as "old windows piling up and never being
  replaced", without there being a distinct legacy mechanism to find
  and remove. Both underlying bugs are now fixed; a real end-to-end
  session (see below) shows nothing left over.
  **Live verification** (real `pipewire`+`wireplumber`+`pipewire-pulse`,
  real `kohiko`+`kohiko-audio-tray`, a real `xterm` window, a pre-
  existing decoy sink standing in for a real PC's already-present sound
  hardware so PipeWire's own sandbox-only "no hardware at all yet"
  fallback-sink churn doesn't confound the result): connecting one
  device produces exactly one toast, override-redirect and
  `_NET_WM_WINDOW_TYPE_NOTIFICATION` confirmed via `xwininfo`/`xprop`,
  `kohikoctl clients`/`tree`/`activewindow` byte-identical throughout,
  gone by ~3.4 real seconds; disconnecting produces exactly one toast
  with the same lifecycle; a second full connect/disconnect cycle
  immediately after the first leaves nothing behind; final window tree
  has no leftover or stray windows of any kind.

## Version 0.20.9

Release date: 2026-09-13

### Added
- **Native notification popups, first used for audio device connect/
  disconnect toasts.** Requested as "headphone/audio connect-disconnect
  messages should behave like a transient desktop notification instead
  of a normal X11 window/panel." Investigated the actual current
  behavior before touching anything, per the request's own explicit
  instruction not to blindly special-case headphones: there is no
  headphone-specific window-creation code anywhere in this codebase.
  The one real "audio device changed" signal that exists,
  `AudioWindow::MaybeNotifyDefaultChanged()` (opt-in, off by default),
  goes through `NotificationClient`'s D-Bus call to
  `org.freedesktop.Notifications` - infrastructure Kohiko has never
  shipped an implementation of (see `NotificationClient.h`'s own
  long-standing comment: "every desktop notification daemon (including
  Kohiko's own, once one exists)"), so today it silently does nothing
  unless the user happens to be running an unrelated third-party
  daemon. Separately - and this is the actual general-purpose gap this
  release closes - `WindowManager::Manage()`'s classification cascade
  had an explicit entry for `_NET_WM_WINDOW_TYPE_DOCK` and for XEmbed
  but none at all for `_NET_WM_WINDOW_TYPE_NOTIFICATION`, the one EWMH
  type that exists specifically for this kind of transient popup - so
  any non-override-redirect window declaring it would have fallen
  straight through into a normal BSP tile, a taskbar entry, and focus
  eligibility, exactly the symptom described, just not headphone-
  specific.
  Built as a genuinely reusable mechanism rather than a one-off:
  `NotificationPopup` (one override-redirect toast "card", plain Xlib +
  Xft, the same construction technique `PowerMenu`/`UiPopupMenu`
  already use) and `NotificationCenter` (the pool/stacking/expiry
  policy on top of it - `Post()`/`Tick()`/`HandleExpose()`/
  `OwnsWindow()`), plus a pure, X11-free `NotificationLayout.h` for the
  placement/sizing/stacking arithmetic (bottom-right, `kMargin`=16px
  from the screen edge, auto-sized to content between `kMinWidth`=180
  and `kMaxWidth`=360, stacked with an 8px `kGap`, capped at
  `kMaxStacked`=5 active at once). Deliberately has zero dependency on
  `XConnection`/`WindowManager` - the exact same classes are usable by
  any standalone process, not just the main `kohiko` binary itself
  (confirmed by using them from `kohiko-audio-tray` below). Each popup
  sets `_NET_WM_WINDOW_TYPE_NOTIFICATION` itself (closing the classifi-
  cation gap above from the window's own side) and is override-
  redirect, so it never generates a `MapRequest` at all - it is never
  tiled, never in `_NET_CLIENT_LIST`, never focus-eligible, and never
  touched by BSP/workspace/layout logic, independent of and in
  addition to `WindowManager::Manage()`'s own new
  `IsNotificationWindowType()` skip-check (mirroring the existing
  `IsDockWindowType()` precedent exactly) for the belt-and-suspenders
  case of some *other*, non-Kohiko notification window that isn't
  override-redirect. Lifetime is exactly 2.5 seconds
  (`NotificationLayout::kDefaultLifetime`), checked via the *existing*
  Tick()-driven expiry pattern `Bar::ShowNotification()`'s own text
  notifications already use (`WindowManager::Tick()`/`EventLoop.cpp`'s
  `TickSchedule`) rather than a new polling loop - `EventLoop.cpp`'s
  own tick-rate selector (previously only sped up for
  `HasActiveAnimation()`) now also runs at a light ~10Hz (not the
  animation path's ~125Hz - deliberately coarser, since a 2.5s-lifetime
  toast needs to be caught promptly, not played back frame-by-frame)
  while `WindowManager::HasActiveNotification()` is true, settling back
  to the idle ~1Hz baseline the instant nothing is showing.
  Wired into the real, always-running signal: `kohiko-audio-tray` (not
  the on-demand `kohiko-audio` settings window, and not the main
  `kohiko` binary itself, which has no PipeWire linkage at all by
  design and gained none here) now diffs `PipeWireClient::Nodes()` by
  id across every `SetChangeHandler()` firing - which also fires for
  volume/default-device changes, not just connect/disconnect - to
  isolate a device actually being plugged in or unplugged, posting
  "<device> connected"/"<device> disconnected" through the same
  `NotificationCenter` class, ticked via `TrayIconClient`'s own existing
  `SetInterval()` timer (a new `SetEventHandler()` hook on that class
  routes the popups' own Expose events correctly, which also surfaced
  and fixed a latent imprecision in `TrayIconClient::HandleEvent()`'s
  Expose case - it never checked which window an Expose was actually
  for, harmless while that class only ever owned one window, no longer
  once it shares its X connection with other windows). `WindowManager`
  itself also gained a real, working entry point
  (`ShowPopupNotification()`, and a `kohikoctl notify "<text>"` IPC
  verb) - not because anything currently calls it internally, but so
  the exact same mechanism `kohiko-audio-tray` uses is directly,
  live-triggerable for verification and available to any future
  component, per the request's own "reusable... used by other
  components" requirement.
  Tests: `tests/test_notificationlayout.cpp` (pure logic, no X11 - the
  2.5s constant, sizing/clamping, stacking math, independent per-
  monitor placement); `tests/test_notificationcenter.cpp` (real X11 -
  creation, override-redirect + `_NET_WM_WINDOW_TYPE_NOTIFICATION` +
  no key/button event mask + no `WM_HINTS`, no input-focus change
  across `Show()`, placement, multiple/stacked notifications, eviction
  past `kMaxStacked`, independent expiry, and that a destroyed popup's
  window id is actually gone rather than merely unmapped); and new
  `IsNotificationWindowType()` cases added to
  `tests/test_windowclassification.cpp` alongside the existing
  `IsDockWindowType()`/`IsXEmbedWindow()` ones. Verified live against a
  real `kohiko` session with an ordinary `xterm` window present:
  `kohikoctl clients`/`tree`/`activewindow` are byte-identical before
  and after `kohikoctl notify`, focus never leaves the `xterm`, the
  popup's on-screen position and multi-notification stacking (exact
  8px gaps, no overlap) matched the layout math precisely, and it was
  fully destroyed (confirmed via `xwininfo`) a little over 2.5 seconds
  later.

## Version 0.20.8

Release date: 2026-09-11

### Fixed
- **Kohiko's own tray tools (`kohiko-audio-tray`, `kohiko-network-tray`,
  `kohiko-bluetooth-tray`) could show a permanently blank icon square
  while tray icons from other, third-party applications rendered
  fine.** Reported live after the 0.20.7 Expose fix resolved the
  workspace-indicator symptom but left this one - screenshots showed
  the icon slots as plain dark squares, distinct from the earlier
  finding and explicitly *not* another `Bar::Redraw()` issue (both
  confirmed by the reporter). Traced end-to-end per the report's own
  request - where icons are received (`SystemTray.cpp`'s generic
  XEmbed docking, unaffected: third-party icons dock and render
  through the identical code path), where they're drawn (each tray
  tool's own `DrawCallback`, built on the shared `TrayIconClient.h`/
  `.cpp`), and what actually paints their content (`UiIconCache::Get()`
  resolving a freedesktop-standard status-icon name like
  `"audio-volume-high"` via `IconResolver` against the system's active
  icon theme chain). Root cause, confirmed empirically rather than
  guessed: `IconResolver::DetectSystemThemeName()` only ever checks
  `~/.config/gtk-3.0/settings.ini` for the user's configured icon
  theme, falling back to the bare `hicolor` theme otherwise (its own
  documented behavior) - and `hicolor`, while required by the
  freedesktop spec to exist, typically ships no actual status/panel
  icons of its own. A standalone diagnostic against this fix's own
  sandbox (no GTK ever configured, matching a plausible real
  configuration for Kohiko's actual users, who are running a bare WM
  rather than a full desktop environment) confirmed all 14 icon names
  used across the three tray tools failed to resolve, while every one
  of them resolved instantly once a real theme (`Humanity`) was forced
  - proving `IconResolver`'s own lookup algorithm is correct and the
  gap is purely "nothing configured, sparse fallback theme." Third-
  party tray apps were unaffected because they either bundle their own
  icon data or don't depend on this lookup at all. `UiIconCache::Get()`
  returning `false` is a normal, expected outcome its own header
  documents - the actual bug was that none of the three tray tools'
  `DrawCallback`s had anything to fall back to, leaving the plain
  background fill with nothing on top, forever (permanently negative-
  cached per icon name - see `UiIconCache.h`'s own comment - so no
  amount of state changing would ever fix it for that name). Fixed by
  adding a `DrawText()` method to `TrayIconClient` (mirroring
  `Bar::DrawText()`) and a small, guaranteed-to-render fallback glyph
  in each tray tool (block-height characters for volume/signal level,
  "E"/"W" for wired/wireless-idle, "B" colored by connection state for
  Bluetooth) drawn whenever `UiIconCache::Get()` returns `false`.
  Verified live: a real screenshot before the fix showed three plain
  dark squares; after, `kohiko-audio-tray` correctly shows "×" (muted,
  since this sandbox has no real audio hardware) - `strace`/process
  inspection confirmed `kohiko-network-tray`/`kohiko-bluetooth-tray`
  share the exact same `TrayIconClient`/`UiIconCache` code path, and a
  dedicated regression test exercises all three tools' logic directly.
  Also found and fixed while building that test: a genuine, previously
  latent bug in `TrayIconClient`'s destructor - it closed its X
  display connection before `m_font`'s own member destructor (which
  needs that connection to free its Xft resources) ran, crashing any
  process that cleanly destructs a `TrayIconClient` rather than being
  killed abruptly (which is what every real tray tool always does in
  practice, so this was never hit in production - only by a test that
  constructs and cleanly tears one down). Fixed by explicitly unloading
  the font before closing the display.
- New regression test, `tests/test_trayiconclient.cpp`
  (`test-trayiconclient`/`TrayIconClient` in the Makefile/CMake):
  reproduces the actual failure condition directly rather than only
  asserting a function was called - looks up a genuinely nonexistent
  icon name through the real `IconResolver`/`UiIconCache` (not a stub),
  confirms via real `XGetImage` pixel readback that a failed lookup
  with no fallback leaves the tray window showing only its background
  fill (the bug, reproduced on a live window), then confirms
  `TrayIconClient::DrawText()` - the fix - actually paints real,
  non-background content there.

## Version 0.20.7

Release date: 2026-09-10

### Fixed
- **Regression from 0.20.6's `Bar::Redraw()` optimization: the bar's
  tray icons and active-workspace highlight could get stuck showing
  stale or blank content - "only rendering when affected by
  something, and only sometimes" - until an unrelated state change
  (a workspace switch, a notification, a tray change) happened to
  trigger a full repaint anyway.** Reported live (with screenshots)
  after building and running 0.20.6. Root cause: 0.20.6 made
  `Bar::Redraw()` skip the full bar repaint when nothing about the
  bar's *logical* state (workspace, tray width, notification text,
  etc.) had changed since the last full repaint, repainting only the
  clock's own rectangle instead. `WindowManager::HandleExpose()` -
  called whenever an X11 `Expose` event reports that some region of
  the bar's window was just uncovered (most commonly: something had
  briefly overlapped the bar and moved away or closed) - was still
  calling `Redraw()` with no way to bypass that skip. An Expose event
  says nothing about whether the bar's *logical* state changed; it
  only means the window's actual on-screen pixels in that region can
  no longer be trusted, which 0.20.6's `Show()`/`Configure()` handling
  had already correctly accounted for, but this call site was missed.
  When an Expose event landed on a tick where nothing logical had
  changed, the fast path correctly-by-its-own-rules left everything
  except the clock stale, exactly matching the report. Fixed by adding
  a `forceFullRepaint` parameter to `Bar::Redraw()` (default `false`,
  every existing call site unaffected), with `HandleExpose()` as its
  one caller - the same "force past the state comparison" pattern
  0.20.6 already used for `WallpaperManager::ApplyToRoot()`'s
  `forceRerender`, applied here for the same class of reason (X11
  makes no content guarantee) rather than a different, more surprising
  one. Verified with a new pixel-level regression test
  (`tests/test_bar.cpp`, 5 new checks) that reproduces the exact bug
  mechanism directly: deliberately paints garbage onto the live bar
  window (simulating what real Expose damage leaves behind) and
  confirms via `XGetImage` pixel readback that an ordinary `Redraw()`
  correctly leaves it damaged (proving the bug's mechanism, not just
  asserting the fix), while `Redraw(forceFullRepaint=true)` - what
  `HandleExpose()` now calls - reliably restores the real, correct
  pixel every time. A live attempt to reproduce the original report
  end-to-end by overlapping a real window over the running bar and
  moving it away was not achieved in the sandbox used for this fix -
  Kohiko's own BSP tiling keeps ordinary windows from ever overlapping
  the bar's reserved screen space, so triggering a genuine Expose
  event on it live would need the lock screen or a bar-adjacent popup
  specifically, not a plain tiled window; this is noted honestly as
  unverified live end-to-end, distinct from the pixel-level mechanism
  test above, which does directly verify the fix.

## Version 0.20.6

Release date: 2026-09-09

### Performance

Full performance audit of the running desktop (idle, workspace
switching, focus, window create/close/move, launcher, settings, lock,
network/Bluetooth tray, and more - see this session's full findings in
`PROJECT_HISTORY.md`). Environment: single-core sandbox VM, Xvfb, real
`kohiko` 0.20.5 with real `mock_networkmanager.py`/`mock_bluez.py`
D-Bus backends, real PipeWire, real X11 client windows tiled by the
BSP. `perf` was unavailable (no matching kernel package for the
sandbox's kernel); `strace -c`/`strace -f -y`, `pidstat -t`, and
`/proc/[pid]/stat` tick sampling were used instead.

Every scenario measured except one turned out to already be
efficient - appropriately costed for what it does, with no recurring
or unconditional background waste. The one genuine, measured,
**recurring** bottleneck found:

- **`Bar::Redraw()` (src/Bar.cpp) unconditionally repainted the
  *entire* bar - background fill, every workspace label,
  scratchpad/notepad indicators, tray reposition, power button, and
  the clock - on every single call, including the once-a-second call
  `WindowManager::Tick()` makes purely to keep the clock's seconds
  live.** In the idle steady state - by far the most common reason
  `Redraw()` runs at all - everything except the clock's own digits is
  pixel-identical to what's already on screen. `strace -f -y` on a
  live, fully idle session confirmed one real, unconditional X11
  round trip every second, forever, for the life of the process:
  `poll` -> `writev` (836 bytes, a batch of queued drawing requests) ->
  `recvmsg` (32 bytes, a reply some call in this path expects) ->
  `recvmsg` (drain). Fixed by having `Redraw()` compare the bar's
  current state (workspace count/active, scratchpad/notepad flags,
  notification text, tray width, and the clock text's own pixel
  width) against what it last actually painted; when only the clock's
  digits differ, it repaints just the clock's own rectangle instead of
  the whole bar. Any real change - including the bar having been
  hidden and shown again, since X11 doesn't guarantee a plain window's
  pixels survive an unmap/remap, and any geometry change via
  `Configure()` - still takes the exact original full-repaint code
  path, unmodified. Measured live, on the same running process, after
  the fix: the idle tick's `writev` dropped from 836 bytes to 368
  bytes (a real `strace -f -y` capture, not an estimate) - roughly
  56% less X11 protocol traffic per idle tick. A dedicated regression
  test (`tests/test_bar.cpp`, `test-bar`/`Bar` in the Makefile/CMake)
  measures the same property more precisely via `XNextRequest()`'s
  request-sequence counter: a full repaint issues on the order of
  20-40 X11 requests; a clock-only tick against the same running bar,
  around 11 - and confirms the fast path never engages when something
  real changed (a workspace switch, `Hide()`+`Show()`, or a `Configure()`
  geometry change all correctly force a full repaint on the very next
  call). Raw CPU-tick measurements (`/proc/[pid]/stat`, 10ms
  resolution) could not distinguish before from after in this
  single-core sandbox - both were already below that measurement
  floor at idle - so this is reported honestly as an X11-protocol-
  traffic reduction, not a raw CPU-percentage one; the same
  unconditional-wakeup pattern is a well-understood real-hardware
  battery-life cost independent of what it registers as in a
  synthetic single-core VM.
- **`WallpaperManager::ApplyToRoot()` (src/WallpaperManager.cpp)
  unconditionally re-rendered the entire root wallpaper composite on
  every call - including a workspace switch where neither the old nor
  new workspace has its own `wallpaper.workspace=` rule, by far the
  common case, where the resolved wallpaper is provably identical to
  what's already on screen.** Found independently while investigating
  the `Bar::Redraw()` fix above - a different mechanism from the
  0.20.5 inotify watch-recreation regression (that fix, and its tests,
  are untouched by this one). `strace -f -y` on a live session showed
  the wallpaper PNG mmap'd *twice* (Imlib2's own loader behavior, not
  something this code controls) plus an 8MB-class XSHM-style buffer
  allocated and freed, on every single workspace switch, even when
  nothing about the resolved wallpaper actually changed. Fixed the
  same way as `Bar::Redraw()`: `ApplyToRoot()` now compares every
  monitor's resolved wallpaper (path, scale mode, geometry) plus the
  overall composite size and background color against what it last
  actually composited, and skips the decode/render entirely when
  nothing differs. A new `forceRerender` parameter (default `false`)
  exists for exactly one caller, `HandleWallpaperFileChanged()` -
  `Poll()` reporting a real on-disk change means the *file's contents*
  changed, which the resolved path/mode comparison alone can't detect
  (it's still the same path either way), so that one call site always
  forces a real render rather than relying on the state comparison -
  this is what keeps live-reload (0.20.5's own fix) working correctly
  after this change. Measured live: a workspace switch between two
  workspaces sharing the same wallpaper dropped from 6 mmap/munmap
  calls (2 renders' worth) to 0, confirmed via the identical
  `strace -f -y` capture used to find the problem. A dedicated test
  (`tests/test_wallpapermanager.cpp`'s "Skipping a genuinely redundant
  re-render" section, 8 new checks, X11-optional/gracefully-skipped
  like the Bar test) measures the same property via `XNextRequest()`:
  a full render costs ~13-14 X11 requests, the skip path costs 1 (a
  ~93% reduction) - and separately proves a genuine wallpaper change
  and `forceRerender=true` both still force a full render every time.
  Verified live in both directions: a real `wallpaper.workspace=`
  override still correctly renders the different image on switching
  to that workspace, and editing the wallpaper file in place still
  triggers a full re-render of the new content (confirmed via the
  mmap'd file's byte count matching the new file's actual size, not a
  stale cache hit).

Two related things were measured and deliberately left untouched,
since neither showed a demonstrated recurring cost once the above was
fixed - see `docs/ARCHITECTURE.md`'s "Known limitations" section for
the full reasoning on each: `SystemTray::Reposition()` itself still
unconditionally issues an `XMoveResizeWindow` on every call, but its
only remaining call sites after this fix are real tray dock/undock
events, not a per-second cost; and a literal mouse-drag window-move
was not reliably reproducible live in this sandbox (a keyboard-driven
BSP-relayout proxy was used instead and measured negligible cost).

## Version 0.20.5

Release date: 2026-09-08

### Fixed
- **Idle CPU regression introduced by the 0.20.4 disk-loss/restoration
  cycle: `kohiko` pinned one thread at ~94% CPU on a completely idle
  desktop, with `strace -p <pid> -e trace=inotify_add_watch,
  inotify_rm_watch,openat,close -tt` showing a tight, self-sustaining
  loop 15-25 times a second - `inotify_rm_watch()`, then
  `inotify_add_watch()` on `/usr/local/share/kohiko/wallpapers` with a
  new, incrementing watch descriptor each time, then an `openat()`/
  `close()` of the current wallpaper file - with zero actual
  filesystem activity required to sustain it.** Root cause:
  `WallpaperManager::ApplyToRoot()` called `RefreshWatches()`
  unconditionally on every single invocation, including ones
  triggered only because `Poll()` reported a change, and
  `RefreshWatches()` unconditionally tore down every existing inotify
  watch and rebuilt it from scratch every time it ran, regardless of
  whether the set of directories that needed watching had actually
  changed. `inotify_rm_watch()` generates a real, readable
  `IN_IGNORED` event on the same inotify fd it was called against
  (confirmed directly against the kernel with a standalone reproducer
  - this isn't a Kohiko-specific quirk, it's documented inotify(7)
  behaviour) - and `WallpaperManager::Poll()` treated *any*
  successfully-read bytes as "the wallpaper changed on disk, re-render
  it", without ever inspecting the event's `mask` to tell that
  self-generated bookkeeping notification apart from a genuine file
  change. The result was a closed loop entirely internal to Kohiko:
  `Poll()` reports the `IN_IGNORED` as a change -> `WindowManager`
  calls `ApplyToRoot()` again -> `RefreshWatches()` tears down the
  watch it just built (generating a fresh `IN_IGNORED`) and rebuilds
  it (hence the ever-incrementing watch descriptor in the strace) ->
  repeat, bounded only by how fast the event loop could cycle. Only
  two `ApplyToRoot()` calls anywhere near each other - entirely normal
  during ordinary startup - were needed to seed the first
  `IN_IGNORED`; from there the loop needed no external trigger at all,
  which is why it reproduced on a desktop nobody was touching. Fixed
  two ways: `RefreshWatches()` (now taking a plain resolved-path list
  rather than a `MonitorManager`, so it's unit-testable without X11)
  is now idempotent - it diffs the desired directory set against
  `m_watchedDirectories` and only calls `inotify_rm_watch()`/
  `inotify_add_watch()` for directories that actually need to stop or
  start being watched, leaving an already-correct watch set completely
  untouched; and `Poll()` now parses each `inotify_event` properly and
  no longer counts `IN_IGNORED` towards "something changed", as
  defense in depth for the rare, legitimate case where a watch really
  does need to move (e.g. `wallpaper.default` edited to point at a
  different directory). Live-reload itself is untouched - directory-
  level watching, an in-place edit, and the write-then-`rename()`
  "save" pattern are all still caught exactly as before; see
  `tests/test_wallpapermanager.cpp`'s "Idle-CPU regression" section for
  the regression coverage, which reproduces the exact cascade above
  against real inotify and confirms it terminates immediately rather
  than recreating the watch indefinitely.

## Version 0.20.4

Release date: 2026-08-20

### Fixed
- **The bar's clock (and everything else `WindowManager::Tick()`
  drives - idle-lock/sleep-inhibition checks, launcher/notepad cursor
  blink, notification expiry) could go arbitrarily long without
  updating on a real, ordinarily-busy desktop session, while every
  genuine X11 event kept being handled completely normally in the
  meantime.** Root cause: `EventLoop::Run()`'s `select()` timeout was
  reset to a fresh full interval (1s idle, ~8ms during an animation)
  on *every* loop iteration, regardless of why that iteration ran.
  `Tick()` only ever fired when `select()` returned 0 - a full,
  uninterrupted interval with zero file descriptor activity of any
  kind. Any other fd going ready before that interval elapsed - the
  IPC socket, the app-dir watcher, the lock bridge, the wallpaper file
  watch, and especially `ScreenSaverInhibitor`'s own D-Bus connection,
  which deliberately subscribes bus-wide to every `NameOwnerChanged`
  signal on the session bus rather than filtering to names it actually
  cares about (so it can notice and clean up after a crashed inhibitor
  automatically) - caused the loop to dispatch that fd and restart the
  wait from a full interval again, with no memory of how much real
  time had already passed. `NameOwnerChanged` traffic is ordinary,
  frequent background noise on any real, living session bus (systemd
  user session activation, portals, various helper daemons), so this
  was easy to hit on an actual desktop and easy to miss in a minimal
  test sandbox with almost nothing else on the bus - which is exactly
  why earlier live-session testing in this project's own sandbox never
  caught it. Fixed by tracking an absolute deadline
  (`std::chrono::steady_clock::time_point`) for the next `Tick()`
  call instead of resetting a relative timeout: the pure scheduling
  logic behind this (`TickSchedule::PullForward()`/`IsDue()`/
  `TimeUntilDue()`) was pulled out into small, header-only `inline`
  functions in `EventLoop.h` specifically so it's unit-testable
  without linking the rest of `EventLoop.cpp`'s dependency chain.
  Other fd activity can still make an individual `select()` call
  return early exactly as before, but can no longer push the deadline
  itself later - only real elapsed time reaching it does that.
  Directly demonstrated, not just reasoned about: a live `kohiko-session`
  was run under synthetic D-Bus churn (a background process
  claiming/releasing a bus name every ~150ms, generating a
  `NameOwnerChanged` signal each cycle). Against the pre-fix code, the
  clock stayed frozen at the exact same time across 70+ real seconds
  of continuous churn; against the fixed code, under identical churn,
  the clock advanced correctly by the full real elapsed time (e.g.
  `10:12:52` → `10:14:13` across 81 real seconds).
- **An application launched onto a workspace nothing is currently
  displaying looked exactly like it had failed to open at all** - a
  real process, a real X11 window, correctly tiled/placed and fully
  functional the moment you happened to switch to that workspace, but
  with zero on-screen signal that it had opened anywhere. Root cause:
  `Manage()`'s "a plain top-level window landing on a background
  workspace stays unmapped and unfocused" behaviour is itself correct
  and deliberate (a `workspace<N>=` autostart line, a
  `windowrule=workspace:N`, or a learned adaptive-placement habit is
  specifically meant to open quietly without stealing focus from
  whatever the user is doing right now - see Window Placement in
  `README.md`) - but unlike a transient/dialog, which always gets
  pulled into view because it needs its parent to make sense, an
  ordinary top-level window had no equivalent "at least let the user
  know" step at all. Reproduced directly against the shipped default
  config, not a contrived case: `config/default.conf` already
  autostarts multiple applications via one shared line,
  `workspace2=discord Telegram`, onto workspace 2, while a fresh
  session opens showing workspace 1 - the exact "affects several
  different applications that all launch the same way" shape
  originally reported. Confirmed live under Xvfb: adding a third
  application to that identical config line and starting a clean
  session left it running (confirmed via `ps`) but completely absent
  from workspace 1's screenshot; switching to workspace 2 showed it
  sitting there, fully rendered and normal. Fixed by adding a bar
  notification (`WindowManager::ShowNotificationOnMonitor()`, already
  used elsewhere for exactly this class of "something happened
  silently, the user should know" situation - see
  `SwitchWorkspaceOnMonitor()`'s own use of it) whenever a non-
  transient window lands on a workspace nothing is showing: reran the
  identical live reproduction afterward and the bar on workspace 1
  now reads "XTerm opened on workspace 2" for the notification's
  usual ~2.5s window. The placement decision itself is unchanged -
  this fixes the silence, not the (correct, existing) behaviour.
- **Closing a window could leave its surviving neighbours unnaturally
  narrow or stretched**, specifically whenever the neighbour being
  promoted into the freed space was itself a further-split pair, not
  a single window. Root cause, found from a direct user report and
  reproduced exactly as described before any code changed: `A |
  (B / (C|D))` - C and D side by side, sharing a short, wide slot
  under B - closing B promotes the whole `(C|D)` pair as a unit into
  B's old slot. `BSPTree::Remove()`'s collapse step has always
  promoted a survivor straight into its freed slot verbatim, which is
  exactly right when the survivor is a single leaf (see the two
  existing Collapse-on-remove tests in `tests/test_bsptree.cpp`, both
  still passing unmodified), but when the survivor is itself a split,
  its own internal direction was left exactly as it was, even though
  the area it now occupies can be a completely different shape - here,
  B's old slot is much *taller* than the short, wide space C and D
  were originally sized for, so they stayed side by side, each
  squeezed to roughly half the width they should have. Investigated
  the *insertion* side of the algorithm first, deliberately, before
  assuming the fix belonged there: six windows opened one after
  another (both in the natural most-recently-focused pattern and
  forcibly re-anchored to a single fixed window each time) produced
  sensible, non-degenerate proportions throughout, live under Xvfb -
  `DirectionForRect()`'s existing wide-slot-splits-vertically/
  tall-slot-splits-horizontally rule already self-corrects fine on
  fresh inserts. The defect was specifically in collapse, not
  insertion. Fixed with a new placement-aware `BSPTree::Remove(window,
  tilingArea, innerGap)` overload (the original geometry-agnostic
  `Remove(window)` is unchanged and still used wherever geometry
  genuinely isn't available) that, after promoting a survivor,
  recursively re-derives the direction of every split *within* that
  survivor - at any depth - against the area it actually inherited,
  using the exact same `DirectionForRect()` rule fresh inserts already
  use, via the same direction-toggle `Rotate()` uses. Ratios are never
  touched, only direction, so a manually-resized pair keeps its
  relative proportions, just applied to whichever axis now applies.
  All 6 `WindowManager.cpp` call sites updated to the new overload.
  Reproduced live under Xvfb exactly as reported - closing B in `A |
  (B / (C|D))` - before and after: before, C and D stayed side by
  side, each about half their column's width; after, they came out
  stacked top/bottom, each spanning the column's full width, visually
  confirmed via screenshot. 16 new checks in `tests/test_bsptree.cpp`
  cover the exact reported scenario (including a direct side-by-side
  comparison against the old overload, to confirm the fix - not
  incidental test setup - is what changes the outcome), a manually-
  resized ratio surviving the flip, a case where no flip is needed
  (confirming nothing spurious happens), and a 6-window,
  multiple-removal scenario asserting no leaf's aspect ratio ever
  exceeds 3:1 at any depth.
- **Focus could end up on a different window than whatever the mouse
  was actually resting over**, whenever the mismatch was caused by a
  transition where the pointer's own screen position never moved -
  only the content under it did - so neither `HandleEnterNotify()` nor
  `HandlePointerMotion()` ever had anything to react to and reconcile
  the two. Investigated (and live-reproduced under Xvfb, moving the
  pointer to a specific window first, then triggering the transition
  without moving it again) five specific cases, per the original
  report: opening a new window (checked, and deliberately left alone -
  a fresh window grabbing focus regardless of pointer position is
  itself the intended policy, not a bug); switching workspaces
  (confirmed: switching away from and back to a workspace restored
  whichever window was focused *before* leaving, discarding a pointer
  move made in between - `SwitchWorkspaceOnMonitor()`); rearranging
  via a Swap drag (confirmed: `EndSwapDrag()` never touched focus at
  all, so whichever window held it before the drag simply kept it,
  regardless of where the two swapped windows ended up); session
  restore (confirmed: `AdoptExistingWindows()` re-manages each
  surviving window in root's own child z-order, focusing each in turn
  exactly like any freshly opened window, so whichever happened to be
  *last* in that order - not the pointer, and not necessarily whatever
  was focused before Kohiko last exited, which nothing records - is
  what ends up focused); and switching monitors (not empirically
  reproducible in this sandbox's single-output Xvfb, but confirmed by
  code reading: `FocusMonitorCommand()` never moved the pointer, so
  under focus-follows-mouse the very next incidental bit of mouse
  motion on the monitor just switched *away* from would immediately
  switch focus straight back, silently undoing the switch). Fixed with
  a new `WindowManager::SyncFocusToPointer()`, called explicitly right
  after each of the four confirmed transitions: queries the pointer's
  real current position directly (`XConnection::QueryPointer()`, the
  same reasoning already established for `Initialize()`'s and
  `HandleMonitorTopologyChanged()`'s own pre-existing use of it, both
  of which this also upgrades to reconcile *window* focus, not only
  monitor focus, while it's there) and focuses whichever window is
  actually there - floating over tiled, matching every other hit-test
  in this file - under the exact same guards `HandleEnterNotify()`
  itself already uses (`general.focus_follows_mouse`, and Launcher/
  Notepad holding input focus for typing). The monitor-switch case
  needed the opposite direction instead - moving the *pointer* to
  match an explicit focus change, not focus to match the pointer,
  since syncing focus to wherever the pointer already is would just
  undo the very switch being made - so `FocusMonitorCommand()` now
  warps the pointer (`XConnection::WarpPointer()`, new) to the center
  of the newly-focused monitor instead, under the same
  `focus_follows_mouse` guard. Re-verified all three empirically
  testable cases live under Xvfb after the fix, each against an
  explicit before/after or default-baseline comparison, not just "it
  changed to *something*": workspace switch and session restore both
  now correctly focus whichever window the still-stationary pointer
  was actually resting over (session restore specifically checked
  against a same-pointer-position default-adoption baseline first, to
  rule out coincidence); the swap-drag case now correctly focuses
  whichever of the two swapped windows the drop point actually landed
  on. Also confirmed `general.focus_follows_mouse=false` correctly
  suppresses every one of these (session restore checked directly:
  focus stayed on the adoption-order default even with the pointer
  resting over a different window).
- **A Swap drag (rearranging tiled windows) could show a visible
  rendering glitch during the slide-into-place animation** - a chunk
  of one or both windows missing, cut off well short of where it
  should reach, briefly exposing bare wallpaper that neither window
  was actually covering yet. Root cause: the dragged window's
  animation starts from `m_dragCurrentRect`, which tracks the cursor
  at a fixed grab-offset for the whole drag - correct and expected
  while actually dragging (a window carried this way can legitimately
  extend partially off-screen if grabbed away from its own edge and
  dragged far enough - harmless in the moment, since nothing renders
  past the screen edge regardless), but wrong as an animation's
  *starting* rect: the clipped, off-screen portion isn't "there" for
  the tween to visibly grow out of, so its early frames render
  noticeably smaller than they should, and since the swap target is
  sliding in from the opposite direction at the same time, the two can
  visibly fail to meet in the middle. Confirmed live under Xvfb before
  writing any fix: a rapid burst of screenshots taken immediately after
  a drop (this needed catching a ~160ms window, not something a single
  screenshot after a `sleep` would ever show) caught it precisely -
  precise pixel measurement of the captured frame confirmed the dragged
  window's visible edge cut off well short of the screen edge, with a
  gap of untouched wallpaper on the far side. Fixed by clamping
  `fromRect` to the drop monitor's own work area
  (`Rect::ClampedTo()`, pre-existing, already used elsewhere for
  floating windows - this is its first use here) before either
  animation starts, in both the successful-swap and the
  no-valid-target snap-back branches of `EndSwapDrag()`, which share
  the same underlying rect. Re-verified with the identical live
  reproduction afterward: the dragged window's visible width now
  matches its true width from the very first captured frame, with no
  gap anywhere - confirmed by the same precise pixel measurement, not
  just a visual glance. Also specifically re-checked the snap-back
  case (drag far off-screen, release over no valid target) - clean
  there too.
- **A startup/autostart application opening while the screen was
  locked could completely cover Kohiko's own LockScreen** - not
  partially, not a corner peeking through, but the entire lock surface
  (clock, username, password field, all of it) hidden behind an
  ordinary application window, with nothing on screen indicating the
  session was even locked anymore. Confirmed live under Xvfb before
  writing any fix, and it was worse than the report alone suggested: a
  single plain `xterm` opened after locking was enough to hide the
  lock screen completely. Root cause: `LockScreen::Lock()` raises
  itself once, at the moment the screen locks, but nothing ever raised
  it again afterward - `RaiseModalWindows()`, called at the end of
  every `Arrange()` (which `Manage()` itself calls before mapping any
  newly-opened window, autostart included) specifically to give
  something the "last word" on stacking order, only ever considered
  Launcher and Notepad, never LockScreen. Real keystrokes were never
  actually at risk either way - `Lock()`'s exclusive `XGrabKeyboard`/
  `XGrabPointer` (see its own comment for why a cooperative focus
  model isn't enough for a lock screen specifically) means input goes
  to LockScreen regardless of what's stacked where - but a user who
  can't *see* the password field they're typing into is exactly the
  kind of broken this was supposed to prevent. Fixed by having
  `RaiseModalWindows()` check `LockScreen::IsLocked()` first,
  unconditionally, and return immediately if so - nothing else gets a
  say in stacking order while locked, Launcher/Notepad included (never
  reachable while locked in the first place given the exclusive grab,
  but this is the belt to that braces). Re-verified with the identical
  live reproduction afterward, plus the multi-application case the
  original report specifically called for: three separate windows
  opened one after another while locked, lock screen fully intact and
  visible throughout every single one. Also verified end to end past
  where the original report stopped: a real, PAM-authenticated unlock
  correctly restores full normal desktop stacking and focus afterward
  - the window that had been hidden underneath the whole time appeared
  correctly tiled and focused the moment the screen unlocked.
- **A Kohiko that crashed (or was killed) while the screen was locked
  resumed into a completely unlocked desktop** on the automatic
  restart `kohiko-session` performs - no lock screen, no password
  prompt, nothing on screen to say a crash had even happened.
  Discovered while verifying the LockScreen stacking fix just above,
  investigating startup ordering more broadly rather than stopping
  once that specific report was closed: confirmed directly by locking,
  then `kill -9`-ing the running Kohiko process to simulate a crash,
  and watching kohiko-session's own automatic restart come up fully
  exposed - workspaces, bar, everything. Root cause: a restarted
  Kohiko process has no memory of its own of what state the previous
  one was in: `SessionStore` saves window/workspace layout but never
  lock state, and `RecoveryMode`'s own existing crash marker (see its
  header comment) is specifically scoped to startup - it's cleared the
  moment a session reaches a stable running state, long before a much
  later crash mid-session would ever happen. Fixed with a new,
  narrowly-scoped `LockRecovery` class, deliberately the same shape as
  `RecoveryMode` itself: a small marker file, written whenever
  `LockScreen` locks (any trigger - keybind, `kohikoctl`, idle
  suspend, `loginctl lock-session`) and removed whenever it unlocks
  again normally, via the lock-state-changed callback `Initialize()`
  already wires up for an unrelated purpose (relaying to logind). If
  the marker is still there the next time Kohiko starts - the previous
  process ended without ever reaching the "removed" half - Kohiko
  locks again immediately, independent of the `lockscreen.after`
  config setting entirely (this is a safety recovery, not a matter of
  preference). Also cleared unconditionally on a clean
  `WindowManager::Shutdown()`, so a deliberate logout while still
  locked doesn't cause the next, entirely fresh login to come up
  pre-locked for no reason - this is purely about surviving a crash,
  not about remembering lock state across an intentional session end.
  Re-verified live in both directions, not just the one the bug
  report described: locking, then crashing, correctly resumes locked
  (log confirms: "the screen was locked when the previous session
  ended unexpectedly - locking again"); unlocking normally, then
  crashing, correctly resumes unlocked, with no spurious re-lock. 5
  new checks in `tests/test_lockrecovery.cpp`.
- **Mouse-wheel scrolling in kohiko-audio's device list (and,
  sharing the same `ScrollView`, kohiko-network's/kohiko-bluetooth's
  lists) only worked over the sliver of "dead space" between rows -
  hovering over a volume `Slider`, a "Mute"/"Unmute" `Button`, or a
  device row itself and scrolling did nothing.** On a window short
  enough for a device list to overflow (easy to hit well above the
  documented ~420x360 floor with more than two or three devices
  present), this made rows below the fold effectively unreachable:
  input devices, "Advanced Settings", anything past whatever fit in
  the visible area. Root cause, confirmed by instrumenting the actual
  dispatch path in a live Xvfb session rather than assumed from
  reading the code: `UiWindow::HandleEvent()`'s `Button4`/`Button5`
  branch reused the same `HitTest()` ordinary clicks use, which -
  correctly, for a click - always resolves to the *most specific*
  `WantsInput()` widget under the pointer, and called `OnScroll()` on
  that widget. Only `ScrollView` overrides `OnScroll()`; every other
  widget (`Slider`, `Button`, `ListRow`, `TextField`) silently no-ops
  it via the `Widget` base class default. Debug logging added
  temporarily to both the dispatch site and `ScrollView::OnScroll()`
  itself showed the real sequence directly: scrolling over a "Mute"
  button produced a valid, non-null hit target and zero
  `ScrollView::OnScroll()` calls; scrolling over genuine dead space
  produced a null target (a *different*, previously-unnoticed gap -
  see below) and also zero calls. Fixed with a second, purpose-built
  traversal, `Widget::WantsScroll()` (default `false`, overridden
  `true` only by `ScrollView`) and `UiWindow::HitTestForScroll()`,
  which looks for the nearest enclosing widget with `WantsScroll()`
  instead of the deepest `WantsInput()` one - so a wheel event finds
  the scrollable container regardless of what's drawn on top of it at
  that exact pixel. Both traversals are `static` (they never touched
  `UiWindow`'s own state to begin with) and made public specifically
  so they're callable from a test without a live X11 `Display`.
  Separately, `ScrollView` had no visual indicator of any kind that
  content overflowed - even with scrolling now working, a user had no
  way to *discover* there was more below the fold except by trying it
  blindly. Added a minimal overlay scrollbar thumb (`ScrollView::
  ComputeThumbRect()` - pure geometry, factored out for the same
  testability reason as the traversal above - drawn in `Draw()` only
  when content actually overflows), sized proportionally to the
  visible fraction and positioned by scroll offset, with no drag
  interaction of its own (a cue, not a second scrolling mechanism to
  keep in sync with `OnScroll()`'s own clamping). Live-verified in
  Xvfb against a real `kohiko-audio` with actual PipeWire nodes (three
  `Audio/Sink` + two `Audio/Source` virtual devices created via
  `pw-loopback`, not the empty "no devices" state): before the fix,
  eight scroll-wheel events over the "Mute" button at 420x500 produced
  an unchanged screenshot; after, the same input scrolled the list
  down far enough to reveal "USB Condenser Microphone" and "Advanced
  Settings", scrolled back up cleanly, and ordinary clicks (confirmed
  separately: "Mute" correctly flips to a red-toned "Unmute") were
  unaffected, since the click path itself was never touched. 13 new
  checks in `tests/test_scrollhittest.cpp`, covering the exact
  Button-inside-ScrollView reproduction, the dead-space case, a point
  genuinely outside the `ScrollView`, a `Button` with no enclosing
  `ScrollView` at all, and the thumb geometry (no-thumb-when-it-fits,
  top/bottom clamping, and the minimum-size floor for an extreme
  content/viewport ratio).
- **kohiko-network's "Connect" button prompted for a Wi-Fi password on
  every single manual connect to a secured network, even when
  NetworkManager already had a saved, working secret for it - the
  prompt had to be clicked/typed through (even submitting it blank
  happened to work, but only after going through it) every time,
  while an autoconnect reconnection to the same network worked
  silently in the background.** A prior report that the password
  field itself was numeric-only was checked directly against the
  restored source rather than assumed, and found false again, exactly
  as an earlier phase's own investigation already concluded (see this
  same version's "Investigated, not changed" section):
  `PromptForPassword()`'s `KeyPress`
  handling accepts any byte `XLookupString()` returns that isn't a C0
  control character, confirmed both by reading the code and, this
  time, by direct live input - typing `abCD123!@#` into a real modal
  under Xvfb produced ten masked characters, not a truncated/rejected
  result. The *actual* reported behavior traced to
  `NetworkWindow.cpp`'s connect handler, not the field: it called
  `PromptAndConnect()` for literally every access point with
  `secured == true`, with nothing checking whether NetworkManager
  could already supply a secret for that exact SSID. The backend half
  of this - `ConnectToAccessPoint()` reusing an existing saved
  connection's secret when given an empty password rather than
  creating a duplicate - has worked correctly since 0.20.3's
  `BytesToString()` fix; the UI simply never took advantage of it,
  showing the prompt unconditionally regardless of whether anything
  meaningful would happen with what the user typed into it. Fixed
  with `NetworkManagerClient::HasUsableSavedSecret(ssid)`: finds a
  saved `802-11-wireless` connection matching `ssid` the same way
  `ConnectToAccessPoint()` already does, then calls the connection's
  own `GetSecrets("802-11-wireless-security")` - a separate,
  permission-gated D-Bus call NetworkManager deliberately excludes
  from `GetSettings()` for the same reason a settings file wouldn't
  normally embed its own passwords in plain sight - and returns
  whether a non-empty `psk` actually came back. The connect handler
  now only calls `PromptAndConnect()` when this returns false;
  otherwise it takes the same direct-connect path an open network
  already used. Separately, and part of the same "letters, digits,
  symbols, **and pasted text**" requirement: the password modal had no
  paste support of any kind - no `SelectionNotify` handling existed at
  all. Added both conventional X11 paste gestures (Ctrl+V from
  CLIPBOARD, middle-click from PRIMARY), sharing a
  `FilterPastedPasswordText()` helper (pulled out as pure logic, not
  inlined into the X11 handler, specifically so it's testable without
  a live selection round trip) that strips C0 control characters and
  DEL - a trailing newline, near-universal when copying from a
  terminal or password manager, would otherwise become a literal
  character in the password - while passing multi-byte UTF-8 through
  untouched. Live-verified end to end against a purpose-built mock
  NetworkManager D-Bus service (`tests/mock_networkmanager.py`, a real
  `dbus-python`/GLib service on a private, throwaway system bus - not
  a real NetworkManager or any real Wi-Fi hardware) with two saved
  connections (one with a usable secret, one without) and four scanned
  access points: connecting to the one with a saved secret produced no
  second window at all and the call log showed `GetSecrets` -in
  `ActivateConnection` directly; connecting to the one without a
  usable secret produced a real second top-level window (found by
  diffing the X11 window tree - the modal, it turns out, sets no
  `_NET_WM_NAME`/`XStoreName` at all, so searching for it by name finds
  nothing, a real if inconsequential gap noted below); typing directly
  into that modal, pasting into it from a real `xclip`-owned CLIPBOARD
  selection, and middle-clicking a real PRIMARY selection into it all
  correctly appended masked characters matching the source text's
  length. 8 new checks in `tests/test_networkwindow.cpp`
  (`FilterPastedPasswordText()` - control characters, a trailing
  `\r\n`, embedded tabs, UTF-8, DEL, empty input) and 7 new checks in
  `tests/test_networkmanager_live.sh` (a genuine round trip through
  the mock covering all four cases this fix needs to get right: an
  existing usable secret skips the prompt and reuses without a
  duplicate profile; a saved-but-unusable secret still prompts; a
  freshly typed password is persisted via `Update()` on the *same*
  connection rather than a new one; a genuinely new network still
  correctly uses `AddAndActivateConnection()`), gracefully skipped if
  `python3-dbus`/PyGObject aren't available rather than failing the
  suite over missing optional infrastructure.
- **Telegram, FeatherPad, Flameshot, and any other application
  launched the same way could fail to open a usable window at all -
  not a layout glitch, a completely invisible, unmanaged X11 window,
  permanently.** Not assumed to be Telegram-specific, and it wasn't:
  the actual mechanism, once found, applies identically to any
  application, confirmed with a synthetic reproduction rather than
  any specific real one (see the note at the end of this entry on
  why). Root cause, traced through `WindowManager::Manage()` down to
  `XConnection::IsXEmbedWindow()`: 0.20.2's fix for a real, separate
  problem (a soon-to-be-docked system tray icon flashing into a full
  tile for a few frames before `SystemTray::DockIcon()` reparents it
  away) checked only whether a window carried the `_XEMBED_INFO`
  property, and treated that as *permanent, unconditional* proof a
  dock request was coming - if it never actually arrived, `Manage()`
  had already returned early, before adding the window to the
  repository or calling `MapWindow()`, and nothing else in the
  codebase would ever revisit that decision. Confirmed directly: a
  small, configurable, real X11 client
  (`tests/live/x11_test_client.cpp`, built for this investigation, not
  a mock of anything) creating an ordinary top-level window was
  correctly tiled full-screen by a real `kohiko` WM under Xvfb; an
  otherwise byte-for-byte identical window additionally carrying
  `_XEMBED_INFO` stayed frozen at its original creation geometry,
  invisible, indefinitely. Reading `SystemTray.cpp` confirmed the
  *actual* trigger for real tray docking is a separate, asynchronous
  `SYSTEM_TRAY_REQUEST_DOCK` `ClientMessage` sent to the
  `_NET_SYSTEM_TRAY_S<screen>` selection owner - nothing to do with
  the `MapRequest`/`Manage()` path at all - so the property's presence
  was never actually proof a dock request would follow: `_XEMBED_INFO`
  is a general-purpose X11 embedding protocol, not exclusive to system
  trays, and even a genuine tray icon's dock message is a fundamentally
  separate, asynchronous event that nothing guarantees will ever
  arrive (no tray host, a slow/buggy client, a race). Fixed with a
  bounded fallback rather than either extreme: `Manage()` still holds
  off mapping a window carrying `_XEMBED_INFO` immediately (preserving
  the original, legitimate no-flash behavior for the common, fast-dock
  case - proven still necessary, not just assumed, per the "what
  breaks" check below), but now records it with a 2-second deadline
  (`m_pendingXEmbedWindows`, checked once per `Tick()` via the new
  `CheckPendingXEmbedWindows()`); if a real dock request hasn't
  claimed it by then, it falls back to managing the window normally
  (`Manage(id, /*skipXEmbedCheck=*/true)`). The reverse race - a dock
  request arriving *after* the timeout already tiled the window - is
  also handled: `WindowManager::HandleClientMessage()` now unmanages a
  window `SystemTray::HandleClientMessage()` (whose return type
  changed from `void` to the docked window, or `0`/`None`) reports as
  just-docked, if it finds that window already sitting in the
  repository; `Unmanage()` only ever touches Kohiko's own bookkeeping,
  never the window's actual X11 state, so calling it after
  `DockIcon()` has already reparented the same window elsewhere is
  safe. A new `SystemTray::IsDocked()` lets the timeout sweep
  recognize a window that got claimed in the meantime, as a second,
  redundant line of defense alongside the immediate cleanup in
  `HandleClientMessage()`. Per this investigation's own explicit
  instruction not to simply remove the original check without proving
  what breaks: temporarily disabled it (`if (false && ...)`) and
  re-ran the genuine-dock scenario with sequencing debug logs at both
  `m_repository.Add()` and `DockIcon()` - confirmed directly, not
  reasoned about, that the tray icon window really does get added to
  the repository (tiled as an ordinary window) *before* `DockIcon()`
  ever runs on it, exactly the cosmetic regression the original check
  existed to prevent, and exactly why this fix keeps the fast path
  rather than replacing it outright. Live-verified (real `kohiko`
  under Xvfb, three real windows: an ordinary control, an
  `_XEMBED_INFO` window that never receives a dock request, and a
  genuine tray icon that sends a real `SYSTEM_TRAY_REQUEST_DOCK` via
  `XSendEvent`): the control tiles immediately; the never-docked
  window stays untouched for the first second, then is correctly
  tiled once the timeout fires - no longer permanently invisible;
  the genuine tray icon is correctly reparented into the tray
  container, resized to fit (confirmed via `xwininfo -id`, parented
  under the tray's own container window, `Map State: IsViewable`,
  resized from its 24px request down to the tray's icon size), never
  once observed at the root level at its raw creation size, and
  *stays* correctly docked even after the same 2-second window
  elapses - the fallback doesn't second-guess a dock that already
  succeeded. One test-tooling bug turned up and was fixed along the
  way, worth naming so it isn't mistaken for a Kohiko bug later: the
  first version of `x11_test_client` closed itself on *any*
  `ClientMessage`, not just a real `WM_DELETE_WINDOW` - which meant it
  exited the instant `DockIcon()` correctly sent it a spec-compliant
  `XEMBED_EMBEDDED_NOTIFY`, briefly looking like docking had crashed
  the client rather than succeeded. 6 new checks in the live-session
  `tests/test_xembed_dock_timeout.sh` (gracefully skipped if
  Xvfb/xwininfo aren't available), covering exactly the scenarios
  above against a real WM. On testing the specific named applications:
  Telegram, FeatherPad, and Flameshot aren't available in this
  environment (no network access to install them, and Telegram/
  FeatherPad are heavy GUI binaries beyond what a minimal
  reproduction needs) - instructed, at the top of this same
  investigation, to look at the common mechanism first rather than
  assume anything Telegram-specific, and that mechanism (a window
  carrying `_XEMBED_INFO` with no dock request following it) is what
  was actually reproduced and fixed, independent of which application
  triggers it. Whether any of these three specifically hit this exact
  path (rather than some other cause) is not something this
  environment can confirm directly - flagged here rather than claimed.

### Changed
- **The bar no longer displays the focused window's title.** This was
  a deliberate, working, intentional feature (`Bar::SetTitle()`/
  `Redraw()` drawing `m_title`), not a bug - confirmed by direct
  testing (mouse moved to multiple positions along the bar produced no
  text tied to cursor position anywhere, ruling out genuine *hover*
  text) and by reading the code, which shows it as a straightforward
  status-bar display of `_NET_WM_NAME` for whichever window currently
  holds real X input focus. Removed per explicit request, since it
  read as unwanted "what's under the mouse" information rather than
  the intended status display. The change is deliberately minimal and
  reversible: `Bar::SetTitle()` and `m_title` are both left in place -
  `WindowManager` still calls `SetTitle()` on every focus/title change
  via `UpdateAllBars()`, it's just a harmless no-op as far as anything
  visible goes now - so no call sites needed touching, and the display
  can be wired back into `Redraw()` again in one line if this is ever
  wanted back. `_NET_WM_NAME` itself is still read and still used
  internally (`windowrule=title:` matching, and to know when a redraw
  is worth triggering); only the on-screen display in the bar changed.

### Added
- `tests/test_eventloop.cpp` (9 checks, part of `make test`/`ctest`,
  unconditional - no X11/D-Bus dependency): covers
  `TickSchedule::PullForward()`/`IsDue()`/`TimeUntilDue()` directly
  with synthetic, offset-based timestamps, in a fraction of a second.
  It cannot exercise `EventLoop::Run()` itself (a real, blocking,
  X11-connected loop), which is why the live-session churn test
  described above, not this unit test alone, is what actually confirms
  the fix end to end.
- `tests/test_windowplacementnotice.cpp` (6 checks, unconditional): the
  new `WindowPlacementNotice::BackgroundPlacementText()` is a small,
  free, header-only function (`include/WindowPlacementNotice.h`) with
  no `WindowManager`/X11 dependency, deliberately factored out the
  same way `TickSchedule` was, purely so this is directly testable.
  It covers the text formatting only, including the empty-`WM_CLASS`
  fallback and a multi-word app name; it cannot exercise the actual
  *decision* of when `Manage()` calls it, which is what the live
  Xvfb reproduction described above under `### Fixed` confirms
  instead.
- 16 new checks in `tests/test_bsptree.cpp` (unconditional, no X11
  dependency, pure tree/geometry logic) for the collapse-on-remove
  direction fix above: the exact reported scenario end to end, a
  direct comparison against the unmodified old `Remove(window)`
  overload confirming the fix (not incidental test setup) is what
  changes the outcome, a manually-resized ratio surviving the flip
  onto the other axis, a case that needs no flip at all, and a
  6-window/2-removal scenario asserting no leaf's aspect ratio exceeds
  3:1 at any depth in the tree.
- `tests/test_rect_clamping.cpp` (11 checks, unconditional, pure
  struct/arithmetic logic - no dependency beyond `Types.h` itself):
  the first dedicated test coverage for `Rect::ClampedTo()`, which
  already existed and was already used elsewhere (floating windows)
  but had none before - written primarily to lock in the exact
  scenario behind the Swap-drag animation fix above (an off-screen
  position whose size already fits gets repositioned, never resized),
  plus the right/bottom-edge equivalent, a genuinely oversized rect
  actually needing a resize, and `borderWidth` being accounted for.

### Investigated, not changed
- The login/autologin architecture (`AutologinConfigurator`,
  `Authenticator`, `LockScreen`'s username handling) was checked
  end to end against the intended flow - display-manager/autologin
  starts Kohiko with no username prompt of its own, Kohiko's own
  LockScreen gates access with a password only - and found already
  correct, not requiring a code change. Confirmed by direct code
  reading (`LockScreen` resolves its displayed username via
  `getpwuid(getuid())` once at lock time, purely for display - never
  an editable field anywhere; no second username prompt exists
  anywhere in the codebase outside of `kohikoctl configure-autologin`
  itself, which is a one-time *administrative* setup command run once
  with `sudo` to tell the display manager which user to auto-login as,
  not something an end user sees during ordinary day-to-day login, and
  therefore not "the DM's user-selection functionality" being
  replaced) and then verified live end to end via the actual entry
  point a display manager invokes (`kohiko-session`, not a shortcut):
  with `lockscreen.after=always` set, launching `kohiko-session`
  showed the lock screen immediately, with "kohikouser" already
  correctly filled in with no prompt of any kind, and a real,
  PAM-authenticated password-only unlock completed the flow correctly.
  See the LockRecovery fix above for what this same investigation did
  turn up.
- The bar's clock cannot itself "run fast" independent of the
  system clock, and does not here: `Bar::Redraw()` calls
  `std::time(nullptr)` fresh on every single redraw (`src/Bar.cpp`)
  with no counter or incremental state anywhere in the display path -
  read directly, then confirmed empirically, not just by inspection:
  five screenshots of the running bar's clock taken at 5-second
  intervals under a live Xvfb session matched `date -u`'s own output
  exactly every time, with zero drift across the whole 20-second
  window. A report that the displayed clock runs fast almost always
  means the underlying *system* clock is the thing drifting - a
  common symptom in virtualized/sandboxed environments specifically,
  where the guest's timekeeping can lag or run ahead of real time
  under CPU contention - which is outside anything a window manager
  reads or controls; Kohiko only ever displays whatever the OS clock
  currently says. The standard fix lives at the OS level: confirming
  a time-sync service (`systemd-timesyncd`, `chrony`, or `ntpd`) is
  installed, enabled, and actually synchronized - `timedatectl status`
  on any systemd-based system shows this directly (`System clock
  synchronized: yes/no`). No Kohiko code change would address this
  even if made, since the reported symptom sits entirely upstream of
  anything Kohiko reads.
- A document accompanying this release's original request described
  investigating a "Telegram Desktop regression between Kohiko 0.20.1
  and 0.20.3" starting from `git diff <0.20.1> <0.20.3>`. Checked
  directly: this project has never been a git repository at any point
  across its whole history (`git status`/`git log --all`/a full-
  filesystem `find -iname .git` all confirm this, independently,
  multiple times), so that specific investigation step could never
  have been carried out on this project as described. The user
  subsequently clarified they meant changes made on their own end, not
  by a prior session. Whether 0.20.2's `IsXEmbedWindow()` early-return
  in `WindowManager::Manage()` could plausibly affect a real
  application that also uses XEmbed for its own purposes (e.g. Qt's
  system-tray-icon implementation, which Telegram Desktop does use) is
  a genuine, still-open question, not confirmed true or false - it
  needs real evidence (`xprop`/debug output from an affected machine)
  to investigate further, which wasn't available this release.
- A separate claim that a prior Kohiko session had added
  double-buffering to `Bar.cpp`/`Bar.h` that "removed visible flicker"
  but "did not preserve correct redraw behavior" was also checked
  directly: `Bar`'s existing backing-`Pixmap` double-buffering
  predates this project's entire multi-session engagement (present
  in the original 0.20.0 archive, before any work described in this
  changelog's history began) - no session recorded here ever touched
  `Bar.cpp`/`Bar.h` before the real fix described above under
  `### Fixed`. The actual, real, current redraw behavior of
  `Bar`/`EventLoop` was investigated on its own merits regardless,
  independent of this disputed premise, and is what turned up the
  genuine tick-scheduling bug above.
- A claim that the Wi-Fi password field in `NetworkWindow.cpp`
  "accepts only numeric input" was checked directly against
  `PromptForPassword()`, which uses `XLookupString()` and already
  accepts any printable character (any byte `>= 0x20`). A
  codebase-wide search found the only numeric-only input validation
  anywhere is in `SettingsWindow.cpp`, for an unrelated window-rule
  workspace-number field. No fix was needed or made for this specific
  claim.
- Of the five focus/mouse consistency cases investigated above, one -
  a newly opened window grabbing focus regardless of where the pointer
  happens to be resting - was deliberately left as-is after checking
  it live: this is itself the intended, ordinary policy (matching
  essentially every tiling WM's own convention, Kohiko's own included),
  confirmed by moving the pointer over an existing window first and
  then opening a second one elsewhere - the new window correctly took
  focus, with internal state and real X11 input focus agreeing the
  whole time. Forcing focus back onto whatever the pointer happens to
  be resting on instead would have been the actual regression here,
  not a fix.
- A first look at `kohiko-audio` at an enlarged (1600x950) window
  size, by eye, suggested the content column had drifted off-center -
  a visibly larger gap on the right than the left. Measured precisely
  instead of going on that impression (`PIL`, scanning for the
  leftmost/rightmost non-background pixel on several content rows):
  the actual margins were 350px and 351px - centered, matching
  `AudioWindow.h`'s documented "content width is capped and centered
  past ~900-960px" design. No fix was needed or made; the discrepancy
  was in the eyeballed read, not the layout.
- Long device/network names (`AudioWindow`'s device rows, and by the
  same shared `DrawTextClipped()` primitive, `NetworkWindow`'s/
  `BluetoothWindow`'s own lists) are hard-clipped at the row's right
  edge with no ellipsis, cutting off mid-word at narrow widths (e.g.
  "Kohiko USB Gaming Headset with a Genuinely Long Product Name"
  becomes "...with a Genui" at 420px). Confirmed live, not fixed:
  `UiWindow::DrawTextClipped()` has no truncation-with-ellipsis logic
  at all - it draws the full string and relies entirely on the X11
  clip region to cut it off. This is a real, pre-existing gap, but in
  a primitive shared across every widget in every one of kohiko-audio/
  network/bluetooth/settings, not something specific to audio's own
  layout - fixing it well (ellipsis truncation against actual text
  metrics) belongs as its own change against `UiWindow`/`Font`, not
  folded into an audio-scoped responsiveness pass. Left as a known,
  documented gap for now rather than expanding this task's blast
  radius into a shared rendering primitive.
- kohiko-network's Wi-Fi password modal (`PromptForPassword()`)
  creates its window with `XCreateWindow()` but never calls
  `XStoreName()`/sets `_NET_WM_NAME` - the "Password for ..." text
  visible in the dialog is only ever drawn as canvas content, not set
  as the window's actual X11 name. Noticed only because it broke the
  first attempt at finding the window for live testing (`xdotool
  search --name "Password for"` found nothing even though the modal
  was genuinely open and working - diffing the full window tree by
  geometry instead confirmed it was there). Left alone: the window
  grabs the keyboard and pointer for as long as it's open, so there's
  nothing to alt-tab to or list in a taskbar regardless of what name
  it has, and giving it one is a cosmetic change unrelated to either
  half of this task (layout or credential handling).
- **kohiko-bluetooth's GUI responsiveness, unlike Audio's and
  Network's own turns, checked out clean with no bug to fix.** Live
  Xvfb testing against a purpose-built mock BlueZ D-Bus service
  (`tests/mock_bluez.py` - the same `dbus-python`/GLib approach as
  `mock_networkmanager.py`, one adapter and five devices spanning
  connected/paired-but-out-of-range/freshly-discovered, one with a
  deliberately long advertised name) at five window sizes (420x600
  narrow, 680x700 - between the toolbar-wrap and list/details-split
  breakpoints, 1500x900 enlarged, 500x950 tall-narrow, 820x380 short
  enough to overflow) found no overlapping widgets, no clipping, and
  no unexplained empty space at any of them - the toolbar wraps its
  Discoverable toggle and Scan button cleanly below 640px, the device
  list/details panel stacks below 720px, content caps and centers
  past 960px, and (confirmed directly, not assumed from the shared
  code) this same version's scroll-routing fix already applies here
  too: scrolling with the pointer directly over the "Disconnect"
  button in a short window moved the whole list rather than doing
  nothing. The Advanced Settings/Trusted-devices page was checked
  too, at both a normal and a narrow width, with the same result.
  One real, if currently harmless, thing did turn up along the way:
  `AppendDeviceSection()` had to know the details panel's height
  *before* `BuildDetailsPanel()` builds it (to size the card's own
  bounds up front), which meant two independently-maintained copies
  of the same "18 + 40 + 18 + 3\*30 + 10 + buttonsHeight + 18"
  arithmetic - one in each function, currently in agreement but with
  nothing stopping a future edit to one from silently not being made
  to the other, which is exactly the shape a real clipping/excess-
  space bug in this exact spot would take. Not a bug today, so not
  written up as a fix - but replaced both copies with a single
  `BluetoothWindow::ComputeDetailsPanelHeight()` both call, a
  behavior-preserving change confirmed via pixel diff (`PIL.
  ImageChops.difference`, empty bounding box) against a live
  screenshot taken before the change. 12 new checks in
  `tests/test_bluetoothwindow.cpp`, for all three paired/connected
  button-count states: not a fresh re-derivation of the same formula,
  but construction of the *actual* widget tree `BuildDetailsPanel()`
  produces, checked against `ComputeDetailsPanelHeight()`'s own
  output for both failure modes this task cares about - nothing
  extends past the computed height (clipping), and nothing falls
  meaningfully short of it either (excess unused space).

## Version 0.20.3

Release date: 2026-08-16

### Fixed
- **kohiko-network never actually reused or updated a saved Wi-Fi
  connection's stored password - it silently discarded every
  freshly-typed password for a network NetworkManager already had a
  profile for, and (as a direct consequence) never detected that a
  profile already existed in the first place.** Found while
  investigating a live report of a WPA2 network ("Linux for best")
  repeatedly failing with `psk mismatch reported by supplicant`. The
  handshake failure itself reproduced identically via plain `nmcli`,
  with no Kohiko process involved at all, and Kohiko's own
  process was independently confirmed (by PID, in the provided
  `journalctl` output) not to be the one making any of the specific
  failed activation attempts logged there - so that specific failure
  is not attributed to Kohiko, and no attempt was made to explain it
  away as one. Tracing `NetworkManagerClient.cpp`'s complete profile
  lookup/secret/activation path anyway (as asked, independent of
  whether the specific logged failures were Kohiko's doing) turned up
  a real, separate, verified bug in exactly that path:
  `ConnectToAccessPoint()`'s "reuse an existing saved connection for
  this SSID" check reads a saved connection's stored SSID via
  `BytesToString(wifiSection.Get("ssid"))` - and `BytesToString()`
  called `.Items()` on that value without unwrapping it first. At the
  nesting depth that value actually comes from (inside a
  `GetSettings()`-shaped nested dict), every property value arrives
  wrapped in a D-Bus Variant; reading `.Items()` off an un-unwrapped
  Variant doesn't error, it silently returns zero items. Confirmed by
  direct execution, not just by reading: a small standalone
  reproduction, and a before/after run of the new regression test
  against the pre-fix code, both show `BytesToString()` returning `""`
  for every real SSID, unconditionally.
  The practical effect: `savedSsid == ssid` never matched, for any
  network, ever - so every "Connect" click on an already-known
  network fell through to creating a brand-new connection profile via
  `AddAndActivateConnection()` instead of reusing (or correctly
  updating) the existing one, the same "duplicates/re-asks for a
  known network" anti-pattern reported against other NetworkManager
  frontends with this exact bug shape. `BytesToString()` is fixed at
  the root (an `.Unwrap()` call, safe as a no-op for any caller that
  already had an unwrapped value, so every existing call site benefits
  without behavior changing for ones that weren't broken) and moved
  out of this file's anonymous namespace into `Kohiko::` scope,
  declared in `NetworkManagerClient.h`, specifically so it's directly
  unit-testable rather than only reachable through the much larger
  surface `ConnectToAccessPoint()` exposes.
  A second, dependent fix was necessary alongside the first, not
  optional: once SSID matching actually works, the existing code
  would have found the matching saved connection and just reactivated
  it as-is - silently discarding whatever password the user had just
  been prompted for and just typed, and reproducing the exact
  "nothing I type ever seems to take effect" experience the original
  report described, just deterministically instead of intermittently.
  `ConnectToAccessPoint()` now calls `Settings.Connection.Update()`
  with a freshly-typed, non-empty password before activating a
  matched existing connection - built from the connection's own,
  just-fetched full settings (`Update()` replaces the *entire*
  connection per NetworkManager's own D-Bus reference, not a
  merge/patch, so every other section - `ipv4`, `connection`, etc. -
  is round-tripped through unchanged) with only that one section's
  `psk` (and `key-mgmt`, if not already set) added or overwritten.
- Neither of the above two, related bugs could ever have been
  observed independently of each other in practice - the second was
  unreachable until the first was fixed, and fixing only the first
  without the second would have made the user-visible symptom *more*
  consistent, not fixed, since the stale secret would then always win
  instead of sometimes.

### Added
- `tests/test_networkmanagerclient.cpp` (6 checks, part of `make
  test`/`ctest` when `libdbus-1-dev` is available, gated the same way
  `kohiko-network` itself is): constructs the exact D-Bus wire shape
  `GetSettings()` returns for a saved connection's SSID by hand
  (Variant-wrapping an array of bytes) and confirms `BytesToString()`
  decodes it correctly - and, run against the pre-fix code during
  development, confirmed the test actually fails there rather than
  passing vacuously.

### Investigated, not changed
- A real Wi-Fi association failure separately reported and reproduced
  directly on hardware (RTL8822BU / `rtw88_8822bu`, TP-Link 2357:0138,
  `linux-lts 6.18.44-1-lts`, firmware 30.20.0): 5GHz association to
  `Linux for best_5G` consistently fails
  `authenticated → associated → failed to get tx report from firmware → deauthenticated (reason 2)`,
  2.4GHz on the same adapter works normally. Matched against a
  community report describing the identical chip, identical firmware
  version, and the same failure, explicitly as a regression starting
  at kernel 6.18.4 (6.12.58 LTS and 6.17 both confirmed still
  working) - not a chronic, always-been-there issue. No accepted
  upstream fix or kernel-bugzilla tracking entry was found for this
  specific regression. This is a kernel/driver-level issue, entirely
  outside NetworkManager's or Kohiko's own code, and neither was
  modified in relation to it, per the explicit instruction not to.
  See the conversation this release's work came from for the full
  investigation and the options that were considered.

## Version 0.20.2

Release date: 2026-08-15

Both fixes below were found on a real Kohiko 0.20.1 session, not in
this project's own sandbox - the sandbox testing behind 0.20.1 wasn't
wrong about what it verified, but it verified less than it needed to:
the tray icons genuinely docked and rendered correctly there, but
nothing in that testing happened to exercise how the *window manager
itself* first classifies a brand-new tray-icon window (0.20.1's
testing never had a second, real application window open at the same
time to notice the difference against), and nothing in it ran the
exact repeated-icon-load sequence needed to expose the Imlib2 issue
addressed below reliably. Both are fixed properly here, not documented
as accepted risk.

### Fixed
- **Tray icon windows were being managed as normal application
  windows** - tiled into the BSP layout, given a taskbar entry
  (`_NET_CLIENT_LIST`), eligible for normal focus - rather than
  treated as the non-interactive infrastructure they are, alongside
  the bar itself. Root cause: `TrayIconClient::TryDock()` maps its own
  window immediately after requesting a dock, without waiting for
  `SystemTray` to actually reparent it first (see that function's own
  comment for why - briefly, so a tray icon still gets *something* on
  screen even if the dock request goes unanswered for a moment), which
  races `WindowManager::Manage()`'s ordinary `MapRequest` handling: a
  tray icon window could be fully tiled and tracked before
  `SystemTray` ever got a chance to reparent it away, leaving a
  phantom BSP tile and taskbar entry rendering nothing once the
  window's actual content moved into the tray a moment later - this
  also explains the tray icons' own visibly wrong, oversized geometry
  under 0.20.1 (BSP was resizing them to fill a tile). This is why it
  surfaced now rather than earlier: before 0.20.1's autostart fix, the
  tray icon windows this race depends on never existed on a real
  session at all. Fixed generically, not by recognizing
  `kohiko-*-tray` by name: `WindowManager::Manage()` now skips any
  window carrying an `_XEMBED_INFO` property (new:
  `XConnection::IsXEmbedWindow()`) - the freedesktop XEmbed
  specification's own required marker for any window that intends to
  be embedded into someone else's window rather than managed as a
  normal one, which `TrayIconClient::Create()` already set correctly,
  just to no effect before now. Any future tray widget built the same
  way is classified correctly automatically, with no code changes
  needed here; the actual Audio/Network/Bluetooth *app* windows
  (opened directly, not their tray icons) are unaffected and remain
  ordinary, normal, tiled windows, since they never set this property.
  Session Restore, which only ever persists currently-managed windows,
  needed no separate change for tray icons to stay out of it either -
  same root cause, same fix.
- **A real, reproducible Imlib2 SVG-loading reliability problem**,
  found via ASan/UBSan-instrumented and Valgrind-style (glibc
  `MALLOC_CHECK_`) reproduction attempts this release, is now avoided
  entirely rather than merely documented. 0.20.1 recorded this crash
  against "libimlib2-1.12.4" - that was a transcription error; the
  only Imlib2 version ever actually available in this project's own
  sandbox is 1.12.1-1.1build2, and that correction matters, because
  the *original* specific crash (a heap corruption after loading a
  particular 9-icon sequence) could not be reproduced again this
  release on that same, correct version, despite substantial
  instrumented effort (hundreds of stress cycles, ASan/UBSan, glibc's
  `MALLOC_CHECK_=3`) - it may be heap-layout/ASLR-sensitive rather
  than strictly deterministic. A *different*, highly and reliably
  reproducible failure was found this release instead: rapidly
  creating and destroying many different SVG-sourced Imlib2-rendered
  X11 Pixmaps in one process (not `UiIconCache`'s own actual usage
  pattern, which loads each unique icon once and holds it for the
  process's lifetime - that specific pattern produced zero errors
  across all 206 real Adwaita status icons tested) reliably produced
  X11 `BadPixmap` errors on ~95% of `XFreePixmap` calls. Both findings
  - one hard to reproduce, one very easy to, under different
  conditions - point the same direction: real unreliability
  specifically in Imlib2's own SVG-to-Pixmap bridge, not in the SVG
  files themselves (librsvg's own `rsvg-convert` CLI renders the exact
  same files with no issue, standalone) and not in `UiIconCache`'s
  code (a minimal, direct, raw-Imlib2-API-only reproduction with no
  Kohiko code involved hits the same `BadPixmap` pattern). Rather than
  depend on a workaround for a bridge with a demonstrated reliability
  problem, `.svg`/`.svgz` icons are now rendered through a new,
  self-contained module, `SvgRenderer` (`include/SvgRenderer.h`,
  `src/SvgRenderer.cpp`), using librsvg and Cairo directly - the same
  underlying libraries Imlib2's own SVG loader plugin uses internally,
  and genuinely the standard way most of the Linux desktop ecosystem
  (GTK included) renders SVG content, just without Imlib2's bridging
  code in between. Verified clean (zero X errors, including under
  ASan/UBSan) across the exact adversarial pattern
  (create-many-different-SVG-pixmaps-in-a-tight-loop) that reliably
  broke the old path, and across `UiIconCache`'s own real usage
  pattern. Visually, icons now render as correct, recognizable,
  anti-aliased shapes - confirmed on a real session, and actually a
  clear improvement over 0.20.1's own rendering, which (now
  understood, not just observed) was quietly producing solid,
  detail-less blocks for at least some icons rather than true
  failures. `.png`/`.xpm`/other raster icon formats are completely
  unaffected - they never went through Imlib2's SVG loader in the
  first place, and still load exactly as before.
- Per the requirement not to depend on it: `imlib_set_cache_size(0)`,
  added in 0.20.1 as a defensive (and, per that entry's own honest
  wording, unproven) mitigation for the issue above, has been removed
  from `UiIconCache`'s constructor - the real fix above makes it
  irrelevant to the SVG path it was aimed at, and it was never
  confirmed to do anything for the raster path either.

### Added
- `librsvg2-dev` (pacman: `librsvg`) joins `libdbus-1-dev`/
  `libpipewire-0.3-dev` as a build requirement for kohiko-audio,
  kohiko-network, kohiko-bluetooth, and their three tray widgets -
  `SvgRenderer.cpp` `#include`s it unconditionally, the same "no
  fallback at compile time" treatment the other two already had. Also
  added `pipewire` to `scripts/install-arch.sh`'s own package list
  while already touching it for `librsvg` - a real, pre-existing gap
  from before this release (pipewire was already a hard build
  requirement for kohiko-audio specifically; a fresh install-arch.sh
  run without it already-installed some other way silently skipped
  building all six of these binaries rather than failing loudly).
- Two new regression tests, both following the existing
  `test_monitormanager` convention of gracefully skipping (exit 0,
  not a failure) when no real `$DISPLAY` is available, so both are
  kept out of `make test`/available separately (`make
  test-windowclassification`, `make test-svgrenderer`) the same way
  `make test-monitors` already was, but are registered with `ctest`
  the same way `test_monitormanager` already is too:
  `test_windowclassification` (3 checks: `IsXEmbedWindow()`'s three
  cases above) and `test_svgrenderer` (14 checks: `CanHandle()`'s pure
  logic always runs; `RenderToPixmaps()`'s checks include the same
  adversarial many-different-SVGs stress pattern that reproduced the
  `BadPixmap` issue above, now asserting zero X errors).

## Version 0.20.1

Release date: 2026-08-13

### Fixed
- **Audio/network/Bluetooth tray icons now actually appear.** Root
  cause: `desktop/kohiko-*-tray.desktop` were correctly installed to
  `/etc/xdg/autostart` (as the 0.19.0 entry below describes), but
  nothing in Kohiko ever read that directory - `RunAutostart()` only
  ever handled `auto_start_programs=`/`workspace<N>=`, a separate,
  config-string-only mechanism, and Kohiko has no session manager of
  its own to fall back on. The three tray processes were never
  started at all, on a display-manager-launched session or a manual
  `startx` one alike - confirmed by reproducing it against a pristine
  pre-fix build first, not just by reading the code.
  `WindowManager::RunAutostart()` now also runs every `.desktop` entry
  under `Xdg::AutostartDirs()` (new: `$XDG_CONFIG_HOME/autostart` then
  `$XDG_CONFIG_DIRS/autostart`), via a new `ShouldAutostart()`
  predicate (`DesktopEntry.h`/`.cpp`) that respects `Hidden=`,
  `X-GNOME-Autostart-enabled=false`, `TryExec=`, and
  `OnlyShowIn=`/`NotShowIn=`. `SystemTray.cpp`, `TrayIconClient.cpp`,
  and all three `tools/kohiko-*-tray.cpp` were already correct and are
  unmodified by this fix - confirmed by diff against the pre-fix
  source, not just by assumption. See
  `docs/AUDIO_NETWORK_BLUETOOTH.md`'s new "Tray widget autostart"
  section for the full investigation and exactly what was tested
  (a real Xvfb X server, a real D-Bus session bus, and a real
  PipeWire/WirePlumber stack, not just a code read).
- `IconResolver::Resolve()` now retries a bare icon name with a
  `-symbolic` suffix if the exact name isn't found anywhere in the
  theme chain. Found while verifying the fix above: with autostart
  fixed and a real, currently-installed Adwaita theme configured, all
  three tray icons docked successfully but rendered as entirely blank
  squares, because Adwaita (like most actively-maintained themes)
  only ships modern status-icon names like
  `network-wireless-signal-excellent` under a `-symbolic` suffix.
  Affects the launcher's own icon lookups too (same `IconResolver`),
  though only as an additional fallback attempted after every existing
  lookup already failed, so it cannot change the result of a lookup
  that previously succeeded.
- `make test` was silently incomplete on any system with XRandr
  development headers present (i.e. most real installs, including a
  default Arch one, since `libxrandr` is already a listed
  dependency) - `build/test_sessionstore` and
  `build/test_wallpapermanager` didn't link `-lXrandr` despite pulling
  in `MonitorManager.cpp`, so `make test` silently stopped partway
  through instead of running the remaining test binaries. Unrelated to
  the tray fix above; found only because a full, honest `make test`
  run was needed to verify it.

### Changed
- Kohiko now sets `$XDG_CURRENT_DESKTOP=Kohiko` at startup
  (`Application::Run()`) if nothing has already set it, without
  overwriting an existing value. A display manager that honours
  `desktop/kohiko.desktop`'s `DesktopNames=Kohiko` typically sets this
  already; a manual `startx`/`~/.xinitrc` launch never did, since
  there's no display manager involved to make that translation -
  meaning `OnlyShowIn=`/`NotShowIn=` on any autostart entry could
  silently behave differently between the two launch paths. Found
  while investigating the tray fix above, though it doesn't affect
  Kohiko's own three tray `.desktop` files, which don't set either key.
- `UiIconCache`'s constructor now calls `imlib_set_cache_size(0)`,
  disabling Imlib2's own internal image cache (distinct from, and not
  a replacement for, `UiIconCache`'s own separate pixmap-level cache,
  which is unchanged) - a standard, zero-downside mitigation for a
  class of Imlib2 correctness bug when loading many small images in
  one process. Added defensively; see "Known issues" below - it did
  not conclusively fix the specific crash found this release.

### Added
- Two new unit test binaries, wired into `make test` and `ctest`
  alike: `test_desktopentry` (27 checks: `ShouldAutostart()`'s
  handling of `Hidden=`, `X-GNOME-Autostart-enabled=`, `TryExec=`,
  `OnlyShowIn=`/`NotShowIn=`, and specifically that `NoDisplay=true`
  does *not* block autostart the way it blocks menu display; plus
  `Xdg::AutostartDirs()`'s priority order) and `test_iconresolver` (7
  checks: the `-symbolic` fallback above, including that it can't
  double up on a name that already ends in `-symbolic`).

### Known issues
- **An unresolved Imlib2/librsvg crash risk**, found (not caused) by
  the icon-resolver fix above: once real status-icon SVGs were
  actually being loaded, loading a specific sequence of several
  different ones in a row - the pattern a tray widget's icon naturally
  follows as its status changes over time - reproducibly corrupted the
  heap in this project's own Ubuntu 24.04 sandbox (`libimlib2-1.12.4`/
  `librsvg2-2.58.0`). Isolated to Imlib2's own SVG-loading path
  specifically (`rsvg-convert`, librsvg's own CLI, renders the exact
  same files fine standalone; a minimal reproduction using raw Imlib2
  calls only, no Kohiko code at all, hits the same crash) - not a bug
  in `UiIconCache`, `IconResolver`, or anything else in this release.
  Deterministic given a fixed load sequence, but sequence- and file-
  specific (11 of the 13 real icon names the three tray widgets can
  request were individually confirmed not to trigger it). Disclosed,
  not fixed - root-causing a third-party rendering library's own
  internals is well outside this release's scope, and unconfirmed
  against Arch Linux's actual `imlib2`/`librsvg` package versions,
  which likely differ from this sandbox's. See
  `docs/AUDIO_NETWORK_BLUETOOTH.md`'s "Icon loading" section for the
  full isolation work and a practical workaround.

## Version 0.20.0

### Added
- Wallpaper support: independently configurable per monitor and per
  workspace, applied the standard X11 way (one composite `Pixmap`
  spanning every connected monitor, set as the root window's
  background - the same technique `feh`/`nitrogen`/`xwallpaper` use, so
  gaps between tiled windows and empty workspaces show it through for
  free, no separate "wallpaper window" needed). New `wallpaper.default`/
  `wallpaper.mode`/`wallpaper.background_color`, plus repeatable
  `wallpaper.monitor=<name>,path=...,mode=...` and
  `wallpaper.workspace=<id>,path=...,mode=...` rules (workspace rule
  wins over monitor rule wherever both could apply to the same screen
  at once) using the exact same `key,key=value,...` shape `monitor=`/
  `windowrule=` already use. Four real scale modes (fill/fit/center/
  stretch) via a new shared `ImageRenderer` class, built on a single
  Imlib2 `imlib_render_image_part_on_drawable_at_size()` call per mode
  with different source/dest rectangle math - verified with 33 unit
  tests covering every mode against both the six shipped wallpapers'
  own aspect ratio and several target resolutions (including two cases
  where an initial test draft had Fit's letterbox-vs-pillarbox
  direction backwards; independently re-derived the math to confirm
  the implementation was correct and fixed the test, not the code).
  Live-reloads automatically on file changes (`inotify`, watching each
  resolved wallpaper's containing directory - the same
  atomic-replace-safe approach `AppDirWatcher` already uses - rather
  than the file itself, so both an in-place edit and an editor's
  atomic-save-via-rename are both caught correctly) via a new
  `WallpaperManager` class, whose parsing/priority-resolution logic
  (19 checks, `test_wallpapermanager`) is fully unit tested against
  real `Config`/`Monitor`/`Workspace` objects. Six wallpapers now ship
  with Kohiko itself (`assets/wallpapers/`, installed to
  `/usr/local/share/kohiko/wallpapers/`), with `wallpaper.default`
  already pointing at one of them in `config/default.conf` out of the
  box. New `wallpaper.monitor=`/`wallpaper.workspace=` sections in
  Kohiko Settings (raw-text editing, same as `bind=`/`exec.`).
- Lock screen background image gained the same four real scale modes
  above (`lockscreen.background_mode`) - it was previously always
  stretched, via its own separate, less capable Imlib2 loader, now
  replaced by the shared `ImageRenderer`. New
  `lockscreen.use_desktop_wallpaper`: when `lockscreen.background_image`
  is left empty, shows whatever the desktop wallpaper currently
  resolves to for each monitor instead of the plain
  `lockscreen.background_color` - an explicit `background_image` still
  always takes priority when set. `LockScreen::Lock()`/`Reposition()`
  previously each had their own copy of the per-monitor pixmap-loading
  loop; consolidated into one shared `RenderBackgroundPixmaps()`.
- `kohikoctl configure-autologin [--undo]`: opt-in, interactive
  display-manager autologin setup, backed by a new
  `AutologinConfigurator` class. Detects the active display manager
  (the systemd `display-manager` service symlink, falling back to
  known binaries), refuses outright if autologin is already configured
  for it anywhere (main config file or a drop-in directory - existing
  autologin configurations are never modified or overwritten), shows
  exactly what will be created, and only ever writes anything after an
  explicit confirmation prompt that **defaults to No**. LightDM and
  SDDM get full support, via a single new drop-in config file each
  (`.../lightdm.conf.d/60-kohiko-autologin.conf`,
  `.../sddm.conf.d/60-kohiko-autologin.conf`) rather than an in-place
  edit of the existing `lightdm.conf`/`sddm.conf` - the original file
  is never touched, and `--undo` is always exactly "delete that one
  file". GDM is detected but deliberately left to manual documentation
  (no equivalent drop-in mechanism for this setting - only one shared
  `custom.conf` this tool has no business assuming the rest of the
  structure of); any other or ambiguous case also falls back to
  documentation rather than guessing. No plaintext password is ever
  read, stored, or handled - only a username gets written, to a file
  the display manager already reads for exactly this purpose.
  `AutologinConfigurator`'s every filesystem path is parameterized by a
  `root` argument (defaulting to `/`) specifically so this could be
  genuinely, thoroughly tested (30 checks,
  `test_autologinconfigurator`, covering detection - including
  ambiguous/unknown cases - existing-config checks across main-file and
  drop-in variants, section-scoped INI parsing correctness, refusal
  behavior, and undo) against a real throwaway fake filesystem tree
  rather than reviewed by inspection alone; `tools/kohikoctl.cpp`'s
  actual CLI/prompt flow was additionally verified for real, end to
  end, inside an isolated mount namespace with a fake `/etc` bind-
  mounted over the real one (detection, full configure with the exact
  written file content, refuse-on-existing, undo, and the empty-input/
  explicit-`n` "default is No" cases all confirmed against the real
  binary, not just the library).
- `kohiko-session`: a new, minimal POSIX shell wrapper that's now the
  actual session entry point a display manager (or `~/.xinitrc`)
  launches (`Display Manager -> kohiko-session -> kohiko`), providing
  session-level crash supervision on top of - not instead of -
  `RecoveryMode`'s own internal, config-focused recovery: on a clean
  exit, propagates it and stops (a deliberate logout); on a crash,
  restarts with exponential backoff (1s, 2s, 4s, ... capped at 30s),
  up to 5 consecutive failures before giving up and letting the
  session fail rather than looping forever; a crash-free run of at
  least 30s resets that count, so one crash after hours of normal use
  still gets the full restart budget. Forwards SIGTERM/SIGINT to the
  running `kohiko` (falling back to SIGKILL if it doesn't exit within
  10s) rather than treating an intentional session-end signal as a
  crash to restart from. The two systems need zero coordination:
  `RecoveryMode` decides what a *given* start of `kohiko` does; this
  script only decides whether there's a next one at all. Without a
  wrapper at all, a single crash simply ends the session outright -
  `RecoveryMode`'s own safe-defaults logic would never even get a next
  launch to run on. Thoroughly tested against real fake-`kohiko`
  stand-ins covering every branch (`tests/test_kohiko_session.sh`,
  wired into `make test`/`ctest`) - a genuine, non-mocked functional
  test, unlike most of this phase's other C++ changes, which this
  sandbox can't compile against real Xft/D-Bus headers to test
  end-to-end.
- The `xsessions` `.desktop` entry (letting Kohiko appear as a
  selectable session in display managers) is no longer Arch-only: a
  checked-in `desktop/kohiko.desktop` (`Exec=kohiko-session`, not
  `kohiko` directly - see above) is now installed by the plain
  `make install`/`cmake --install` path too, at the fixed
  `/usr/share/xsessions` every display manager actually scans -
  deliberately not `$PREFIX`-relative, the same kind of exception
  already made for the pixmaps icon fallback just below.
  `scripts/install-arch.sh` no longer generates its own separate copy
  of this file (it now comes from `make install` like everything
  else) and points its `~/.xinitrc` fallback at `kohiko-session` too.
- Native lock screen now integrates with systemd-logind's session-lock
  mechanism instead of being an isolated WM feature: a new
  `SessionLockBridge` class (same raw-libdbus/private-connection shape
  as `ScreenSaverInhibitor`) subscribes to the current session's own
  `org.freedesktop.login1.Session` `Lock` signal - so `loginctl
  lock-session`, a suspend hook, or any other standard tool asking
  this session to lock reaches Kohiko's real `LockScreen`, the same as
  every other way of locking it - and calls `SetLockedHint()` after
  every genuine lock/unlock transition (via a new
  `LockScreen::SetLockStateChangedCallback()`, since `Unlock()` is
  only ever called internally from `HandleKeyPress()`), so
  `loginctl session-status`/a display manager's user switcher sees the
  truth. Deliberately one-way: does not subscribe to logind's own
  `Unlock` signal, since honoring an external unlock request would
  mean bypassing `LockScreen`'s PAM-backed `Authenticator` entirely -
  a second, weaker authentication path this exists specifically to
  avoid creating. No new lock screen, no duplicated authentication, no
  plaintext-password handling beyond what `Authenticator` already did.
  Resolves this session's own logind session via
  `Manager.GetSessionByPID(getpid())`, not `$XDG_SESSION_ID`, so it
  still works even where that variable isn't set. Gracefully
  unavailable (falls back to exactly today's local-only lock screen
  behavior) with no logging on any system without a session bus,
  without logind running, or where this process isn't a logind-managed
  session at all - none of which are errors.
- `SessionStore` now also remembers the workspace each monitor (by
  XRandr output name) was actually showing as of the last clean
  shutdown, independently of any window's own saved state. On restart,
  `MonitorManager::Detect()` consults this - via a new
  `SetSessionWorkspaceLookup()` callback, wired up in
  `WindowManager::Initialize()` - as a fallback for a monitor's
  starting workspace: below an explicit `monitor=` rule (which is
  still a deliberate pin and always wins), but above "first workspace
  nothing else is showing". Previously an unpinned monitor reset to
  whatever workspace happened to be free on every single restart, even
  if the user had been using it on a completely different one for
  weeks; adaptive placement's per-window and per-app-class learning
  already survived restarts (`PlacementHabitStore`), but this
  per-monitor piece of "don't make the user teach Kohiko twice" did
  not. The on-disk session file format gains a trailing `MONITORS
  <count>` section for this (still `KOHIKO_SESSION_V2` - purely
  additive, so an older file with no such section still loads its
  window records exactly as before). New `test_sessionstore`
  regression suite (`make test` / `ctest`) covers the parsing directly,
  including that backward-compatibility case.
- Automatic config migration: on every normal startup, `Application::Run()`
  now calls the new `ConfigMigration::MigrateIfNeeded()` before loading
  `kohiko.conf`, which appends `key=default` (from `ConfigSchema`,
  already Kohiko Settings' own source of truth for every setting) for
  any schema key genuinely missing from the file - never a key that's
  already there, active or (deliberately) commented-out, and never a
  key the user set to an explicit empty value on purpose (several
  schema defaults, e.g. `lockscreen.background_image`, are themselves
  `""` - `ConfigWriter` gained a proper `Contains()` to tell "never
  set" apart from "set to empty on purpose", since `GetScalar().empty()`
  alone can't). Reuses `ConfigWriter` - the same line-preserving engine
  Kohiko Settings' own Save() already relies on - rather than a second
  way of editing `kohiko.conf`; `ConfigWriter.cpp` moved out of the
  Makefile/CMakeLists' GUI-only source list accordingly, since it's now
  linked into the main `kohiko` binary too, not just `kohiko-settings`.
  A config that's already fully up to date is left with its mtime
  completely untouched. New `test_configmigration` regression suite.
- Recovery mode: a new `RecoveryMode` class detects a Kohiko that
  crashed before finishing startup last time (a single small marker
  file, set at the very top of `Application::Run()` and cleared right
  after `Logger::Info("ready")` - see `RecoveryMode.h` for the full
  mechanism) and, on the next launch, skips loading/migrating the
  user's config entirely in favor of built-in defaults, after backing
  up the suspect file to `kohiko.conf.bak` (the same backup
  `ConfigMigration` itself writes before altering anything, via the
  now-shared `ConfigMigration::BackupConfig()`) and logging a clear,
  actionable `Logger::Warning`. `kohikoctl` gained a `restore-config
  [path]` subcommand that copies that backup back over `kohiko.conf` -
  deliberately a plain filesystem operation rather than going through
  `IpcServer` like every other `kohikoctl` command, since it has to
  work precisely when Kohiko isn't running at all. New
  `test_recoverymode` regression suite. A bad configuration can no
  longer make Kohiko unusable.
- Launcher auto-refresh: the application list now watches every
  directory it scans (`Xdg::ApplicationDirs()` -
  `/usr/share/applications`, `~/.local/share/applications`, and
  anywhere else `$XDG_DATA_DIRS` points) via Linux `inotify(7)`, and
  automatically re-scans - the exact same path `kohikoctl
  reloadlauncher` already used - the moment a `.desktop` file is
  installed, edited, or removed. New `AppDirWatcher` class feeds its
  fd into `EventLoop`'s existing `select()` multiplexing (identical
  treatment to `ScreenSaverInhibitor`'s D-Bus fd) - no polling timer,
  no extra thread. Gracefully unavailable (falls back to exactly
  today's manual-refresh-only behavior) if `inotify_init1()` itself
  ever fails, which is not expected on Linux but is never treated as
  fatal. New `test_appdirwatcher` regression suite exercises this
  against real inotify with throwaway temp directories - no X server
  needed.

### Fixed
- Several new files (`SessionLockBridge.cpp`, `AppDirWatcher.cpp`,
  `WallpaperManager.cpp`, `RecoveryMode.cpp`) used `std::uint32_t`/
  `std::error_code` without including `<cstdint>`/`<system_error>`
  directly, relying on another header happening to provide them
  transitively - which held in the sandbox this phase was developed in,
  but not on every real toolchain (reported as a build failure in
  `SessionLockBridge.cpp` specifically: `'uint32_t' is not a member of
  'std'`). Fixed by including what each file actually uses directly,
  rather than relying on transitive availability - also applied
  defensively to `TrayIconClient.cpp` (missing `<algorithm>` for
  `std::min`/`std::max`, same risk, not yet reported broken) and
  `UiWindow.h` (a pre-existing `std::uint32_t` usage that turned out to
  already be covered transitively via `Types.h`, so not a live bug,
  but now stated explicitly rather than left implicit).
- `TrayIconClient::Run()` (shared by `kohiko-audio-tray`/
  `kohiko-network-tray`/`kohiko-bluetooth-tray`) and `UiWindow::Run()`
  (shared by `kohiko-settings`/`kohiko-audio`/`kohiko-network`/
  `kohiko-bluetooth`'s own windows) each had a hardcoded 250-500ms
  `poll()` timeout floor that fired unconditionally forever, even
  fully idle with no timer registered at all, waking every one of
  these seven processes several times a second for no reason. Neither
  needed it: redraws are already driven directly by the fd/click/
  scroll callbacks that set the dirty flag (checked at the very next
  loop iteration regardless of what woke it), and the only genuine
  periodic need in either loop - the dock-retry attempt in
  `TrayIconClient` and each window's own registered timers - was
  already being computed correctly and just getting clamped down to
  that floor. Both now compute the actual next deadline and pass it
  straight to `poll()`, blocking indefinitely (`-1`) when nothing is
  pending. Verified with isolated unit tests of the exact
  timeout-computation logic (covering idle/dock-retry-due/timer-due/
  overdue-clamps-to-zero/soonest-of-two-competing-deadlines), since
  neither file builds without Xft/libpipewire/libdbus.
- `Bar::Redraw()` drew straight onto the live bar window - a full
  `XClearWindow` immediately followed by several `XftDrawString`
  calls repainting it - on every relevant event *and* once a second
  for the clock, which is a classic X11 flicker source: the window
  briefly shows blank/background-colored before the following draw
  calls paint it back in, with no guarantee the X server coalesces
  that into one visible frame. Now draws into an off-screen backing
  `Pixmap` (created/resized alongside the window - width follows
  monitor geometry and can change on a hotplug/resolution change,
  height never does) and composites the finished frame onto the real
  window with a single `XCopyArea` at the end - the exact same
  backing-pixmap pattern `UiWindow.cpp` already used, just not
  something `Bar` itself had. The window is now touched exactly once
  per `Redraw()`, so there's no intermediate state left for the X
  server to ever actually display. Verified by isolating the exact
  `XCreatePixmap`/`XFillRectangle`/`XCopyArea` call shapes into a
  standalone compile-only check against the real `<X11/Xlib.h>`
  prototypes, since `Bar.cpp` itself needs Xft to build.
- Investigated the "hover title" behavior described as needing
  removal in favor of the border highlight alone indicating focus -
  traced every `Bar::SetTitle()` call site and found the bar's title
  is already driven purely by `WindowManager`'s own focus state
  (`focusedWindow->Title()`), not mouse hover; there is no separate
  hover-driven title path anywhere in the codebase to remove. No code
  change made here - existing behavior already matches the goal.

### Changed
- Rebuilt `kohiko-audio`/`kohiko-network`/`kohiko-bluetooth`'s main
  pages to match their design mockups: flat divided-row lists inside
  a single bordered card (replacing the previous grid-of-separate-
  cards layout) for device/network/Bluetooth lists, a violet accent
  in place of the previous blue, and a live-filtering search field in
  `kohiko-network`. `kohiko-network` and `kohiko-bluetooth` gained a
  details panel for whichever list row is selected, sitting beside
  the list above ~720px content width and stacked below it otherwise.
  See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the full
  per-app breakdown.
- Moved features not present in the new mockups down to a new
  "Advanced Settings" sub-page in each app, rather than dropping them:
  level meters and the default-device-change notification toggle
  (`kohiko-audio`); Ethernet device management and VPN profile
  activation (`kohiko-network`); per-device Bluetooth trust
  (`kohiko-bluetooth`, previously exposed inline on each paired
  device's card).
- Every page's responsive floor dropped to a genuinely usable ~420px
  content width (narrow single-column layouts, two-line device rows
  in `kohiko-audio`, a wrapping toolbar in `kohiko-network`/
  `kohiko-bluetooth`), and content width is now capped and centered
  past ~900-960px so a fullscreen/ultra-wide window gains margin
  instead of stretching every row into one long line.

### Added
- Shared toolkit: `Card` (the bordered-box container the above lists
  and details panels sit inside), `TextField` (a real single-line
  text input with keyboard focus - see `UiWindow::SetFocus()`/
  `ClearFocus()`/`WantsFocus()`/`OnKeyInput()`), `IconButton`, and a
  `Button::Tone` (Accent/Danger outline styles, for e.g. Connect vs.
  Disconnect). `ListRow` gained a `flat` display mode (a thin divider
  and a left accent bar when selected, instead of its own rounded
  card) for the "one bordered card, many divided rows" list shape the
  new mockups use throughout.

### Fixed
- `ScrollView::SetContent()` never actually positioned its content -
  it pinned the content widget's own top-left to the ScrollView's
  position but never translated any of its children, so scrolled
  content rendered at the window's absolute top-left instead of
  inside the ScrollView. This had been latent since 0.19.1's
  `SetResizeHandler()`-driven reflow work; nothing exercised it
  visibly enough to notice until this session's heavier use of
  `ScrollView` surfaced it.
- `ListRow`/`Sidebar` cached icon/text layout as absolute rects
  computed once, which went stale relative to a widget's later-
  translated `bounds` (see above) - now stored as offsets from
  `bounds`, recomputed every `Draw()`/hit-test.
- A widget whose own `onClick`/`onChange` synchronously triggers a
  page rebuild (row selection, tab switches, navigation links - all
  common in the new pages) could destroy itself mid-callback -
  `ScrollView::SetContent()` and `UiWindow::SetRoot()` now retire the
  outgoing widget tree for one extra generation instead of destroying
  it immediately (see the new `Widget::ReleaseChild()`).
- `Makefile` never tracked header dependencies (no `-MMD`/`-MP`), so
  an incremental build after editing a shared header could link stale
  object code against fresh code with no warning - intermittent,
  hard-to-reproduce crashes with no code-level cause. Fixed by adding
  `-MMD -MP` and including the generated `build/*.d` files.
- `TrayIconClient::Run()` (shared by `kohiko-audio-tray`/
  `kohiko-network-tray`/`kohiko-bluetooth-tray`) had a hardcoded
  250ms/500ms `poll()` timeout floor that fired unconditionally
  forever, even fully idle and already docked, waking each of the
  three tray-widget processes 2-4 times a second for no reason - none
  of the events it existed to catch actually needed that granularity:
  redraws are already driven directly by the fd/click/scroll callbacks
  that set the dirty flag (checked at the very next loop iteration
  regardless of what woke it), and the only genuine periodic need -
  the dock-retry attempt while not yet docked, plus each widget's own
  registered timers - was already being computed correctly and just
  getting clamped down to that floor. Now computes the actual next
  deadline (the sooner of the dock retry and every registered timer)
  and passes it straight to `poll()`, blocking indefinitely (`-1`) if
  there's genuinely nothing to wait for. Verified with an isolated
  unit test of the exact timeout-computation logic (five edge cases -
  fully idle, dock-retry due, a timer due, an already-overdue timer
  clamping to 0 rather than going negative, and picking the sooner of
  two competing deadlines), since `TrayIconClient.cpp` itself needs
  Xft/libpipewire/libdbus to build.
- `UiWindow::Run()` - the shared event loop `kohiko-settings`,
  `kohiko-audio`, `kohiko-network`, and `kohiko-bluetooth` are all
  actually built on - had the exact same unconditional 250ms `poll()`
  floor as `TrayIconClient::Run()` above, and for the same reason
  wasn't needed: most windows built on `UiWindow` never call
  `SetInterval()` at all, so they were waking up 4 times a second with
  nothing whatsoever to check. Same fix: block indefinitely when no
  timer is registered, otherwise wake exactly when the soonest one is
  actually due - `kohiko-audio`'s 66ms level-meter animation and
  `kohiko-network`/`kohiko-bluetooth`'s 300ms live-refresh timers are
  completely unaffected either way. Also isolated-unit-tested for the
  same reason as the entry above.

## Version 0.19.1

Release date: 2026-08-03

### Changed
- Redesigned `kohiko-audio`/`kohiko-network`/`kohiko-bluetooth`'s
  content layout from a single narrow column of stacked rows into a
  desktop-first, card-based layout that actually uses a wide window's
  width: responsive device/tile grids (1-3 columns depending on
  available width and item count), full-width page headers
  (title/subtitle/primary control), and - for Ethernet - a labeled
  Address/Gateway/DNS/MAC info grid that grows in from a single
  summary line as width allows, instead of a cramped one-line
  subtitle regardless of window size.
- Windows now genuinely reflow on resize: `UiWindow` gained a
  `SetResizeHandler()` hook that fires on real size changes, which
  every one of the three apps uses to recompute its whole layout
  (column counts, card widths, how much inline detail to show) from
  scratch - previously only the backing pixmap resized, so a tiled
  half-screen or maximized window kept whatever layout it opened
  with. The minimum window size dropped from "locked to the initial
  size" to a real usable floor (420x360), now that resizing to it
  actually looks intentional rather than just clipping.
- New shared toolkit widgets backing the above: `Badge` (a small
  rounded status pill - "Connected", "Default Device", "Good
  signal"), `IconView` (deduplicated from two apps' own copies), and
  a `MakePageHeader()` composer for the title/subtitle/trailing-
  control header every page now opens with.
- Hardened `UiWindow`'s drawing primitives (`FillRect`,
  `FillRoundedRect`, `DrawBorder`, `SetClip`, `DrawIcon`) against
  non-positive rectangle dimensions, reachable now that windows can
  be resized much narrower than before.

## Version 0.19.0

Release date: 2026-08-02

### Added
- **`kohiko-audio`**: a native audio control center backed by PipeWire/
  WirePlumber - output/input device lists, per-device volume and mute,
  default-device switching, and live output/microphone level meters.
  Future-ready page architecture (a `Sidebar` of pages built from a
  single `PipeWireClient::Nodes()` snapshot) so per-app volume,
  equalizer, and similar pages can be added later without reshaping the
  window itself.
- **`kohiko-network`**: Wi-Fi (scan, connect to open/secured networks,
  saved-network reuse, signal strength), Ethernet (connect/disconnect,
  IPv4/IPv6/DNS/gateway/MAC), VPN (activate/deactivate existing
  profiles), and an airplane-mode toggle (NetworkManager's
  `WirelessEnabled`/`WwanEnabled` together) - all backed by
  NetworkManager over D-Bus via a new `NetworkManagerClient`.
- **`kohiko-bluetooth`**: adapter power/discoverable, scanning, pairing,
  connecting/disconnecting, trusting, removing, and (where available)
  battery level - backed by BlueZ over D-Bus via a new `BluezClient`.
- Three matching tray widgets - `kohiko-audio-tray`,
  `kohiko-network-tray`, `kohiko-bluetooth-tray` - docking into the
  existing System Tray Protocol implementation (`SystemTray.cpp`) via a
  new `TrayIconClient`, autostarted by default
  (`desktop/kohiko-*-tray.desktop`, installed to `/etc/xdg/autostart`).
  The audio tray widget's scroll wheel adjusts the default output
  volume directly.
- New shared infrastructure backing all six binaries above: a
  D-Bus marshalling/connection layer (`DBusValue`/`DBusClient`), a
  small UI toolkit (`UiWindow`/`UiWidget`/`UiListRow`/`UiScrollView`/
  `UiSidebar`/`UiPopupMenu`/`UiIconCache`) distinct from
  `kohiko-settings`'s own existing widget code, a single-instance/
  raise-existing-window mechanism (`AppInstanceLock`), a desktop
  notification helper (`NotificationClient`), and a small per-app
  settings store (`AppConfigStore`).
- New build dependency: `libpipewire-0.3-dev`, required together with
  `libdbus-1-dev` to build the six binaries above - both build systems
  skip just those six targets (with a warning), rather than failing the
  whole build, if either is missing; `kohiko`/`kohikoctl`/
  `kohiko-settings` are entirely unaffected either way.
- New `DBusValue` unit test suite (`tests/test_dbusvalue.cpp`, added to
  both `make test` and `ctest`).

## Version 0.18.0

Release date: 2026-07-31

### Added
- Session Restore now remembers a tiled window's actual position in its
  workspace's BSP tree relative to its neighbours, not just which
  workspace/monitor/floating-geometry/fullscreen state it had: two new
  `BSPTree` methods, `CollectPlacementRules()` (derives a replayable
  "place window X next to window Y, split direction D" rule list from
  any tree shape) and `InsertNextTo()` (replays one such rule), plus a
  session-file format bump (`KOHIKO_SESSION_V2`) to persist it. A tiled
  window whose recorded neighbour hasn't reappeared yet this session is
  placed the ordinary way instead - this is inherently best-effort, not
  a guarantee, since windows can map in in an unpredictable order.
- **Adaptive placement**: a new `PlacementHabitStore` learns, per
  application class, which workspace and which side of the tiling
  layout you repeatedly move its windows to by hand (`Super+Shift+<N>`,
  a `Super+LMB` drag, or `Super+Shift+h/j/k/l`), and starts placing new
  windows of that application accordingly once the pattern is clearly
  consistent (not from a single observation) - during an ordinary
  session, not only after a restart. New `general.adaptive_placement`
  config key (default `true`); only ever fills in when neither an
  explicit `windowrule=` nor a precise Session Restore match already
  has an opinion.
- Kohiko Settings: click-to-position text caret in every text field
  (`SettingsWindow::CaretIndexForClick()`, mapping a click's X
  coordinate to the nearest UTF-8 character boundary via the same font
  metrics already used to draw the caret) - clicking anywhere in a
  field now places the caret exactly there instead of always jumping to
  one end.
- Kohiko Settings: structured, row-based editors for `windowrule=` and
  `monitor=`, replacing their previous raw one-line-per-rule text
  block - a click-to-cycle action button
  (float/tile/fullscreen/nofullscreen/workspace) plus `class:`/
  `instance:`/`title:` text fields per window rule, or an output-name
  field and a workspace-number field per monitor rule, each row with
  its own remove button and a shared "+ Add rule" button below the
  last one. `bind=`/`exec.<name>=` are unchanged (still the raw
  text-block editor) - a keybinding or named command doesn't decompose
  into independent selector fields the way a window/monitor rule does.
  The generated `kohiko.conf` syntax is unchanged either way.
- `lockscreen.idle_timeout_minutes` config key (default `0`, disabled):
  locks the screen automatically after that many minutes with no
  keyboard/mouse input anywhere on the display, independent of
  `lockscreen.after`'s own Suspend/startup triggers. New `IdleWatcher`
  class wraps the X11 XScreenSaver extension (`XScreenSaverQueryInfo`)
  to measure idle time server-wide, not just input directed at one of
  Kohiko's own windows; a no-op wherever the extension isn't available.
- Display-sleep inhibition: new `ScreenSaverInhibitor` class provides
  the standard `org.freedesktop.ScreenSaver` and `org.freedesktop.
  PowerManagement` D-Bus `Inhibit(application_name, reason) -> cookie`/
  `UnInhibit(cookie)` interfaces on the session bus - the primary
  mechanism, letting any D-Bus-aware browser (a YouTube tab in Firefox
  or Chromium), video player (VLC, mpv), or presentation tool keep the
  display awake whether or not its window is fullscreen, exactly as it
  already does under a full desktop environment. Backs off entirely if
  either bus name is already owned (e.g. running inside GNOME/KDE's own
  session) rather than fighting over it; automatically releases a
  cookie if the holding application disconnects from the bus without
  calling `UnInhibit` (a crash can never wedge the display awake
  indefinitely). A plain X11 "is a visible window fullscreen" check
  (`WindowManager::IsAnyVisibleWindowFullscreen()`) is the fallback for
  content that isn't D-Bus-aware. New `general.
  inhibit_sleep_during_playback` config key (default `true`). Neither
  mechanism ever touches DPMS's own configuration directly - both work
  by periodically resetting the same server-side idle counter DPMS's
  power-down timers already read (`XResetScreenSaver`), so the display
  still sleeps exactly on schedule once genuinely idle.
- Two new optional, gracefully-degrading build dependencies, detected
  and compiled in independently of each other and of the existing
  XRandr detection: `libxss-dev` (`KOHIKO_HAVE_XSS` - idle-timeout
  locking and the fullscreen-fallback half of sleep inhibition) and
  `libdbus-1-dev` (`KOHIKO_HAVE_DBUS` - the primary half of sleep
  inhibition). Kohiko still builds and runs normally without either,
  just without the one feature each backs.
- `test_placementhabits`: a new standalone unit test suite for
  `PlacementHabitStore`'s voting/confidence-threshold logic, run as
  part of `make test`/`ctest` alongside the existing BSP tree and
  launcher-scoring suites - redirects `XDG_DATA_HOME` to a throwaway
  temp directory so it never reads or overwrites a real user's actual
  learned habits.
- `tests/test_bsptree.cpp`: new regression coverage explicitly locking
  in that closing a tiled window always expands only its immediate
  spatial sibling into the freed slot (e.g. `A | B/C` closing `B`
  becomes `A | C`, never a full re-stack of `A` over `C`), and that
  `CollectPlacementRules()`/`InsertNextTo()` can always successfully
  reconstruct a tree's exact neighbour relationships from scratch.

### Changed
- Kohiko Settings: Apply/Save/Reset collapsed to Save/Reset. Save now
  does everything Apply previously did (validate, write, tell a running
  Kohiko to reload) *and* keeps the window open, exactly like Apply
  always did - there is no longer a separate "Save and close" action,
  since there was never a good reason to leave Settings just to confirm
  a change actually took effect.
- `SessionStore::Save()` now takes a `WorkspaceManager` reference (to
  read each workspace's BSP tree for `CollectPlacementRules()`) in
  addition to its previous window-list/monitor-manager parameters.

### Fixed
- Kohiko Settings' top-level `Tab` key handler didn't know about the
  new structured `windowrule=`/`monitor=` rows and was clearing focus
  entirely instead of moving to the next cell within a row - found and
  fixed during this release's own testing of the structured editor
  added above, before it ever shipped.
- `BSPTree::CollectPlacementRules()`'s first implementation emitted a
  deeply-nested split's own connecting rule *before* the outer rule
  that actually places its neighbour in the tree, which
  `InsertNextTo()` couldn't replay (the referenced neighbour wasn't
  placed yet); switched to pre-order emission (parent rules before the
  splits nested inside either of their own two sides) - caught by this
  release's own 5,000-trial round-trip test before shipping, now
  permanently covered by a regression test (see Added above).

### Notes
- The BSP collapse behaviour (what happens when a tiled window is
  removed) was reviewed in depth against a specific "should merge
  sideways, not re-stack" example, plus a 20,000-trial randomized fuzz
  test checking for overlap/count invariants - both confirmed the
  existing implementation already collapses correctly; no change was
  needed there beyond the new regression tests that now lock the
  existing, correct behaviour in. The window insertion algorithm
  itself was not touched at all this release.
- Session Restore's BSP-position tracking and adaptive placement are
  deliberately independent, best-effort systems layered on top of the
  ordinary placement rules (`windowrule=` > a precise session match >
  autostart workspace > parent-window attachment > a learned adaptive
  habit, in that priority order) - neither can ever override an
  explicit rule, and both degrade gracefully (falling straight back to
  ordinary placement) whenever their own data doesn't apply.

## Version 0.17.0

Release date: 2026-07-26

### Added
- Kohiko Settings (`kohiko-settings`): a native configuration GUI, built as its own standalone application (not part of the `kohiko` process) and installed automatically alongside `kohiko`/`kohikoctl`, with its own `.desktop` entry (`desktop/kohiko-settings.desktop`) and icon (`assets/icons/kohiko-settings.svg`) so it's discoverable through the launcher or any standards-compliant menu. It renders every setting described by `ConfigSchema` (previously dormant scaffolding, now actually used) grouped into a category sidebar with sub-headings, offers a search box filtering by key/label/description/group, an (i) info icon per setting showing its description/default/allowed values, inline validation of typed values (numbers, colors, percentages, and rule/keybinding syntax), and Apply/Save/Reset to Default actions.
- `ConfigWriter` (`include/ConfigWriter.h`/`.cpp`): the write path Kohiko Settings uses to save changes back into `kohiko.conf`, editing existing lines, comments, and ordering in place rather than regenerating the file, so hand-editing the config remains fully supported alongside the GUI. A new key with no existing line is appended under a `# --- Added by Kohiko Settings ---` marker instead of being inserted elsewhere in the file.
- `lockscreen.after` config key (`never`/`manual`/`suspend`/`always`), replacing the previous plain on/off `lockscreen.lock_on_suspend` toggle: `never` disables locking entirely, including the manual lock command; `manual` allows locking on demand only; `suspend` (the default) also locks automatically before Suspend; `always` additionally locks once at Kohiko startup.
- Lock screen clock and date display (`lockscreen.show_clock`, `show_date`, `clock_format`, `date_format`), and optional hostname/username display above the password field (`lockscreen.show_hostname`, `show_username`).
- `Utils::SecureErase()`: overwrites a string's buffer with zeros before clearing it; used by the lock screen to wipe the typed password from memory immediately after every authentication attempt (successful, failed, or cancelled via `Escape`), as a best-effort mitigation beyond what a plain `clear()` provides.

### Changed
- `ConfigSchema::ValueType::Bool` renamed to `Boolean`.
- Default config: `session.restore_priority` default changed from `session` back to `config`; `workspace1=`/`workspace2=`/`workspace3=` example autostart lines commented out again; `auto_start_programs` default restored to `Telegram discord zen-browser flameshot`.
- `scripts/install-arch.sh` updated to note that `kohiko-settings` is installed automatically alongside `kohiko`, with no additional dependency.

### Removed
- `lockscreen.lock_on_suspend` config key, replaced by `lockscreen.after` with no automatic migration; a config file still setting `lockscreen.lock_on_suspend` has no effect under this release.

### Notes
- `kohiko-settings` is built from a deliberately small, shared subset of the project's own source files (`Config`, `ConfigSchema`, `Utils`, `Font`, plus its own `SettingsWindow`/`ConfigWriter`) rather than linking against the full `kohiko` binary, so it carries none of the window-manager-only code (BSP layout, EWMH handling, XRandr monitor detection, and so on) and needs nothing beyond the X11/Xft dependencies `kohiko` itself already requires.
- The four repeatable config directives (`bind=`, `exec.<name>=`, `windowrule=`, `monitor=`) are edited in Kohiko Settings as raw, one-line-per-entry text blocks rather than individually-typed fields; `workspace<N>=` autostart is the exception, shown as one plain text field per workspace since each is a distinct key.
