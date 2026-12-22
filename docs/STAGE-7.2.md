# Stage 7.2 · Native Discord capture compatibility

KohikoDE Unified 0.23.7.2 builds on `7e21b52` (`0.23.7.1`). It corrects an X11 window-type ordering incompatibility that prevented Telegram from appearing in Discord's application source list. The fix applies to managed clients in both Rules and Adaptive modes. The existing workspace unmapping architecture is retained after completing isolated X11 feasibility and input-isolation testing. The installed desktop (`0.23.7.1`) and running authenticated applications were left untouched.

## Telegram enumeration

The user's first screenshot showed Telegram visible beside Discord on workspace 2 while Discord's Applications tab listed Zen Browser (black preview) and Discord, omitting Telegram. The second screenshot showed one whole-screen source under the Screens tab. Diagnostic evidence omits private screenshots and window caption text.

Read-only X11 queries of the running session on workspace 2 recorded:

| Property | Telegram main window | Discord main window | Zen Browser main window |
| --- | --- | --- | --- |
| `WM_CLASS` | Telegram / TelegramDesktop | discord / discord | Navigator / zen |
| `WM_STATE` and `_NET_WM_STATE` | Normal, no flags | Normal, no flags | Normal, no flags |
| `WM_NAME` | Nonempty STRING | Nonempty UTF8_STRING | Nonempty COMPOUND_TEXT |
| `_NET_WM_NAME` | Nonempty UTF8_STRING | Nonempty UTF8_STRING | Nonempty UTF8_STRING |
| `_NET_WM_WINDOW_TYPE` | KDE override, then NORMAL | NORMAL | NORMAL |
| Mapping and root-relative geometry | Viewable at 965,36, 945×1034 | Viewable at 10,36, 945×1034 | Unmapped at 0,26, 1920×1054 |
| `_NET_WM_DESKTOP` | 1 | 1 | 0 |
| Hierarchy and attributes | Direct root child, no children, depth 24, visual 0x322 | Direct root child, no children, depth 24, visual 0x21 | Direct root child, two children, depth 32, visual 0x90 |
| Override redirect | False | False | False |

All three windows were present in `_NET_CLIENT_LIST`. The root had no `_NET_CLIENT_LIST_STACKING` property. Telegram also had a separate mapped 20×20 override-redirect tray icon with no ICCCM state and no managed-list entry.

Discord stable 1.0.176 bundles Electron 44.13.2 (`Chrome/152.0.7977.169`). Its installed desktop core routes source enumeration through Electron's `desktopCapturer.getSources`. Running that exact Electron executable on a private Xvfb (without launching or contacting the signed-in Discord session) reproduced the exclusion:

- `[_KDE_NET_WM_WINDOW_TYPE_OVERRIDE, _NET_WM_WINDOW_TYPE_NORMAL]` (with or without `_NET_CLIENT_LIST_STACKING`): omitted (`sources: []`).
- `[_NET_WM_WINDOW_TYPE_NORMAL, _KDE_NET_WM_WINDOW_TYPE_OVERRIDE]`: listed with a nonblack thumbnail.
- `[_NET_WM_WINDOW_TYPE_NORMAL]`: listed with a nonblack thumbnail.
- `[_KDE_NET_WM_WINDOW_TYPE_OVERRIDE]` alone, `IconicState`, or absent legacy `WM_NAME`: omitted.

Re-running the installed `/usr/bin/Telegram` binary in a disposable, logged-out profile confirmed the end-to-end before-and-after behavior:

| Build | Mode | `_NET_WM_WINDOW_TYPE` | Electron 44.13.2 result |
| --- | --- | --- | --- |
| `0.23.7.1` (`7e21b52`) | Rules | `_KDE_NET_WM_WINDOW_TYPE_OVERRIDE, _NET_WM_WINDOW_TYPE_NORMAL` | `sources: []` (omitted) |
| `0.23.7.2` | Rules | `_NET_WM_WINDOW_TYPE_NORMAL, _KDE_NET_WM_WINDOW_TYPE_OVERRIDE` | Listed (`window:4194333:0`, `"Telegram"`, `black: false`, `empty: false`) |
| `0.23.7.2` | Adaptive | `_NET_WM_WINDOW_TYPE_NORMAL, _KDE_NET_WM_WINDOW_TYPE_OVERRIDE` | Listed (`window:4194333:0`, `"Telegram"`, `black: false`, `empty: false`) |

### Window-manager correction and non-reclassification

On initial management (`WindowManager::Manage`) and identity refreshes (`WindowManager::RefreshWindowIdentity`), `XConnection::ReadManagedWindowTypeName()` checks for the exact two-atom property `[_KDE_NET_WM_WINDOW_TYPE_OVERRIDE, _NET_WM_WINDOW_TYPE_NORMAL]`. Under a brief `XGrabServer` recheck (so a concurrent client update is never overwritten), it reorders that exact pair to `[_NET_WM_WINDOW_TYPE_NORMAL, _KDE_NET_WM_WINDOW_TYPE_OVERRIDE]`.

- Both atoms are preserved, so Qt/KDE frameless decoration semantics are retained.
- No application-specific hacks or process-name matching are used.
- `SelectInputFor` runs before identity reads in `Manage()` so late client property updates are observed reliably.
- Both `tests/test_windowclassification.cpp` (30/30 X11 checks) and `tests/test_native_capture_live.py` (Rules and Adaptive) verify that the following remain untouched and properly classified:
  - `[_NET_WM_WINDOW_TYPE_NORMAL, _KDE_NET_WM_WINDOW_TYPE_OVERRIDE]` (already normalized)
  - `[_KDE_NET_WM_WINDOW_TYPE_OVERRIDE, _NET_WM_WINDOW_TYPE_DIALOG]` (untouched, floating)
  - `[_KDE_NET_WM_WINDOW_TYPE_OVERRIDE, _NET_WM_WINDOW_TYPE_UTILITY]` (untouched, floating)
  - `[_KDE_NET_WM_WINDOW_TYPE_OVERRIDE, _NET_WM_WINDOW_TYPE_NOTIFICATION]` (untouched, notification)
  - `[_KDE_NET_WM_WINDOW_TYPE_OVERRIDE, _NET_WM_WINDOW_TYPE_DOCK]` and `[_NET_WM_WINDOW_TYPE_DOCK]` (untouched, unmanaged)
  - `[_KDE_NET_WM_WINDOW_TYPE_OVERRIDE]` alone (untouched)
  - 3-atom `[_KDE_NET_WM_WINDOW_TYPE_OVERRIDE, _NET_WM_WINDOW_TYPE_NORMAL, _NET_WM_WINDOW_TYPE_UTILITY]` (untouched, floating)
  - Override-redirect helper windows (unmanaged, untouched)

## Inactive workspace capture and off-screen parking investigation

Electron 44.13.2 keeps an ICCCM `NormalState` window in its source list after unmapping, but returns a black thumbnail. `XCompositeNameWindowPixmap` fails with `BadMatch` on an unmapped window; remapping allocates new storage, while a retained pre-unmap pixmap holds only the last stale frame.

To evaluate whether off-screen parking (`x = screen_width + offset`, kept mapped) can safely replace unmapping without compromising KohikoDE's lightweight architecture, an isolated single- and dual-output Xvfb investigation (`investigate_parking.py` plus the existing `parked.py` benchmark) tested all relevant X11 mechanisms and real applications (core X11, Mesa `llvmpipe` OpenGL `glxgears`, Zen Browser, real Telegram, and a disposable Electron 44.13.2 `BrowserWindow`).

### X11 protocol, focus, and input isolation results

| Mechanism tested | Observed result | Consequence for parking |
| --- | --- | --- |
| Unredirected vs redirected parked capture (core X11 & Zen Browser) | Core window repainted off-screen kept stale hash `b18075a53db0` when unredirected and updated to `8a96b56e48f1` when redirected. Zen Browser returned `black: true` when parked unredirected and `black: false` when parked with `XCompositeRedirectWindow(RedirectAutomatic)`. | Requires permanent WM-side XComposite redirection for every parked window (`1920×1080×4` = 8,294,400 bytes / 7.91 MiB per 1080p window), even with no active share. |
| Reparenting under an unmapped parent (`IsUnviewable`) | Both `XCompositeNameWindowPixmap` and `XSetInputFocus` returned `BadMatch`. | X11 has no intermediate state that is capturable by XComposite yet unfocusable. |
| Empty `ShapeInput` region + `WM_HINTS.input = False` | Pointer hit test landed on the visible destination window, but direct `XSetInputFocus(parked)` still succeeded (`direct_focus_acquired_parked: true`) and delivered `KeyPress` to the parked window. | Pointer isolation and ICCCM input hints cannot prevent keyboard focus acquisition. |
| Active `XGrabKeyboard` and `XGrabPointer` | Returned `GrabSuccess` on a parked `IsViewable` window vs `GrabNotViewable` on an unmapped window. | Any parked background app can actively hijack global keyboard and pointer input from the user's active workspace. |
| Reactive `HandleFocusIn` bounce-back (real Kohiko WM) | Against a managed `IsViewable` client covered by a fullscreen window, direct `XSetInputFocus(covered)` caused a spurious `FocusOut` on the active window and `FocusIn` on the covered client before Kohiko bounced focus back. Direct `XSetInputFocus(covered_child)` on a child subwindow caused `FocusOut` on the active window and **stayed** on the child subwindow, escaping the top-level check. | Reactive bounce-back cannot prevent focus-loss races, focus-change side effects in the active app, or child-subwindow focus stealing. |
| Passive `XGrabKey(AnyKey, AnyModifier)` on parked peer | Swallowed the keystroke (`ws2_got_key: false`, `peer_got_key: false`, `grabber_got_key: true`) while still causing active-window `FocusOut` and parked-window `FocusIn`. Does not block active `XGrabKeyboard`. | Drops user input instead of isolating it, and still disrupts focus. |
| `_NET_ACTIVE_WINDOW` | On an unmapped window, Kohiko cleanly switches to its workspace (`_NET_CURRENT_DESKTOP = 0`) and maps it. | Existing semantics preserve explicit activation without leaking focus onto hidden windows. |
| `WM_TAKE_FOCUS` | ICCCM cooperative message: a parked `IsViewable` client responds by calling `XSetInputFocus(self)`, triggering the same focus-steal and `FocusOut` disruption above. | Cannot be made safe on an `IsViewable` parked client without rewriting client behavior. |
| Multi-monitor coordinates & hotplug | On dual-output Xvfb (`screen` `1280x720+0+0`, `screen_1` `1280x720+1280+0`), naive `park_x = 1280 + 32 = 1312` overlaps Monitor 2. X11's signed 16-bit wire protocol (`int16`) rejects `x = 40000` (range `-32768..32767`). | Parking must track union output bounds across hotplug/rotation events without exceeding wire coordinate limits. |
| Fullscreen/maximized geometry & restoration | Normal geometry restored cleanly on core (`[40, 60, 640, 360]`), glxgears (`[40, 60, 640, 360]`), Telegram (`[40, 60, 800, 600]`), Electron (`[40, 60, 640, 400]`), and Zen (`[40, 60, 960, 640]`). Moving a fullscreen window off-screen delivered `ConfigureNotify` while retaining `_NET_WM_STATE_FULLSCREEN`. | Creates ambiguous fullscreen/maximized geometry semantics for apps that react to position changes or monitor lookup. |
| Notification & visibility semantics | Because parked windows remain `IsViewable`, apps report `visibility: "visible"` and keep running timers/repaints; authenticated notification suppression/routing semantics while parked remain unverified. | Breaks background throttling assumptions that desktop apps rely on when switching workspaces. |

### Real-application and software-GL measurements (Xvfb 1280×800, Mesa `llvmpipe`)

| Client | Mode | Reader | Electron source | App CPU (1 core) / RSS | Read FPS | p95 read ms | Distinct frames | Visibility / timers |
| --- | --- | --- | --- | ---: | ---: | ---: | ---: | --- |
| Core X11 (640×360) | visible | capture30 | nonblack | — | 30.0 | 2.69 | 90 | — |
| Core X11 (640×360) | unmapped | capture30 | black (`BadMatch`) | — | 0.0 | — | 0 | — |
| Core X11 (640×360) | parked | capture30 | nonblack | — | 30.0 | 2.67 | 90 | — |
| glxgears (640×360) | visible | capture30 | — | 135.33% / 98.0 MiB | 30.0 | 3.25 | 90 | — |
| glxgears (640×360) | unmapped | no-reader / capture30 | `BadMatch` | 181.66% / 98.0 MiB | 0.0 | — | 0 | — |
| glxgears (640×360) | parked | capture30 | — | 133.33% / 98.0 MiB | 30.0 | 4.65 | 90 | — |
| Zen Browser (960×640) | visible | no-reader / capture30 | nonblack | 75.33% → 49.67% / 1453.9 MiB | 30.0 | 7.78 | 90 | `visible`, `timer_delta: 45` |
| Zen Browser (960×640) | unmapped | no-reader / capture30 | black (`BadMatch`) | 39.33% → 42.00% / 1392.3 MiB | 0.0 | — | 0 | `hidden`, `timer_delta: 3–5` |
| Zen Browser (960×640) | parked | no-reader / capture30 | black unred. / nonblack red. | 54.33% → 52.33% / 1393.0 MiB | 30.0 | 9.98 | 90 | `visible`, `timer_delta: 44–45` |
| Telegram (800×600, idle) | visible | no-reader / capture30 | nonblack | 10.33% → 0.33% / 399.0 MiB | 30.0 | 6.23 | 1 | geometry restored |
| Telegram (800×600, idle) | unmapped | capture30 | black (`BadMatch`) | 0.00% / 394.8 MiB | 0.0 | — | 0 | — |
| Telegram (800×600, idle) | parked | capture30 | nonblack | 0.00% / 394.6 MiB | 30.0 | 5.34 | 1 | geometry restored |
| Electron 44.13.2 app (640×400) | visible | capture30 | nonblack | 10.67% / 461.8 MiB | 30.0 | 2.02 | 9 | `visible`, `raf_delta: 375`, `timer: 93` |
| Electron 44.13.2 app (640×400) | unmapped | capture30 | black (`BadMatch`) | 10.33% / 462.7 MiB | 0.0 | — | 0 | `visible` (`--disable-gpu`), `raf_delta: 375` |
| Electron 44.13.2 app (640×400) | parked | capture30 | nonblack | 10.33% / 463.5 MiB | 30.0 | 1.42 | 9 | `visible`, `raf_delta: 375`, `timer: 93` |

Note: Xvfb uses software Mesa `llvmpipe` (not physical AMD Vega 8 hardware acceleration). Resident memory sums across process trees may count shared pages more than once. In direct X11 capture, the WM receives no standard session signal identifying which specific window Discord is capturing, so parking would either require keeping *every* inactive workspace window permanently mapped and redirected (imposing continuous CPU, RAM, VRAM, and background-timer cost regardless of whether a share is active) or introducing a custom non-standard capture-session protocol.

**Decision:** `0.23.7.2` retains KohikoDE's existing workspace unmapping architecture. Live capture of windows on inactive workspaces remains an unresolved X11 architectural limitation. For single-window sharing, keep the captured window on a displayed workspace (occluded or unfocused windows on a displayed workspace continue updating live).

## Native workspace sharing feasibility

Running the matched Discord Electron 44.13.2 runtime calling `desktopCapturer.getSources({ types: ['screen', 'window'] })` against KohikoDE with `workspace.count=4` and `_NET_DESKTOP_NAMES` populated produced:

| Output topology | `xrandr` connected outputs | EWMH desktops | Electron `screen` sources returned |
| --- | --- | --- | --- |
| Single output | `screen connected 1280x1024+0+0` | 4 (`_NET_DESKTOP_NAMES` set) | 1 (`screen:419:0`, `"Entire screen"`) |
| Dual output | `screen connected 1280x720+0+0`, `screen_1 connected 1280x720+1280+0` | 4 (`_NET_DESKTOP_NAMES` set) | 2 (`screen:419:0` `"Screen 1"`, `screen:420:0` `"Screen 2"`) |

Attribution across all five layers:

1. **Electron `desktopCapturer` API:** Supports only `types: ['screen', 'window']`. There is no `'workspace'` source type.
2. **Chromium / WebRTC `ScreenCapturerX11`:** Enumerates physical outputs via `XRRGetMonitors` and reads the root framebuffer via `XShmGetImage` / `XGetImage`. It ignores `_NET_NUMBER_OF_DESKTOPS` and `_NET_DESKTOP_NAMES`.
3. **XRandR:** Models CRTCs and physical/virtual outputs only, not logical WM workspaces.
4. **X11 workspace semantics:** X11 has a single shared root window framebuffer; inactive workspaces have no separate drawable or backing store.
5. **KohikoDE & portal status:** KohikoDE is a non-compositing X11 WM. Under the project constraints (no Kohiko Share relay, no proxy windows, no fake monitors, no patching Discord/Electron, no Wayland migration, no heavyweight capture subsystem), native individual-workspace sources cannot be exposed in Discord's X11 picker. Additionally, the installed `/usr/share/xdg-desktop-portal/portals/gtk.portal` lacks `org.freedesktop.impl.portal.ScreenCast`, and the `ScreenCast` specification itself defines only monitor, window, and virtual-output source types (no workspace type).

Direct X11 monitor capture can also include the lock screen. End any direct monitor capture before locking.

## Performance comparison: 0.23.7.1 vs 0.23.7.2

Measured serially on private Xvfb servers (`-crtcs 1@<res>` matching framebuffer dimensions) with no live desktop load:

### WM startup and idle overhead (1920×1080, 4 workspaces, 5 s idle)

| Release | Mode | Startup (ms) | Idle CPU ticks (5 s) | RSS (KiB) | Threads | Open FDs |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| `0.23.7.1` | Rules | 102.43 | 0 | 32,672 | 2 | 9 |
| `0.23.7.2` | Rules | 94.36 | 0 | 32,512 | 2 | 9 |
| `0.23.7.1` | Adaptive | 96.85 | 0 | 32,728 | 2 | 9 |
| `0.23.7.2` | Adaptive | 114.30 | 0 | 32,876 | 2 | 9 |

### Native X11 capture readback (Rules mode, fullscreen fixture)

| Release | Resolution | Target FPS | Observed FPS | Frame p95 (ms) | Fixture CPU / RSS | Xvfb CPU / RSS | WM CPU / RSS |
| --- | --- | ---: | ---: | ---: | --- | --- | --- |
| `0.23.7.1` | 1280×720 | 30 | 30.00 | 40.00 | 23.0% / 39.6 MiB | 13.7% / 59.5 MiB | 0.25% / 32.1 MiB |
| `0.23.7.2` | 1280×720 | 30 | 30.00 | 41.15 | 23.0% / 26.0 MiB | 13.7% / 59.4 MiB | 0.00% / 32.1 MiB |
| `0.23.7.1` | 1280×720 | 60 | 60.00 | 21.94 | 37.7% / 33.1 MiB | 24.7% / 59.4 MiB | 0.00% / 32.0 MiB |
| `0.23.7.2` | 1280×720 | 60 | 60.00 | 22.23 | 38.0% / 29.5 MiB | 24.7% / 59.5 MiB | 0.00% / 31.8 MiB |
| `0.23.7.1` | 1920×1080 | 30 | 30.00 | 46.05 | 58.7% / 46.1 MiB | 40.0% / 76.8 MiB | 0.00% / 31.9 MiB |
| `0.23.7.2` | 1920×1080 | 30 | 30.00 | 44.11 | 60.2% / 30.4 MiB | 39.7% / 75.3 MiB | 0.00% / 31.8 MiB |
| `0.23.7.1` | 1920×1080 | 60 | 45.08 | 29.53 | 88.7% / 38.3 MiB | 59.0% / 74.8 MiB | 0.00% / 32.0 MiB |
| `0.23.7.2` | 1920×1080 | 60 | 46.40 | 29.78 | 88.8% / 46.3 MiB | 57.6% / 76.0 MiB | 0.00% / 32.2 MiB |

No measurable regression was introduced by `ReadManagedWindowTypeName()`.

## Stage 7.2 status summary

| Item | Status |
| --- | --- |
| `_NET_WM_WINDOW_TYPE` pair reordering (`ReadManagedWindowTypeName`) | **Implemented** |
| Non-reclassification coverage (dialogs, utilities, notifications, docks, 3-atom lists, override-redirect) | **Automated tests passed** (`test_windowclassification` 30/30, `test_native_capture_live.sh` Rules & Adaptive) |
| Regression suite (`make test`), CTest (64/64), ASan/UBSan (9/9 + updated `PanelLive` rerun), version consistency (7/7), mocked installer (27/27), staged Make/CMake manifests | **Automated tests passed** |
| Telegram enumeration with matched Discord Electron 44.13.2 runtime & real `/usr/bin/Telegram` | **Isolated environment verified** (`0.23.7.1`: omitted; `0.23.7.2`: listed nonblack in Rules & Adaptive) |
| Off-screen parking focus/grab/redirect/multi-monitor/real-app investigation | **Isolated environment verified** (parking rejected; unmapping retained) |
| Native workspace sharing feasibility (1- and 2-output Electron probes + 5-layer attribution) | **Isolated environment verified** (not feasible under constraints) |
| Signed-in Discord picker source availability & thumbnail check on `0.23.7.2` | **Awaiting user verification** (not yet **Physical Discord verified**) |
| Live video received by a second Discord participant (including workspace switch & return) | **Awaiting user verification** |
| Live capture of unmapped inactive-workspace windows | **Unresolved technical limitation** (X11/XComposite & focus/grab semantics) |
| Native per-workspace entries in Discord's X11 screen picker | **Unresolved technical limitation** (Electron/WebRTC/XRandR/X11 semantics & constraints) |
| Hardware-accelerated GPU capture/throttling (AMD Vega 8) | **Awaiting user verification** (isolated tests ran on Mesa `llvmpipe`) |

## Manual physical verification procedure

The user's installed desktop remains on `0.23.7.1` until you explicitly install/start `0.23.7.2`. With Telegram visible beside Discord and a fresh Applications picker open, run these read-only diagnostics from a terminal on `:0` (window captions are redacted):

```sh
kohiko --version
xprop -root _NET_CURRENT_DESKTOP _NET_CLIENT_LIST _NET_CLIENT_LIST_STACKING
xprop -root _NET_CLIENT_LIST | grep -oE '0x[0-9a-fA-F]+' | while read -r window; do
    case "$(xprop -id "$window" WM_CLASS)" in
        *[Tt]elegram*|*[Dd]iscord*|*[Zz]en*)
            printf '\nXID %s\n' "$window"
            xprop -id "$window" WM_STATE WM_CLASS WM_NAME _NET_WM_NAME \
                _NET_WM_WINDOW_TYPE _NET_WM_STATE _NET_WM_DESKTOP |
                sed -E 's/^((WM_NAME|_NET_WM_NAME)\([^)]*\) = ).+/\1[redacted]/'
            xwininfo -id "$window" -tree | sed -nE \
                's/^(xwininfo: Window id: 0x[0-9a-fA-F]+).*/\1/p; s/^( +((Root|Parent) window id:) 0x[0-9a-fA-F]+).*/\1/p; /child(ren)?:?$/p'
            xwininfo -id "$window" | sed -nE \
                '/(Absolute upper-left|Width:|Height:|Depth:|Visual:|Map State:|Override Redirect State:)/p'
            ;;
    esac
done
```

Verify each item separately after switching to `0.23.7.2`:

1. **Picker source availability:** Open a fresh Discord Applications picker with Telegram visible on the active workspace. Confirm Telegram appears and its `_NET_WM_WINDOW_TYPE` starts with `_NET_WM_WINDOW_TYPE_NORMAL` while retaining `_KDE_NET_WM_WINDOW_TYPE_OVERRIDE`.
2. **Thumbnail rendering:** Confirm Telegram's preview thumbnail is populated (nonblack) and that Telegram decorations/behavior remain normal. Check Zen Browser both when visible on the active workspace and when on an inactive workspace (expected black when unmapped).
3. **Live video received by another participant:** In a consenting test call, share a visible window displaying synthetic changing content (e.g., a counter). Have the second participant confirm live updates while the window loses focus, becomes occluded, resizes, and closes.
4. **Behavior after switching workspaces:** Switch away from the shared window's workspace while the second participant observes. Record whether the stream freezes, turns black, or stops (live updates from unmapped workspaces remain unsupported).
5. **Behavior after returning to the original workspace:** Switch back to the shared window's workspace and record whether live video resumes or requires restarting the share.
6. **Whole-screen tab:** Verify the Screens tab exposes your monitor(s) cleanly and stop any direct monitor share before testing the lock screen. Record the Discord version, Kohiko mode (Rules/Adaptive), and whether an X11 or portal picker appeared.
