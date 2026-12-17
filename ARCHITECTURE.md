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
5. The common WM applies capacity checks, floating geometry, session topology, fullscreen and focus. `ApplyTileDirections` uses one bounded neighbor walk. Direct tree swaps here cannot trigger user-move hooks. `Arrange`, `NoteRaised` and `RestackTileBelowFloating` own stacking. `Unmanage` forgets the XID even while learning is inactive.
6. `SessionStore` saves the shared window graph on orderly shutdown. An X11 restart can adopt surviving clients. Logging out normally ends X clients and is a different operation.

## Placement and transition invariants

A valid session destination with session priority wins first. Next come the explicit rule, remaining session destination, workspace launch, transient parent, eligible prediction and focused workspace. The selected monitor follows the shared visibility and parent rules. Resource limits can still trigger the ordinary layout fallback. A restored BSP position takes precedence over tile directions. Floating edge alignment is explicit.

The model uses WM_CLASS class or its instance fallback. It requires at least three votes, 70% agreement and a leading choice covering at least half the counted openings. Workspace and each axis are independent. Only genuine opportunities increase exposure. Adoption, identified autostarts, transients and utility types are excluded from opening counts. PID attribution is best effort for 60 seconds. Only the actively moved tile votes on swap. The latest vote replaces an earlier vote for that XID. Whitespace or comment-prefixed keys cannot round-trip through the legacy token format and are excluded from learning.

Settings uses the same enum schema as migration. Save applies edited controls to a fresh file snapshot, replaces it via a private adjacent temporary file and invokes `kohikoctl reload` through PATH. The WM parses a candidate config first. A mode-only change selects the policy and returns before regrabs, wallpaper work or arrangement. No client is remapped. Combined changes use normal config reload. Workspace count remains a startup setting. A missing IPC helper or unreachable WM leaves the selection on disk for the next launch.

`PlacementStrategies` constructs the adaptive store on first use and retains it in memory while inactive. No learning, predictions or habit-file writes occur in Rules. Unknown newer habit formats stay untouched. Legacy backup failure disables persistence for that run. Only explicit edits write window rules. See [README](README.md) for locations and rollback.

## Extension points and costs

- Keep stacking order in the WM. Its existing raise serial and repository visibility queries are inputs to a future ordered stack model. Test the actual X tree as well as IPC state.
- `Xdg`, `DesktopEntry`, `AppIndex`, `AppDirWatcher`, `IconResolver` and `LauncherScoring` separate discovery, invalidation, resolution and ranking from launcher drawing. Desktop-file indexing is the place to extend Flatpak discovery and deduplication.
- Device apps share `UiWindow`, widgets, theme, SVG and icon caches, popup and scroll primitives. Settings and the chooser retain custom Xft editors. `BarLayout` separates hit testing from `Bar`. Keep device work outside UI callbacks via `OperationWorker` and `DBusOperationQueue`.
- `kohikoctl clients` and `monitors` expose separate XIDs, workspaces, monitor IDs and rectangles. These are metadata for future capture selection. There is no capture backend or portal provider in Stage 1. PipeWire currently serves audio.
- No new daemon, timer or mode polling. The existing idle WM tick is one second. Adaptive rewrites the sorted habit file synchronously on observations. IPC has bounded synchronous client waits. Profile those paths before batching writes or changing the event model.

The [subsystem reference](docs/ARCHITECTURE.md) covers the inherited UI, renderers, notifications and build structure.
