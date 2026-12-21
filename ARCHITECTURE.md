# Unified architecture

## Source decisions

The two primary archives were compared as separate, clean extracts. The latest archive copies in the historical collection have the same SHA-256 values. Only the primary sources were imported. A read-only check of 0.21.4, Adaptive 0.21.5 and Rules 0.22.0 confirmed the headerless format, v2 upgrade and later split.

| Area | Choice and evidence |
| --- | --- |
| Core | Both branches use C++20, Xlib, Xft, Imlib2, PAM, XRandR and BSP. The workspace manager, layout engine, monitor manager and session store sources match. One implementation of each suffices. |
| Rules 0.22.1 | Uses exact app identities, role and type, per-property specificity, legacy actions, chooser and Settings editor. Startup-only session matching protects against later XID reuse. Its XEmbed deadline and cached panel redraws fit the shared event loop. |
| Adaptive 0.21.13 | Contributes the original confidence model and on-disk store, startup provenance, path overrides, version command and bounded IPC waits. The model avoids training on its own predictions. The older parser and second BSP nudge implementation would duplicate code. |
| Native apps | Kept the Rules operation queues, eventfd completions, cancellable UI timers, tray interaction and instance locking. The unified build fixes missing worker links in two inherited NetworkManager tests and releases the UI font while the X connection is alive. |
| Clipboard | A single standalone keeper supports owner exit, INCR, history and binary formats. The Adaptive bridge and in-WM clipboard connection were tied to the nested session. XFixes and the polling fallback now have mutually exclusive ownership detection paths. |
| Startup | The shared AutostartPlan identifies a program by executable basename after environment prefixes. Workspace launches take priority, then the program list, then XDG. Same-source repetitions survive. Adaptive previously included arguments in identity. Distinct argument variants across sources may therefore coalesce. |

The source tree excludes nested servers, private input tools, MPX, Automation and KohikoMacro integrations. A legacy isolated-workspace binding remains text in an imported file and has no destination here. The build has no dependency on Xephyr, a private input stack or an additional WM.

## Ownership and event flow

1. `Application::Run` claims the X11 root, handles recovery, migrates and loads the profile, constructs one `WindowManager` and starts `EventLoop`.
2. The loop waits on X11, IPC and watched file descriptors with animation, notification and XEmbed deadlines. `EventDispatcher`, `KeyboardManager` and `MouseManager` route input. IPC dispatch and shortcuts share commands.
3. `WindowManager::Manage` classifies windows, records X properties in `ManagedWindow`, resolves explicit rules and consumes at most one startup session record per eligible XID. `WindowRepository` owns clients. A pending XEmbed window retains its adoption flag through the docking grace interval.
4. `PlacementRequest` carries values into the active strategy. `RulesPlacement` resolves the workspace chain and explicit horizontal and vertical directions. `AdaptivePlacement` extends only the unanswered decisions and manual-move hooks. Neither strategy manipulates X, workspaces, monitors, clients or tree nodes.
5. The common WM applies capacity checks, floating geometry, session topology, fullscreen and focus. `ApplyTileDirections` uses one bounded neighbor walk. Direct tree swaps here cannot trigger user-move hooks. `ArrangeMonitor` computes presentation geometry. `WindowStack.cpp` derives a single visible client order. `Unmanage` forgets the XID even while learning is inactive.
6. `SessionStore` saves the shared window graph on orderly shutdown. An X11 restart can adopt surviving clients. Logging out normally ends X clients and is a different operation.

## Placement and transition invariants

A valid session destination with session priority wins first. Next come the explicit rule, remaining session destination, workspace launch, transient parent, eligible prediction and focused workspace. The selected monitor follows the shared visibility and parent rules. Resource limits can still trigger the ordinary layout fallback. A restored BSP position takes precedence over tile directions. Explicit floating edges win on their respective axes.

The compatible v2 model uses WM_CLASS class or its instance fallback. It requires at least three votes, 70% agreement and a leading choice covering at least half the counted openings. Workspace and each axis are independent. Only genuine opportunities increase exposure. Adoption, identified autostarts, transients and utility types are excluded from opening counts. PID attribution is best effort for 60 seconds. Only the actively moved tile votes on swap. The latest vote replaces an earlier vote for that XID. Whitespace or comment-prefixed keys cannot round-trip through the legacy token format and are excluded from learning.

Settings uses the same enum schema as migration. Save applies edited controls to a fresh file snapshot, replaces it via a private adjacent temporary file and invokes `kohikoctl reload` through PATH. The WM parses a candidate config first. A mode-only change selects the policy and returns before regrabs, wallpaper work or arrangement. No client is remapped. Combined changes use normal config reload. Workspace count remains a startup setting. A missing IPC helper or unreachable WM leaves the selection on disk for the next launch.

`PlacementStrategies` constructs the adaptive store on first use and retains it in memory while inactive. Rules bypasses Adaptive observations and inference. Both modes read and save direct manual size choices. Unknown newer habit formats stay untouched. Legacy backup failure disables persistence for that run. Only explicit edits write window rules. See [README](README.md) for locations and rollback.

## Presentation and input invariants · 0.23.2

`ManagedWindow` keeps the floating restore rectangle and BSP membership separate from the two maximization flags. `WindowPresentation.cpp` handles the initial EWMH state, add/remove/toggle requests, property changes and the keyboard command. Read-modify-write preserves unrelated atoms. The same-state check stops property feedback. The work area supplies maximized axes. Fullscreen temporarily overrides both. Iconification unmaps the client and collapses empty subtrees in the layout pass while retaining the BSP path and ratios.

`Restack` computes a bottom-to-top vector of visible XIDs. The ordinary layers are tiles, floats, expanded clients, explicit above and fullscreen. Transients inherit at least the owner's layer, with depth and modality deciding precedence. Temporary tile carry, visible scratchpad and WM-owned modal UI have special handling. Within a floating priority group each intersecting unequal pair creates a directed edge from larger to smaller footprint. Area strictly decreases along an edge, so cycles are impossible. The ready queue follows activation serial and XID. A pairwise overlap comparator would violate strict weak ordering. Work for a group of n floats is quadratic, only on relevant events. Unchanged orders issue no X restack request.

`FocusTarget` handles modal ancestors and blocks covered clients below maximization or fullscreen. Focus updates repository, BSP focus, active-window property and X input focus. Real child IDs from root grabs select drag targets, with reverse stack hit testing as fallback. Automatic workspace focus recovery uses history without rewriting it. FocusIn reconciliation checks for stale notifications. When focus follows the mouse, a newly mapped ordinary client cannot use an application startup activation request to take focus from the client under the stationary pointer. Launcher submission restores focus before dispatch. Focus assigns the X11 border pixel even when smart borders hide the border so that later tiling can reveal the assigned color. Closing a client cancels animation, mouse and hover references before repository removal.

## Persistence and Adaptive choices

`WindowPreferences` stores a percent-encoded WM_CLASS application and instance, role and normalized type. Transients get a distinct type suffix. Titles, PIDs and XIDs are absent from the key. `PlacementStrategies` gates predictions and observations. Size is a direct preference shared between modes. It is recorded only when a completed WM resize actually changes dimensions. On reopen the WM checks normal hints, available work area and edge rules. A session rectangle wins for a surviving client. Automatic clamping never edits the stored preference.

Each Adaptive field has a separate history of up to 12 final choices. Repeated actions on the same live XID replace its contribution. On unmanage the sample stays and the XID association is forgotten. The newest sample has weight 1. Each older sample has 0.8 times its successor's weight. Confidence is the winning share times the lesser of one and the winner's count divided by three. At least three agreeing samples and a weighted share of 70% are required. Recent choices age earlier evidence even without a wall clock. There is no background timer. Explicit IPC edits establish a new starting choice. Empty legacy-field histories mask superseded class predictions for that key.

Workspace moves, successful mode changes, completed floating drags and resizes, explicit output transfers and the actively moved tile in a swap supply evidence. Geometry classifies each axis by thirds of the usable travel. The relative tile policy scores existing slots and exchanges at most one eligible peer, checking minima and excluding pinned, expanded and transient peers. Monitor predictions require multiple connected outputs, a matching name and an undecided destination. Automatic insertions, mode reloads, restoration, hotplug and client requests never cast votes. The compatibility model still counts eligible opening opportunities and records class-level movement for plain windows. Scoped choices supersede class fallback per field.

`window_preferences` uses an atomic private file with at most 512 identities. Unknown formats disable writes. The v2 class store accepts up to 4,096 classes and an 8 MiB input file, preserving an oversized original. Historic data keeps its existing format and migration backup. Neither store creates a `windowrule`.

## Session and application integration · 0.23.3

The session wrapper prepares the X11 identity, preserves explicit environment choices and appends missing Flatpak export roots. It publishes an allowlist to D-Bus and systemd user activation once, before the supervised WM loop. Only the wrapper changes PATH to include the private bridge. Direct WM, Settings and opener invocations also normalize desktop and data roots before GLib caches them.

`AppIndex::Catalog` is the shared application inventory. It considers user data first, then ordered absolute data directories. Lexical relative paths preserve the desktop ID of symlinked Flatpak exports. The first ID claims precedence before visibility checks, so a Hidden entry masks the lower copy. Internal history keys retain their old suffix-free spelling. CLI and MIME APIs take the complete ID. NoDisplay filters launcher views independently of MIME eligibility.

The version 5 atomic snapshot in `$XDG_CACHE_HOME/kohiko/app_index.cache` holds both names, MIME declarations and the original Icon field. The reader rejects incompatible cache versions. A change of icon theme or scale no longer requires parsing desktop entries. It records locale, desktop, executable search path and source stamps. A metadata edit reuses the other entries. Changed directories trigger a fresh file inventory with reuse of unchanged records. Inotify watches nested directories and ancestors of missing roots. Successive events coalesce on the launcher worker. Application changes leave the home-file index alone. Each user of the snapshot applies its own visibility filters. No process treats cached Exec text as an executable command.

`LaunchRequest` separates desktop IDs, URIs, containing folders and manually entered commands. Only explicit user commands keep the original shell semantics. XDG autostart resolves the original entry by ID after deduplication. `kohiko-open` revalidates desktop entries, uses GIO for MIME recognition, native default lookup and argument expansion, and calls org.freedesktop.Application for D-Bus activation. Multiple targets are grouped by handler. Each application receives one or more requests as its field codes require. Invalid handlers report errors. A short-lived inherited dispatch chain bounds indirect wrapper loops.

Settings and the CLI share the same compatibility and default editor. The editor rereads user configuration, changes only selected keys, preserves fallback IDs and writes private temporary files before atomic replacement. Existing desktop-specific user keys keep precedence. Edits are atomic per file. A selection affecting multiple preference files is not a cross-file transaction.

## Launcher · 0.23.5

The application worker publishes a searchable AppIndex snapshot independently of the personal filename database. It prepares normalized names and popularity once per snapshot. The foreground thread sorts copied matches, resolves selection by identity on refresh and uses the same visible range for rendering, browsing and scrolling. Enter still freezes a LaunchRequest. The UI owns X11 input, the backing pixmap, Xft draw context and the final Cairo Xlib composite.

The first visible batch starts a sleeping icon worker in the WM process. Its eventfd mailbox holds the latest viewport. A generation number prevents publishing a stale batch after new input. The worker resolves icon names for physical pixel sizes, loads images, and monitors the relevant directories using inotify. A source or theme event clears its resolution snapshot and raster cache. It repeats the current request. A shared completion eventfd also carries index changes into the main select loop. Shutdown cancels the file index, joins the workers and closes their descriptors.

The 128-entry raster LRU holds Cairo image surfaces keyed by path and size. A generation can additionally hold the current and pending visible batches. Negative lookups are cached. The resolver bounds its name cache at 1,024 keys. The renderer reuses its pixmap until resize and copies existing pixels on Expose. Caret blink changes a two-pixel strip. See [Stage 4](docs/STAGE-4.md) for limits, cache lifetime and measurements.

### Personal storage

SearchPaths validates local roots against mountinfo. FileIndex uses a low-priority SQLite writer, an independent reader and eventfd notifications. Folder stamps let startup and resume reuse unchanged rows. Directory events reconcile affected parents. Mount events re-evaluate the root set and detach missing trees. Prefix and trigram queries return bounded candidates. The reader rechecks file type, access and exclusions before publication. Configuration and query generations invalidate stale work, including SQL progress callbacks. No file traversal runs inside launcher painting or application scoring.

Settings saves the search switch separately and calls `kohikoctl reloadsearch`. The WM reloads only search preferences and recomputes the open view. The disabled state clears the file query, suppresses every non-application fallback and wakes the workers for cancellation. Closing the writer scope releases SQLite and directory and mount watches. The idle workers wait indefinitely until needed. Starting disabled skips worker creation. The database stays on disk. The [Stage 5 report](docs/STAGE-5.md) lists limits and test coverage.

### Native controls

UiWindow owns its top-level X resources and dispatches events, focus, timers and worker descriptors. A modal color picker borrows the parent display. UiTheme derives surfaces and accent contrast from the profile. TextEdit and EditClipboard supply UTF-8 selection, editing and X11 clipboard handling to both widget and custom renderers. OpenWithDialog loads compatible handlers and delegates opening to Applications through OperationWorker. Native device applications request snapshots over separate worker connections and marshal completion back to the display thread.

### Native appearance and tray panels

UiTheme derives control fills, foreground colors and selection contrast from the same configuration as Settings. UiDrawing rasterizes rounded paths with Cairo on the existing X11 backing targets. Xft and the X11 graphics contexts share the target and clipping bounds. The native vector cache stores premultiplied Lucide rasters by asset, physical size and palette color. Third-party icons still use the icon cache. NativeFont resolves the system sans-serif default and honors explicit native and legacy custom font patterns. UiWindow reloads changes from the profile directory while the corresponding native app is open.

PopupMenu now owns an anchored override-redirect panel and participates in TrayIconClient's existing event loop. The panel clips and scrolls its snapshot within the X screen, grabs input while open, then releases both grabs before invoking a selected action. Device callbacks retain their existing worker queues. The tray host keeps third-party icons in their XEmbed windows. FolderPicker uses an OperationWorker to read one local directory at a time, and presents only the folders the user elected to browse.

### Desktop notifications

NotificationServer watches the standard session D-Bus name and claims it without replacing its current owner. EventLoop selects on the notification connection and schedules the nearest active card expiry. NotificationCenter shares the X11 card implementation with the audio widget, groups cards by output geometry and bounds the visible stack. A card never requests input focus. Close and action events are routed from its own X11 window to the client that sent the notification.

NotificationServer bounds and validates UTF-8, action arrays and raw images. App identifiers prefer the reported desktop ID and fall back to a normalized app name. Settings writes preferences to the existing profile and requests live reconfiguration through IPC. The XDG state roster holds only identifiers and display names.

NotificationCenter retains at most 32 records, including up to five visible cards. While locked, it unmaps visible cards and stores their remaining display time. New notifications stay as bounded payloads until they can be shown. The desktop routes native Audio device toasts through its WM socket so they share the same policy.

### Panel and system UI

Each Bar keeps an X11 backing pixmap and uses the shared theme and Cairo renderers. The clock reservation is centered in local output coordinates. Workspace, clock, CPU, temperature and right status bands have independent invalidation. SystemTray reparents its existing XEmbed container when the primary bar changes.

PanelMetrics samples Linux CPU counters and allow-listed CPU hwmon channels on a shared worker. The WM consumes the latest sample. The keyboard indicator responds to XKB events and cycles existing groups. The tray popups recompute rows from device snapshots and repaint damaged rows. Full Audio binds playback controls to PipeWire node IDs. The lock screen samples the composed wallpaper and caches contrast separately for the clock and date. XConnection installs the full-root cover in its stack policy before mapping it. Subsequent WM-controlled maps and raises place root-level clients below the cover, and the raw configure path strips their stack changes while locked. RandR updates resize the cover before the WM arranges clients against the new geometry.

## Extension points and costs

- Keep stacking order in the WM. Route changes through the shared stack and focus resolver. Test the actual X tree as well as IPC state.
- `Xdg`, `DesktopEntry`, `AppIndex`, `AppDirWatcher`, `IconResolver` and `LauncherScoring` separate discovery, invalidation, resolution and ranking from launcher drawing. Use this inventory for future selectors.
- Device apps share `UiWindow`, widgets, theme, SVG and icon caches, popup and scroll primitives. Settings and the chooser retain custom Xft editors. `BarLayout` separates hit testing from `Bar`. Keep device work outside UI callbacks via `OperationWorker` and `DBusOperationQueue`.
- `kohikoctl clients` and `monitors` expose separate XIDs, workspaces, monitor IDs and rectangles. These are metadata for future capture selection. There is no capture backend or portal provider in Stage 1. PipeWire currently serves audio.
- No new daemon, timer or mode polling. The existing idle WM tick is one second. Adaptive rewrites the sorted habit file synchronously on observations. IPC has bounded synchronous client waits. Profile those paths before batching writes or changing the event model.

The [subsystem reference](docs/ARCHITECTURE.md) covers the inherited UI, renderers, notifications and build structure.
