# Stage 8 · Bug fixes, stability and performance · 0.23.8

Baseline `03474bf` (0.23.7.2). Stage 8 keeps the lightweight X11 architecture. The release is a review candidate for the working desktop.

## Bug fixes and root causes

| Issue | Root cause and correction | Verification |
| --- | --- | --- |
| New ordinary windows moved keyboard focus away from the window under a stationary pointer | The visible-client path in `Manage()` called `Focus(new)` after arranging. The enter handler deliberately ignores crossings at unchanged root coordinates, so nothing resolved the new layout against the pointer. In focus-follows-mouse mode the WM now asks X11 for the actual root child after mapping and restacking. It resolves that window through the existing modal and stacking rules. Explicit activation, transient and modal focus, workspace history, the first-window fallback, and click-to-focus mode keep their own paths. | The baseline failed the off-pointer float case. The new test uses real X input focus, `_NET_ACTIVE_WINDOW`, key delivery and root pointer coordinates in Rules and Adaptive on one and two outputs. |
| The keyboard-driven rule chooser could open without receiving keys | The chooser declared the dialog type with no transient parent. Once ordinary windows stopped taking focus by mapping, the shortcut could open the editor outside the pointer and leave it unfocused. The WM passes the chosen client XID and the editor declares its modal transient relationship. | The live window rules test moves the pointer away and checks actual X11 focus, keyboard save, cancel and reset. |
| Native controls were interleaved with newly docked third-party icons | Both kinds of icon shared a single arrival-ordered XEmbed row. The XEmbed owner now embeds external icons in one row and explicitly registered Network, Bluetooth and Audio widgets in a separate ordered row. The group reserves room for keyboard layout and power and has a shared theme tint. Only whole external icon slots fit into the available area. | Native and external ordering, theme pixels, crowded width, centered clock, XKB, dismissals and tray input tests. The screenshot gallery is from real Kohiko panel and tray processes on Xvfb. Third-party icons in the comparison are XEmbed fixtures. An XRandR removal and return preserved tray ownership and existing icon IDs. |
| Keyboard XKB indicator gained different corner pixels across repeated redraws during the panel implementation | Cairo blended the group edge onto previously blended pixels. Clearing the backing rectangle before applying coverage keeps the corners stable. The XKB burst fixture also synchronizes each test request before closing its temporary X connection. | The existing XKB test checks that the rendered pixels return to their previous state. |
| A slow IPC request could freeze the desktop for about a second | The WM accepted a stream client and synchronously waited for its data on the X11 thread. The event loop now polls the listener and bounded, nonblocking client slots. It keeps incomplete lines and partial replies until they are ready or time out. A one-line request or a request ending at EOF is accepted. | The split-line fixture checks actual workspace publication while another command is incomplete. The equivalent baseline timed at roughly 0.99 seconds and the candidate at roughly a millisecond. A syscall trace reproduced the blocking baseline read. |
| WM restart destroyed foreign XEmbed tray windows | XDestroyWindow also destroys inferiors. Shutdown now unmaps and detaches foreign icons before destroying tray containers. The save set preserves foreign XIDs if the WM connection closes unexpectedly, and native clients schedule re-docking after reparenting to the root. | Baseline returned X11 `BadWindow` on the original icon after shutdown. A real Network tray process and an external XEmbed fixture survive two controlled restarts with the same XIDs. |

## Audit scope

The review followed the shared WM, the user-visible entry points and the existing regression fixtures. The evidence archive records the per-suite results and performance samples.

| Area | Code paths and probes |
| --- | --- |
| Placement, stacking, activation and output changes | Shared policy and stack, BSP moves, modal and fullscreen layering, maximization restoration, input delivery, workspace movement and RandR topology. Rules, Adaptive, named output and workspace persistence, X11 type classification and capture metadata. |
| Input and settings | XKB group changes, real pointer and keyboard events, layout changes, binding validation, custom clock/date formats, isolated save/reload and retained user settings. |
| Application launch and defaults | Desktop entry discovery, MIME defaults, XDG precedence, dispatch, path validation, launcher open/filter/refresh and real pixels. |
| Files and clipboard | Persistent index, watcher invalidation, disabling file search, generated index workloads, clipboard ownership transfer, large payloads and restart. |
| Panel, native controls and notifications | Actual XEmbed windows and popup anchors, native dialogs, private D-Bus for NetworkManager and BlueZ, a private PipeWire graph, compact notifications, action delivery, dismissal, stacking and lock privacy. |
| Wallpaper, lock and sessions | Wallpaper selection and cache paths, lock contrast and centered dummy input, PAM build and recovery tests, autostart, graceful shutdown and session restore. Physical PAM authentication and suspend/resume remain separate. |
| Installation and X11 compatibility | Mocked Arch dependency transactions, old helper retirement, staged Make and CMake paths, extracted archive build, ICCCM/EWMH metadata and the Stage 7.2 Discord/Electron regression. |

## Performance and resource measurements

Compare identical isolated workloads on the Ryzen 3 3200G host using the release build flags. The performance report in the evidence archive gives the median and p95 timings, RSS, CPU ticks, voluntary wakeup proxies, descriptor counts and X resource samples. The Xvfb traces measure WM processing and observable X11 state. The polling and ptrace timings include their own observer overhead. File fixtures use generated data. Package updates and the physical user's application profiles are outside the benchmark.

The initial seven-sample IPC comparison measured 988.52 ms baseline median and 0.73 ms candidate median while another client was waiting to send. Routine startup, input and rendering measurements serve as regression comparisons. Each mode completed 420 map, focus, resize and restore cycles in approximately two minutes per build. The candidate kept nine file descriptors, two threads, 47 X resources and 2,964,484 pixmap bytes from the first post-warmup sample to the last in both modes. The release makes no claim about hardware-accelerated frames, all-day sessions, real device stability or a faster application on every launch.

## Remaining checks on the physical desktop

- In both placement modes, leave the pointer over a visible app and launch a tile or floating window on the same output and on a second output. Test under-pointer mapping, modal dialogs, explicit activation and workspace return with synthetic text.
- Check the panel at the user's configured colors and font. Add and remove actual XEmbed applications. Check the native popups, their active devices, the clock position, display hotplug and the power control.
- Verify the physical lock, authentication, suspend/resume and logout during an authorized test window.
- The user confirmed Telegram appeared in Discord's native picker on 0.23.7.2. Verify thumbnail and receiver output independently after the Stage 8 build is authorized for physical testing. Inactive-window capture and per-workspace streaming remain unavailable.

Development used the source tree and isolated X servers. The release evidence records the before-and-after hashes of the installed files. Source publication, desktop installation and physical GUI control are separate steps.
