# KohikoDE Unified

**Current version: 1.1.0** · [Official Website & Live Demo](https://loji8mode.github.io/kohikode-website/) · [Latest Release (`v1.0.0`)](https://github.com/loji8mode/KohikoDE/releases/tag/v1.0.0) · [Documentation](https://loji8mode.github.io/kohikode-website/#/docs)

KohikoDE is a lightweight X11 desktop environment for Arch Linux built around a single C++20 BSP window manager with two placement modes (**Rules** and **Adaptive**). It includes a panel, XEmbed system tray, application launcher, file search, native Emoji Picker, persistent notepad, secure lock screen (no premature desktop exposure on locked startup), branded Plymouth boot splash with declarative custom themes, clipboard keeper, compact desktop notifications, and native Settings, Audio, Network and Bluetooth applications.

See [docs/BOOT_SPLASH.md](docs/BOOT_SPLASH.md) for boot splash setup (Arch installs include `plymouth`, `polkit`, and `polkit-gnome`; core `kohiko` stays Plymouth-free at runtime), custom theme format, security limits, and recovery procedures. See [docs/ICON_ARCHITECTURE.md](docs/ICON_ARCHITECTURE.md) for the shared `AppIdentity` and `IconSurfaceCache` infrastructure.

## Choose a mode

Open **Kohiko Settings → General → Window management mode**, select **Rules** or **Adaptive**, then click **Save**. Run `kohikoctl mode` to read the active mode. A mode change takes effect on the running WM. Open windows stay where they are.

| Mode | What happens when a window opens |
| --- | --- |
| Rules | Applies explicit window rules, startup destinations, session and parent information. Otherwise uses the current workspace and normal layout. Manual moves never train the model. |
| Adaptive | Uses the same decisions first. Learns workspace, monitor, floating or tiled mode, floating alignment, dimensions and relative tile placement from deliberate changes. Manual moves never edit explicit rules. |

For example, save these lines in `~/.config/kohiko/kohiko.conf` and run `kohikoctl reload` to enable Adaptive while pinning a particular type of window.

```ini
general.window_management_mode=Adaptive
windowrule=app:zen role:PictureInPicture mode:floating horizontal:right vertical:bottom
```

The shipped bindings include Super+D for the launcher, Super+H for the native Emoji Picker, Super+N for the notepad, Super+Arrow keys for directional window focus, Super+Space to float or tile, Super+F for fullscreen, Super+Shift+W for the rule chooser and Super+Shift+C for reload. Older profiles keep their own bindings. Use `kohikoctl dispatch choose_window` if the chooser has no shortcut.

## Window stacking and maximization

Ordinary overlapping floats keep smaller windows accessible above larger ones. Clicking the exposed part of a larger window gives it keyboard focus. Equal areas follow activation history. Geometry changes update the order. Dialogs follow their parent in the stack. The bar remains available during maximization. Fullscreen covers the monitor, including the bar.

Use an application's maximize control or `kohikoctl dispatch maximize`. To assign a shortcut, add `bind=SUPER+M maximize` to your profile after checking for conflicts, then run `kohikoctl reload`. No new binding is forced. Maximizing preserves the BSP slot or previous floating rectangle. Super+drag restores the selected client before moving or resizing it. Inspect `kohikoctl clients` for focused, maximized, per-axis, fullscreen and minimized state.

## Remembered sizes and placement

Finish a **Super+right-button resize** to remember the floating dimensions. This works in both modes. Application resize requests, temporary layout changes and maximization leave the saved dimensions alone. Only the size is remembered directly. In Adaptive, a completed Super+left-button move can also teach horizontal and vertical alignment.

The private file `window_preferences` is stored beside `placement_habits` under the state directory described below. Each `preferenceKey` in `kohikoctl clients` identifies an application, instance, role and window type. Use the exact encoded key when editing. For example, if a client reports `Example/main/editor/normal`, these commands operate on that identity.

```sh
kohikoctl preferences list
key='Example/main/editor/normal'
kohikoctl preferences list "$key"
kohikoctl preferences set "$key" workspace 4
kohikoctl preferences set "$key" size 960x640
kohikoctl preferences delete "$key" workspace
kohikoctl preferences reset "$key"
kohikoctl preferences reset-size Example
```

Each list row gives the key, field, effective choice, confidence and sample count. A dash means no current prediction. `reset-size` accepts the first encoded key component to remove manual and learned sizes for all roles of an app, or a full key for one identity. `reset` clears the scoped record and masks older class-wide workspace and tile predictions for that key. The compatibility file remains available. These edits apply to future placements and leave open clients and manual rules alone.

| Field | Values |
| --- | --- |
| `size` | Last manual width and height as `960x640`. Takes priority over learned dimensions. |
| `dimensions` | Adaptive size preference using the same syntax |
| `workspace`, `monitor` | Positive workspace number or connected output name, respectively |
| `mode` | `floating` or `tiled` |
| `x`, `tile-x` | `left`, `center` or `right` |
| `y`, `tile-y` | `top`, `center` or `bottom` |

The recent model counts the last choice per live window per field. Predictions need at least three agreeing observations and 70% of the recency-weighted evidence. A manual `set` explicitly establishes a preference that can change with subsequent observations. Explicit rules and session placement retain their priority over predictions. See [architecture](ARCHITECTURE.md) for context and limits.

## Launcher

Press **Super+D** and type a name, translated name, keyword, generic name, desktop ID or executable. An exact name outranks a prefix even for a frequently launched alternative. Up and Down select a row. Page Up and Page Down move by the number of visible rows. The mouse wheel scrolls and a click selects. Enter accepts the visible selection. Escape closes the launcher. Ctrl+U clears the query. The full search mode also offers web prefixes, command fallback and containing-folder shortcuts.

Application changes update the open view. Use **Super+Shift+D** or `kohikoctl reloadlauncher` to request a rebuild of the local filename index and reset launcher icon caches. The launcher uses the native interface font for row and icon sizing and reads the GTK 3 icon theme from the XDG configuration directory. Built-in application, file and folder symbols cover missing imagery. See the [Stage 4 report](docs/STAGE-4.md) for measurements and the physical checklist.

### Search files and folders

Open **Kohiko Settings → Launcher & Search**. **Search files and folders** is on by default. Switching it off immediately saves just that preference, changes the prompt to **Search apps**, removes other results and pauses indexing. Installed apps and live desktop-entry updates keep working. Switching it back on restores **Search apps, files and folders** and reconciles changes against the saved index. If you edit `launcher.file_search` by hand, run `kohikoctl reloadsearch`.

Select local volumes or edit the semicolon-separated absolute paths under **Search directories**, **Excluded directories** and **Disabled volumes**, then **Save**. **Reset** followed by **Save** restores defaults on this page, including dimensions and web preferences. Home and eligible local storage under `/mnt`, `/media` and `/run/media` are discovered automatically. Set `launcher.file_search=false` in the profile before first launch for application-only search from startup.

The private filename cache lives under `$XDG_CACHE_HOME/kohiko/files-v1` (normally `~/.cache/kohiko/files-v1`). It includes paths and no document contents. Use **Rebuild** when enabled to recreate the entries for saved locations. Keep this directory out of shared backups. Zero width and height select compact automatic dimensions. See the [Stage 5 report](docs/STAGE-5.md) for limits, exclusions, screenshots, performance and verification.

## Default Applications and Open With

Open **Kohiko Settings → Default Applications**. Expand a row to see compatible applications and their desktop IDs. Choose one and click **Save** on this page. **Reload** discards pending handler choices and reads the current associations. A missing handler leaves the row unavailable. Browser schemes, HTML documents and individual media formats are independent. For Zen Browser choose its installed entry for both web schemes. The installer makes no browser selection.

`kohiko-open` accepts files, directories and URIs. Use `kohiko-open --ask -- "./Annual report.pdf"` to choose a compatible app. **Just Once** opens the target with the selected app. **Always** also remembers the choice for that MIME type. **Escape** cancels. External portal choosers remain under their provider’s control. Command-line list results are tab-separated desktop ID, localized name and resolved icon path. Use the desktop ID exactly as listed, including `.desktop`. These examples use a placeholder ID.

```sh
kohiko-open --default x-scheme-handler/https
kohiko-open --list-type x-scheme-handler/http
kohiko-open --list "./Annual report.pdf"
kohiko-open -- "./Annual report.pdf" "./Budget.xlsx"
kohiko-open 'https://example.org/a path?q=one&lang=uk'
kohiko-open --with org.example.Reader.desktop -- "./Annual report.pdf"
```

The following commands deliberately change user preferences. `--remember` applies to the types of the opened files. `--set` can change several compatible types together. `--launch ID` starts a registered application and `--action ID ACTION` requests a named desktop action.

```sh
kohiko-open --with org.example.Reader.desktop --remember -- example.pdf
kohiko-open --set org.example.Browser.desktop x-scheme-handler/http x-scheme-handler/https
```

Use `--` before leading dashes and `./` before a local name resembling a URI. Quote shell arguments as usual. A rejected request reports a reason on stderr. Use `xdg-mime query default x-scheme-handler/https` to compare your XDG preference with the effective handler. Generic xdg-utils and GIO can disagree about implicit defaults.

The installed `kohiko-session` wrapper publishes the X11 environment, includes Flatpak exports and adds a private `xdg-open` bridge to the session PATH when the normal opener is the system utility or missing. Custom PATH openers take precedence. There is no replacement in `/usr/bin`. Applications using an absolute executable path or their own portal bypass this bridge. Start through the wrapper to get the complete environment. The [Stage 3 report](docs/STAGE-3.md) describes the scope, checks, limitations and rollback.

New profiles use `launcher.file_manager=default` for the containing folder of a launcher file result. Existing commands are preserved. To follow the directory handler in an older profile, change that field to `default` and reload. The external GTK portal's **Open With** window has Cancel and Open. To choose a persistent default use **Default Applications** or the explicit `--remember` command above. An application can still request a chooser through the portal.

## Native appearance

The **Appearance** page keeps the existing palette and adds **Interface font**. Auto uses the installed system sans-serif when the profile has the stock desktop font. Custom desktop patterns continue to carry over unless you set an explicit interface font. `ui.font=monospace:pixelsize=14` restores the previous native font. Fontconfig supplies fallback glyphs, with no font package installed by Kohiko.

Right-click the Audio, Bluetooth or Network tray icon to open its compact panel. Left-click opens or raises the full application. Keyboard arrows move between popup actions, Enter activates and Escape closes the panel. Audio exposes output, mute and a volume slider. Bluetooth exposes power, connections and reported batteries. Network exposes Wi-Fi, Ethernet and VPN status and access to secured networks through the full app.

Use **Add folder** or **Add exclusion** under **Launcher & Search** to browse local storage. The folder and exclusion lists are staged until **Save**, with manual paths and the other existing controls under **Advanced search settings**. The search switch still applies immediately.

See the [Stage 5.1 report](docs/STAGE-5.1.md) for comparisons, benchmark results and physical checks.

## Panel and system controls

The clock sits at each output's horizontal center. **Kohiko Settings → Bar** has independent controls for CPU utilization, CPU temperature and the active keyboard layout. Hover over the clock to open the compact date popup. A dash means a reading is unavailable. Click the keyboard label to cycle through the groups already configured on the X server.

Right-click the Audio tray icon for the default output's volume and mute controls. Open Sound Settings for output and input selection and independent application playback controls. Audio, Bluetooth, and Network panels follow state changes while open. The lock screen centers its bold clock, date and password field as one group and chooses black or white text from the wallpaper behind each line. See the [Stage 6 report](docs/STAGE-6.md).

## Emoji Picker and Notepad

Press **Super+H** (configurable in **Kohiko Settings → Input**) to open the compact native Emoji Picker in the top-right corner of the active monitor's work area (or at your last dragged position, saved in `emoji_geometry`). It renders through an off-screen double buffer for flicker-free interaction and ships an offline Unicode 16.0 + CLDR dataset (`share/kohiko/emoji.tsv`, 2,293 unique default unmodified entries with no skin-tone modifiers, preserving 248 ZWJ sequences) with English and Ukrainian search metadata behind one icon-based category row: Recently used, Smileys & people, Animals & nature, Food & drink, Activities, Travel & places, Objects, Hearts & emoji symbols, Flags, Kaomoji & emoticons (multi-column layout), and Unicode symbols (11 columns). When **Recently used** has at least 5 unique valid entries, the picker opens there automatically; otherwise it opens on **Smileys & people**. Legacy skin-tone entries in `emoji_recent` are migrated to their unmodified equivalents automatically.

- Move the popup anywhere with your configured floating-window move binding (`mouse.swap`, default **Super+LMB**). Its position persists across restarts and automatically recovers into an available monitor's work area if a monitor is disconnected or resized.
- Navigate with **Left/Right/Up/Down** (respecting each category's layout, including variable-width kaomoji), **Home/End**, and **PageUp/PageDown**. Press **Down** from the search field to move into the grid, and **Up** from the first row to return to search. Click the search field explicitly to type EN/UK queries.
- Left-clicking an item or pressing **Enter** copies its exact Unicode sequence to the system clipboard (kept persistent and recorded in history by `kohiko-clipboard`), shows a compact ~1.5 s `"Copied to clipboard"` toast (silent, no focus steal, non-stacking, respects notification/DND settings), updates the bounded recently-used list (`emoji_recent`), immediately closes the picker, and restores focus to the previous window.
- Pressing **Escape** closes the picker without modifying the clipboard (handled via a targeted `XK_Escape` grab with auto-repeat suppression so one press closes only the picker without leaking to underlying windows). Clicking categories, the search field, or outside the picker keeps it open. Session lock, logout, and shutdown safely dismiss it.

Press **Super+N** to toggle the minimal floating Notepad scratchpad (`notepad.txt`). It renders UTF-8 text and color emoji with PangoCairo wrapping, supports grapheme-cluster cursor editing and vertical scrolling, moves and resizes via your configured `mouse.swap` / `mouse.resize` bindings (default **Super+LMB** / **Super+RMB**, normally at least `220×140`), and persists its geometry across restarts with automatic clamping if a saved monitor is disconnected. When both Notepad and Emoji Picker are open, the first **Escape** closes only the Emoji Picker.

## Screen sharing on X11

Use the conferencing application's own picker for a monitor or a visible application window. In a direct X11 capture path the application controls selection, cursor and delivery. Kohiko's inactive workspaces unmap their windows. Continued live capture of those unmapped windows and workspace sources is unavailable in the current architecture. Direct X11 capture of a monitor can include the lock screen. See the [Stage 7.2 report](docs/STAGE-7.2.md) for the Telegram correction, off-screen tests and physical verification commands.

## Interactive Settings

Use **Bar** to choose a clock or date preset with a live preview. **Input** lists installed XKB layouts and variants and displays all native keyboard shortcuts (including unassigned actions and **Open emoji picker**) grouped directly on the main page; clicking **Apply** in the shortcut editor immediately saves and applies that shortcut without needing the main **Save** button (while keeping **Advanced bindings** and **Restore defaults**). **Autostart** can select installed applications, choose a workspace and stage changes for the next session. **Wallpaper** browses local images and manages output and workspace overrides. See the [Stage 6.1 report](docs/STAGE-6.1.md) for compatibility and physical review checks.

## Notifications

Open **Kohiko Settings → Notifications** to enable desktop notifications, filter apps that have already sent a notification, set a timeout override, preview the card or restore defaults. Global and application switches apply on click. Save a timeout change in milliseconds. Zero honors the client's request, with five seconds as the server default.

Kohiko provides the standard notification service when the session bus name is available. If Dunst or another provider already holds it, the Settings page and \`kohikoctl notificationstatus\` report that condition. External apps continue to use that provider until it releases the name. Kohiko then claims the vacant name. If you elect to migrate, manage the existing provider through the session configuration you use to launch it.

Desktop cards size to the content and use compact optional icons and avatars. See the [Stage 5.2 report](docs/STAGE-5.2.md) for provider setup and the [Stage 7 report](docs/STAGE-7.md) for layout and focus verification.

## Supported platform, requirements and limitations

- **Platform:** Arch Linux (`x86_64`) with X11 (`xorg-server` and `xf86-input-libinput` / `libinput`). Wayland is not supported.
- **Hardware target:** Tested on AMD Ryzen 3 3200G / Radeon Vega 8 / 16 GB RAM; runs comfortably on modest x86_64 systems with standard X11 TrueColor/DirectColor visuals.
- **Known limitations:**
  - Inactive workspaces unmap their windows, so live capture of unmapped windows and per-workspace screen-sharing sources are unavailable in the current X11 architecture (see [Stage 7.2 report](docs/STAGE-7.2.md)).
  - Native capture of Telegram in Discord's picker uses X11 window-type ordering verified against Electron 44.13.2; physical receiver output and hardware-accelerated video behavior depend on the conferencing client.
  - Direct X11 root/monitor capture can include the lock screen.
  - Hardware PAM authentication, suspend/resume, display hotplug, and specific Bluetooth/Wi-Fi chipsets require physical verification on the target machine.

## Build and stage on Arch

Use a C++20 compiler, Make and pkgconf. The core needs libx11, libxext, libxft, fontconfig, imlib2, PAM, SQLite with FTS5 trigrams, GLib with gio-unix-2.0, librsvg with GdkPixbuf, Cairo with cairo-xlib, and PangoCairo. Install `noto-fonts-emoji` for color emoji rendering. Use shared-mime-info and xdg-utils for desktop integration. Install libxrandr and libxss for output management and idle detection. D-Bus and libpipewire also enable all six device app and tray targets. Use a working X11 installation, fonts, NetworkManager, BlueZ and PipeWire with a session manager for hardware integration.

```sh
make -j3 all
./kohiko --version
stage=$(mktemp -d)
make DESTDIR="$stage" install
find "$stage" -type f | sort
```

To stage under `/usr` (as used by Arch Linux packaging), pass `PREFIX=/usr LIBEXECDIR=/usr/lib/kohiko`:

```sh
make DESTDIR="$stage" PREFIX=/usr LIBEXECDIR=/usr/lib/kohiko install
```

A complete build includes 12 binaries plus the session script and private opener bridge. Check the staged bin directory because missing optional packages can omit native apps. CMake is also supported with `cmake -S . -B build-cmake -G Ninja` and `cmake --build build-cmake -j3` (with `-DKOHIKO_LIBEXECDIR=lib/kohiko` for `/usr` package layouts). Use separate Make and CMake build directories. See [testing](TESTING.md) before trying a session.

## Install and start

**Do not run the 0.23.0 Arch installer.** It could upgrade Xorg in isolation. See the [input failure investigation](docs/INSTALLATION-INCIDENT.md). A working desktop needs no reinstall for this correction.

### Native Arch package & signed Pacman repository

Install `kohikode` directly from the official signed Pacman repository (Arch Linux `x86_64`, `SigLevel = Required DatabaseRequired`):

```sh
# 1. Download and verify the public signing key fingerprint
curl -fsSL https://loji8mode.github.io/kohikode-repo/kohikode-repo.asc -o /tmp/kohikode-repo.asc
gpg --show-keys --with-fingerprint /tmp/kohikode-repo.asc
# Expected: F217 28F8 D5F8 E040 5F07  BCF2 4DD3 1BD3 2B75 B10B

# 2. Trust the key in Pacman's keyring
sudo pacman-key --add /tmp/kohikode-repo.asc
sudo pacman-key --lsign-key F21728F8D5F8E0405F07BCF24DD31BD32B75B10B
rm -f /tmp/kohikode-repo.asc

# 3. Add the repository to /etc/pacman.conf
sudo tee -a /etc/pacman.conf <<'EOF'

[kohikode]
SigLevel = Required DatabaseRequired
Server = https://loji8mode.github.io/kohikode-repo/$arch
EOF

# 4. Sync with a full system upgrade and install
sudo pacman -Syu
sudo pacman -S kohikode
```

Direct `.pkg.tar.zst` downloads and `SHA256SUMS` are also available on the [`v1.0.0` release page](https://github.com/loji8mode/KohikoDE/releases/tag/v1.0.0) (`sudo pacman -U ./kohikode-1.0.0-1-x86_64.pkg.tar.zst`). Packaging files live under [`packaging/arch/`](packaging/arch/); AUR publication (`kohikode` / `kohikode-bin`) is temporarily postponed while new AUR account registration is closed.

If migrating from a manual `/usr/local` installation, read [packaging/arch/MIGRATION.md](packaging/arch/MIGRATION.md) first so stale `/usr/local/bin/kohiko*` binaries do not shadow `/usr/bin/kohiko*`. Existing wallpaper paths under `/usr/local/share/kohiko/wallpapers/` automatically fall back to `/usr/share/kohiko/wallpapers/` when the manual directory is removed.

### Arch preflight

Run `scripts/install-arch.sh --check` as a normal user. It only queries local dependencies. It does not build, request elevation, refresh repositories or change packages, profiles or services. Avoid partial upgrades. Confirm keyboard and pointer operation on a test system before deploying.

The helper checks for a full desktop build and a standard Arch Xorg/libinput session. It needs the following installed packages plus sudo and nproc.

```text
gcc make pkgconf libx11 imlib2 libxft fontconfig pam libxrandr libxss
dbus glib2 sqlite shared-mime-info xdg-utils libpipewire pipewire librsvg pango ttf-dejavu
plymouth polkit
xorg-server xorg-server-common xf86-input-libinput libinput
```

If no Polkit authentication agent is installed, the interactive installer also includes `polkit-gnome`. Flameshot is optional for the default screenshot shortcut. The optional Bluetooth user setup needs bluez, bluez-tools, bt-agent and systemctl. For a smaller build or a different input stack, review the build targets separately. The standalone Make and CMake targets do not run the Arch checks.

### Deployment

Stage first. The install uses the existing Kohiko names and paths, including absolute XDG autostart, X session, pixmap and service paths. A different CMake prefix alone cannot isolate them. Use a disposable Arch system or a separate test installation. Keep the prior build, a copy of every existing file the stage would replace, and a copy of the config and data directories. Record which staged paths were previously absent. Use your package manager for package-owned files.

On that target choose one installation method.

- **Arch helper** — Run `scripts/install-arch.sh` (or `scripts/install-arch.sh --yes`) as the login user. Missing required dependencies (including `plymouth`, `polkit`, and `polkit-gnome` if no Polkit agent is present) are installed via a coherent `sudo pacman -Syu --needed <missing...>` only after explicit `[y/N]` authorization (or `--yes`); already-installed packages are never reinstalled and partial upgrades are never run. It then builds, runs `sudo make install`, creates missing config and `~/.xinitrc` files, offers default Boot Splash activation on fresh supported setups (preserving existing themes, disabled preferences, and reporting partial setups for repair), and with Bluetooth prerequisites present enables the user pairing service and suppresses competing Blueman autostart for that user.
- **Manual** — Run `sudo make install` from the verified build. For a fresh user, seed the config once as that user with the commands below.

```sh
mkdir -p "$HOME/.config/kohiko"
cp -n /usr/local/share/kohiko/default.conf "$HOME/.config/kohiko/kohiko.conf"
```

Review the sample workspace launches, terminal, browser, wallpaper and shortcuts first. The sample launches Zen, Discord, Telegram, Steam and Flameshot. Select **Kohiko** at X11 login or use `exec /usr/local/bin/kohiko-session` as the final command of a dedicated startx session. Never launch a second WM on a running desktop. The wrapper supervises crashes and exits normally on `kohikoctl quit`. The optional user Bluetooth agent unit is installed without being enabled by Make. See [device integration](docs/AUDIO_NETWORK_BLUETOOTH.md).

## Upgrade and rollback

- Both original main profiles use `~/.config/kohiko/kohiko.conf`. You can also set `KOHIKO_CONFIG_PATH` for the session or pass an explicit filename to `kohiko`. Set `KOHIKO_STATE_DIR` to use a candidate data directory. Pick one profile at a time. Separate candidates are never merged automatically.
- Startup adds missing schema values after a backup. It keeps existing values, comments, repeated lines and unknown directives. The active new setting wins. Without it, a true legacy `general.adaptive_placement` selects Adaptive. Missing, false or unrecognised values select Rules. A profile with no identifying flag cannot be distinguished from Rules. Choose Adaptive explicitly in that case. An absent file stays absent until a Settings save. Use the sample for default shortcuts.
- Before migration the current file is copied to `kohiko.conf.bak`. Earlier snapshots are retained with numbered suffixes. A failed backup stops migration. Native app preferences under the XDG config directory remain separate. The WM uses `$XDG_DATA_HOME/kohiko` or `~/.local/share/kohiko` for state by default. Adaptive reads `placement_habits` and backs up headerless records as `placement_habits.v1.bak` before conversion. Rules leaves this file alone.
- To undo a mode change, select the other mode and save. To undo a migration, exit the session first. Inspect the snapshots and restore the intended file. `kohikoctl restore-config` overwrites the current config with the latest .bak. A unified restart migrates missing settings again.
- Record the original user mimeapps.list and any desktop-specific overrides before editing defaults. For a full rollback, include both `window_preferences` and `placement_habits` in the state backup. Log out, restore the previous installation from its package or recorded file backup, remove only newly introduced paths from the staging manifest and restore the matching config and state snapshots. **The original Rules release deletes Adaptive history on startup.** Preserve a separate copy before booting it. Do not rely on uninstall to recover overwritten files.

See the [feature guide](docs/USER_GUIDE.md), [clipboard guide](docs/CLIPBOARD_KEEPER.md), [architecture](ARCHITECTURE.md), [roadmap](ROADMAP.md), [test record](TESTING.md), [changelog](CHANGELOG.md) and [third-party notices](THIRD_PARTY_NOTICES.md). The original MIT license and attribution are in [LICENSE](LICENSE).
