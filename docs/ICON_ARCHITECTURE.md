# KohikoDE Shared Application Identity & Icon Architecture

KohikoDE uses a single, lightweight, two-layer native icon infrastructure with
zero Qt/GTK dependencies and no application-specific hardcoded mappings.

## Layers

### 1. Application Identity (`include/AppIdentity.h`, `src/AppIdentity.cpp`)
Resolves user-facing identifiers back to installed freedesktop `.desktop`
entries (`AppIndex` / `IndexedApp`) without ever executing commands or scripts:

- `ExtractExecutableToken(commandLine, &isFlatpak)` — parses simple commands
  (quotes, escapes, leading `env`, `KEY=VALUE`, `flatpak run <app-id>`) and
  rejects compound shell pipelines/metacharacters.
- `ResolveExecutableCandidates(execToken)` — follows symlinks via `realpath()`
  and performs a bounded, read-only static inspection (`O_RDONLY | O_NOFOLLOW`,
  ≤ 4 KiB) of `#!` shell wrapper scripts to extract `exec <target>` basenames.
- `MatchDesktopEntry(catalog, id)` — exact case-insensitive desktop ID match.
- `MatchCommand(catalog, commandLine, fallbackResolver)` — priority order:
  Flatpak app-id → `desktopId` → `execBinary` → `StartupWMClass` → unique
  `Icon=` basename → optional exact `IconResolver` lookup.
- `MatchNotificationApp(catalog, appId, appName, fallbackResolver)` — handles
  `desktop:<id>`, `name:<name>`, and exact app identity fields.
- `MatchWindowRuleIdentity(catalog, appKey, wmClass)` — exact identity lookup
  for window rules (`app:` / `class:`).

### 2. Icon Decoding, Caching & Rendering (`include/IconSurfaceCache.h`, `src/IconSurfaceCache.cpp`)
Provides unified ARGB32 Cairo decoding, aspect-ratio preservation, symbolic
recoloring, bounded LRU caching, and EWMH `_NET_WM_ICON` publishing:

- `IsSymbolicIconName(nameOrPath)` — detects freedesktop `-symbolic` icons.
  Full-color application icons are never tinted.
- `DecodeIconFileToSurface(path, size, symbolicTint, tintRgb)` — decodes
  `.svg`/`.svgz` via `librsvg`, `.png` via Cairo, and `.xpm`/other raster
  formats via `gdk-pixbuf` into a centered `size × size` `CAIRO_FORMAT_ARGB32`
  surface with full 8-bit alpha.
- `SurfaceToPixmaps(...)` — converts a decoded surface to an X11 `Pixmap` +
  optional 1-bit shape mask for legacy `XCopyArea` callers.
- `IconSurfaceCache` — bounded LRU cache (default 128 entries) backed by
  `IconResolver`. Caches negative lookups, exposes `Draw(cairo_t*, ...)`, and
  supports zero-polling `Invalidate()` / `SetTheme(...)`.
- `SetWindowIconFromName(display, window, iconName, sizes)` — publishes EWMH
  `_NET_WM_ICON` (`XA_CARDINAL`, unpremultiplied ARGB) for native windows.

## Consumers

- **Launcher** (`LauncherIcons.cpp`) — calls `DecodeIconFileToSurface()` from
  its existing async worker thread and inotify watcher.
- **Shared UI toolkit** (`UiIconCache.cpp`, `UiWindow.cpp`) — delegates to
  `IconSurfaceCache` for both Cairo rendering (`Draw`) and legacy `Pixmap`+mask
  callers (`Get`), and publishes `_NET_WM_ICON` automatically in
  `UiWindow::Create()`.
- **Settings** (`SettingsWindow.cpp`, `SettingsAutostart.cpp`,
  `SettingsDialogs.cpp`) — uses `AppIdentity` + `IconSurfaceCache` across
  Startup, Default Applications, Notifications, Window Rules, and picker
  dialogs, and publishes `_NET_WM_ICON` for `kohiko-settings`.
- **Notifications** (`NotificationPopup.cpp`) — decodes app icons through
  `DecodeIconFileToSurface()` while preserving freedesktop `image-data` and
  `image-path` protocol semantics.
- **Rule chooser & native desktop apps** (`ChooseWindowDialog.cpp`,
  `kohiko-audio`, `kohiko-network`, `kohiko-bluetooth`, `kohiko-open`) —
  publish `_NET_WM_ICON` and reuse `UiIconCache`.

## Adding a New Native KohikoDE Application

1. Ship `assets/icons/<app-id>.svg` and `desktop/<app-id>.desktop` with matching
   `Icon=<app-id>` and `StartupWMClass=<app-id>`.
2. If using `UiWindow::Create(title, "<app-id>", ...)`, `_NET_WM_ICON` and
   `DrawIcon()` are configured automatically.
3. For custom X11 windows, call `SetWindowIconFromName(display, window, "<app-id>")`
   and render icons through a single `IconSurfaceCache` instance, calling
   `Invalidate()` on theme reload.
