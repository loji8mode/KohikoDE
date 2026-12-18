# KohikoDE Unified 0.23.2 · Stage 2 technical report

18 December 2026

## Scope

This release fixes the reproduced stacking and activation failures, adds reversible maximization and remembers manual floating sizes in both modes. Adaptive can learn each placement decision separately. There is one WM, one event loop and one layout engine. Stage 3 has not started.

The requested project path was absent at the start of this work. An independent clone of the existing Unified checkout at `~/KohikoDE-Unified` restored its Git history through 0.23.1 (`5b826b6`) at `/home/nelyvant/Documents/Codex/new/KohikoDE-Unified`. The original checkout, production installation, user profile, system packages and historical archives were left in place.

## Evidence and causes

The reproducer was committed first in `c3ba2fd`. On the 0.23.1 WM under Xvfb, a 240×180 floating client opened above a 900×700 client. After clicking the exposed part of the larger client and switching from workspace 1 to 2 and back, XQueryTree showed the smaller XID 4194305 below 4194304. X input focus and the root active-window property both pointed at the obscured smaller client.

The layout pass raised windows using a history that changed with focus. Workspace fallback chose the first visible entry from an unordered collection. Pointer selection could prefer a focused float or a BSP leaf independently of the X stack. The same fallback and focused-float logic appeared in the historical Rules 0.22.1 source inspected read-only. This comparison does not date the original regression.

A second test requested both maximized axes on the left of two tiles. Its 945×1034 slot remained unchanged and the right tile retained focus. State handling only implemented fullscreen, and replacing the state property could lose unrelated flags. There was no shared maximized geometry or covered-window input policy. These tests reproduce WM defects independently of the earlier Xorg installation incident. They cannot reconstruct every application event on the physical desktop.

An additional test caught an indirect activation path during development. A hidden tile could request activation and redirect focus to the maximized parent beneath its modal dialog. The focus resolver now checks the covering owner's modal descendants as well. The test waits for a later X property notification before checking focus.

## Implementation

- **Stack and focus.** `WindowStack.cpp` builds one bottom-to-top order for visible clients. Overlapping ordinary floats place the smaller footprint above the larger. Equal areas use activation history and a stable XID tie-breaker. Parent depth, modal state, above and fullscreen have explicit priorities. The overlap graph costs O(n²) within a floating group. It runs on relevant events and reuses the previous order to suppress redundant X restacks.
- **Input and lifecycle.** `WindowManager.cpp`, `MouseManager.cpp`, `WindowRepository.cpp` and `XConnection.cpp` coordinate actual X focus, `_NET_ACTIVE_WINDOW`, the focused client and tree focus. Root grabs use the event child, with stack-based hit testing as fallback. Blocked presses are discarded. Unmanage clears animation, drag and transient references. Closing or iconifying a client selects a visible successor.
- **Presentation.** `WindowPresentation.cpp`, `ManagedWindow`, `XAtoms`, the command dispatcher and BSP layout support initial state, add, remove, toggle and property changes. The two [EWMH maximization atoms](https://specifications.freedesktop.org/wm/latest/ar01s05.html) apply to the work area independently. Fullscreen uses the monitor rectangle. Restore reuses the floating rectangle or BSP position. Iconified leaves keep their place while layout collapses the hidden branch. Super+drag restores the selected expanded client before moving or resizing.
- **Manual sizes.** `WindowPreferences.cpp`, `WindowPlacement.cpp` and `SessionStore.cpp` separate the restore rectangle, lasting size and temporary display geometry. A completed Super+right-button resize that changes size records the chosen width and height. Reopen respects normal hints, available space, explicit rules and surviving session state. Keys use class or instance fallback, instance, role, window type and transient status. Two clients with identical metadata share a preference. Clients without a usable key cannot be matched safely.
- **Adaptive placement.** `PlacementStrategy.cpp` and `PlacementHabitStore.cpp` keep rules independent. Workspace, output, floating mode, dimensions, floating axes and relative tiled axes have separate evidence. The latest deliberate choice per live window and field counts once. At most 12 samples per field carry weights 1, 0.8, 0.64 and so on. A prediction needs three matching observations and 70% weighted agreement. Contradictions weaken it, and later choices displace older ones. Each new observation ages earlier choices. A manual size takes effect immediately in both modes. Rules does not train Adaptive.
- **Placement context.** Explicit rules, session priority and parent placement are resolved before predictions. Monitor selection requires an available named output and an undecided destination. The tile policy scores existing slots and swaps at most one suitable peer, respecting size minima and directional rules. Restoring, layout, automatic moves, application geometry requests and display changes do not teach a positive preference. There is no background training process.
- **Storage and control.** The atomic file `$XDG_DATA_HOME/kohiko/window_preferences` defaults to `~/.local/share/kohiko/window_preferences`. It supports 512 identities and rejects unknown formats. Compatible `placement_habits` data remains separate, including the v1 backup path and v2 class fallback. Scoped resets mask older predictions. Use `kohikoctl clients` to find a preferenceKey and `kohikoctl preferences list` to inspect choices, confidence and sample counts. The [README](../README.md#remembered-sizes-and-placement) covers set, delete, reset and reset-size.

## Validation

See [TESTING.md](../TESTING.md) for the isolated environment and command lines. Both build systems register the new tests.

| Check | Result |
| --- | --- |
| Optimized Make | Full suite passed. Focused reruns covered the final WM and modal regression. |
| CMake and CTest | 49 of 49 cases passed with a private outer Xvfb. |
| Real X11 window tests | 183 checks before WM restart and 86 after. The tests read XQueryTree, pixels, actual focus, properties, IPC, input events and geometry. |
| Placement | 161 checks including old data migration, uncertainty, conflicting choices, changing habits, XID reuse, role and type separation, independent fields and resets. |
| Clang ASan and UBSan | All 161 placement and 269 X11 checks passed with the instrumented WM and unit target. LeakSanitizer was inconclusive because the environment blocked its ptrace helper. |
| Installation | 24 mocked installer checks passed. The helper, uninstaller and transaction tests match 0.23.1 byte for byte. Make and CMake staged the same 37 paths and reported 0.23.2. |

The first CTest pass encountered an occupied display number before the audio test could start. The harness now skips occupied displays and checks the server before launching clients. The Make wallpaper subcase without a display ran under CTest. A monitor subcase requiring an output named `default` skipped.

## Idle observations and limits

The optimized WM ran alone with four workspaces and no clients on a 1920×1080 Xvfb. After two seconds to settle, each five-second sample recorded one thread and zero additional process CPU ticks at 100 ticks per second.

| WM | Rules RSS | Adaptive RSS |
| --- | ---: | ---: |
| Historical Stage 1 · 0.23.0 | 21,540 KiB | 21,688 KiB |
| Same-session baseline · 0.23.1 | 21,560 KiB | 21,792 KiB |
| Stage 2 · 0.23.2 | 21,808 KiB | 21,664 KiB |

The differences from 0.23.1 were +248 KiB in Rules and −128 KiB in Adaptive. These single samples vary between runs. They cannot establish long-term memory behavior or GPU performance.

The size recorder intentionally accepts completed WM resize gestures. An application-issued ConfigureRequest cannot reliably distinguish an in-app drag from an automatic resize. The store therefore ignores both. The direct preference survives a WM process restart on disk. Actual logout, reboot, real keyboard and pointer delivery, multi-output placement, display hotplug, GPU behavior and performance on the Ryzen 3 3200G remain physical checks. The user confirmed graphical input after reboot with 0.23.1 only.

## Safe deployment and rollback

Keep the working desktop on its current version during validation. On a separate Arch test installation with recovery-console access, run the following commands as an ordinary user from the source directory. Stop on a failed preflight. Handle missing or inconsistent system dependencies separately.

```sh
set -e
scripts/install-arch.sh --check
make -j3 all
./kohiko --version
stage=$(mktemp -d)
make DESTDIR="$stage" install
find "$stage" -type f -printf '/%P\n' | sort
```

1. Compare the full manifest with the target, including absolute XDG, service and X session paths. Save the prior 0.23.1 installation, each overwritten file with its permissions and a list of previously absent paths. Back up the Kohiko config and data directories, including `placement_habits`, `window_preferences` if present, and session state. Preserve any custom XDG or Kohiko path overrides.
2. On the test target only, log out of the existing graphical session before deployment. Use `sudo make install` from the verified build for an unmanaged installation. Respect package ownership. Start one KohikoDE session through the usual login method. Never run a second WM on the active desktop. The Arch helper's normal setup has additional profile and Bluetooth effects described in the [README](../README.md#deployment).
3. For rollback, exit the test session, restore the saved 0.23.1 installation and permissions, remove only paths recorded as newly introduced, and restore the matching config and state snapshots. Verify the version before logging back in. Uninstall alone cannot restore overwritten files. No system package change, dependency override or pin is part of rollback.

## Physical verification checklist

- Verify keyboard, pointer and VT recovery at graphical login and after a reboot on the test target.
- In each mode, overlap three floats, activate the exposed large one, switch workspaces and return. Check equal-size activation and repeated live mode changes.
- Maximize a tile and a float. Check typing, clicks, Super+drag, resize, shortcuts, transfer, modal dialogs, fullscreen, restore, iconify and close. Compare `kohikoctl activewindow`, `xprop -root _NET_ACTIVE_WINDOW` and `xdotool getwindowfocus`.
- Resize using Super+right-button. Reopen the same role and a second role after logout. Test a smaller output, hotplug and output transfer. Confirm temporary geometry leaves the saved dimensions intact.
- Inspect `kohikoctl preferences list` after deliberate and automatic placement. Test manual rule priority and an application size reset on the disposable profile. Verify the rollback before wider deployment.
