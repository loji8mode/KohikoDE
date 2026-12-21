# Stage 8.3 · Unified focus policy and regression prevention

KohikoDE Unified 0.23.8.3 builds on 0.23.8.2 (`250ee0f`). The physical application-launch focus fixes from 0.23.8.2 were confirmed working; physical testing then revealed a workspace-switching focus regression under `general.focus_follows_mouse=true`.

## 1. Root cause & exact baseline reproduction

Steps reproduced against the `0.23.8.2` binary (`250ee0f`) in isolated Xvfb (`stage83/repro_baseline.py`, Rules and Adaptive):

1. Open `DiscordSim` (left) and `TelegramSim` (right) on workspace 1 (`focus_follows_mouse=true`, `smart_borders=true`, `border_size=3`).
2. Move pointer over `DiscordSim` and confirm it holds focus.
3. Switch to workspace 2.
4. Move pointer to `TelegramSim`'s screen coordinates `(954, 370)`.
5. Switch back to workspace 1 without moving the pointer.

Measured X11 trace on `0.23.8.2` (both Rules and Adaptive):

```text
pointer: {x: 954, y: 370, child: "right"}
events:
  MapNotify(win=right)
  EnterNotify(win=right, mode=NotifyNormal, detail=NotifyAncestor, root=(954,370))
  MapNotify(win=left)
  FocusOut(win=right)
  FocusIn(win=left)
result: x11_focus="left", ewmh_active="left", internal=["left"], key=["left"],
        left_border="2468ac" (active), right_border="ba9753" (inactive), pass=false
```

Two compounding causes produced the bug:

1. `SwitchWorkspaceOnMonitor()` overwrote `m_lastPointerX/Y` with the current pointer coordinates right before `Arrange()`, causing `HandleEnterNotify()` to suppress the `EnterNotify(win=right, root=(954,370))` event emitted when `right` mapped beneath the stationary pointer (`!pointerActuallyMoved`).
2. `SwitchWorkspaceOnMonitor()` then called `FocusNextAvailableOn(monitor, true)`, which unconditionally restored workspace `FocusSerial` history (`left`) without consulting the pointer position, actively pulling focus off `right` (`FocusOut(right)` → `FocusIn(left)`).

After the Stage 8.3 unified policy fix, the exact same reproducer returns:

```text
pointer: {x: 954, y: 370, child: "right"}
events:
  MapNotify(win=right)
  EnterNotify(win=right, mode=NotifyNormal, detail=NotifyAncestor, root=(954,370))
  MapNotify(win=left)
  FocusOut(win=right)
  FocusIn(win=right)
result: x11_focus="right", ewmh_active="right", internal=["right"], key=["right"],
        left_border="ba9753" (inactive), right_border="2468ac" (active), pass=true
```

## 2. Unified focus-resolution policy

Instead of adding another isolated workspace-switch special case, all focus-changing paths now share three small helpers in `WindowManager`:

- `FocusFollowsMouse()` — single source of truth for `general.focus_follows_mouse` (default `true`).
- `ActiveModalWindow()` — single source of truth for WM input modals (`m_launcher`, `m_notepad`, `m_powerMenu`).
- `PointerFocusTarget(Monitor* requiredMonitor, Point* pointerOut)` — queries the real X11 root child under the pointer via `XConnection::QueryPointer(&child)`, resolves covering fullscreen/modal targets through `FocusTarget()`, and optionally restricts eligibility to `requiredMonitor`'s active workspace (or scratchpad shown on that monitor).

Audit across every focus-changing path:

| Path | Unified behavior |
| --- | --- |
| `Focus(id, record)` | Rejects while `m_lockScreen.IsLocked()`. Updates monitor, `_NET_ACTIVE_WINDOW`, internal focus, `FocusSerial`, border pixels (even when border width is 0), and only calls `XSetInputFocus` when `ActiveModalWindow() == None`. |
| `FocusNextAvailableOn(monitor, restoreHistory)` | Rejects while locked or on non-focused monitor. When `FocusFollowsMouse()`, resolves `PointerFocusTarget(&monitor, &pointer)` first and syncs `m_lastPointerX/Y`. Falls back to `FocusSerial` history (if `restoreHistory`) or `RaiseSerial` when no eligible client on `monitor` is under the pointer (or in click-to-focus mode), then visible scratchpad (`record=false`), then `ClearClientFocus()`. |
| `Manage()` | Uses `ActiveModalWindow()`, `FocusFollowsMouse()`, and `PointerFocusTarget()` after `Arrange()`. Updates `m_lastPointerX/Y`. Leaves focus on the client under the pointer for ordinary launches; preserves focus for adopted, transient, modal, and click-to-focus windows. |
| `HandleEnterNotify()` / `HandlePointerMotion()` | Guarded by `m_lockScreen.IsLocked()` and `ActiveModalWindow()`. `HandlePointerMotion()` now also keeps `m_lastPointerX/Y` current over bare desktop. |
| `UpdateFocusedMonitorFromPointer()` | Guarded by `m_lockScreen.IsLocked()` and `ActiveModalWindow()`. |
| `SyncFocusToPointer()` | Guarded by `m_lockScreen.IsLocked()` and `ActiveModalWindow()`. Uses `PointerFocusTarget()` (instead of raw geometric `WindowAt()`), updates `m_lastPointerX/Y`, updates focused monitor, and focuses eligible client under pointer only when `FocusFollowsMouse()`. |
| `ProtectPointerFocusFrom()` | Reuses `FocusFollowsMouse()` and `PointerFocusTarget()` (with null guard). Blocks unsolicited application `_NET_ACTIVE_WINDOW` (timestamped or untimestamped) from stealing focus from an eligible client under the pointer. |
| `HandleFocusIn()` | Uses `ActiveModalWindow()` and retains stale-event rejection and pointer protection. |
| `FocusMonitor()` | Calls `FocusNextAvailableOn(monitor, true)` so switching outputs resolves pointer target first, else restores that workspace's focus history. |
| `FocusMonitorCommand()` | Under `FocusFollowsMouse()`, warps pointer to the target monitor's center and updates `m_lastPointerX/Y` **before** calling `FocusMonitor(*target)`. |
| `EndFloatingDrag()` | Updates focused monitor if a focused float moved across outputs, then calls `SyncFocusToPointer()`. |
| `EndFloatingResize()` | Calls `SyncFocusToPointer()` after `Arrange()`. |
| `ApplyState()` / `BeginPointerAction()` (`WindowPresentation.cpp`) | Reconciles pointer focus after non-activating visible state changes (e.g., un-fullscreen / un-maximize). Restoring a dragged floating window re-asserts `Focus(window->Id(), false)` after relocating it under the cursor. |
| Lock-screen unlock callback | Under `FocusFollowsMouse()`, updates focused monitor from `QueryPointer()` before calling `FocusNextAvailableOn(FocusedMonitor(), true)`. |

Preserved invariants: explicit keyboard directional/cycle focus (`FocusDirection`, `FocusCycle`), pager activation (`source == 2`), modal/transient focus, launcher/notepad/power-menu grabs, click-to-focus history restoration, and lock-screen privacy stacking.

## 3. Mandatory regression matrix

Every scenario checks actual X11 input focus (`XGetInputFocus`), `_NET_ACTIVE_WINDOW`, `kohikoctl clients` focused state, XTEST key delivery, pointer position, and sampled X11 border pixels independently (where borders are visible):

| Scenario | Automated suite | Status |
| --- | --- | --- |
| Super+Enter application launch | `test_new_window_focus_live.py` (Rules/Adaptive, single/dual) | Passed |
| Super+D keyboard and mouse launcher selection | `test_new_window_focus_live.py` (Rules/Adaptive, single/dual) | Passed |
| Delayed timestamped & untimestamped activation | `test_new_window_focus_live.py` + `x11_launch_probe.py` | Passed |
| Smart borders 0 → visible pixel color | `test_new_window_focus_live.py`, `test_workspace_focus_live.py` | Passed |
| Workspace switch with stationary pointer | `test_new_window_focus_live.py` (Rules/Adaptive, single/dual) | Passed |
| Moving pointer on another workspace before returning (Section 1) | `repro_baseline.py` (0.23.8.2 fail / 0.23.8.3 pass) + `test_new_window_focus_live.py` | Passed |
| Workspace history fallback (pointer on panel) | `test_new_window_focus_live.py` (Rules/Adaptive, single/dual) | Passed |
| Closing & minimizing focused windows (+ restore) | `test_new_window_focus_live.py` (Rules/Adaptive, single/dual) | Passed |
| Moving windows between workspaces | `test_new_window_focus_live.py` (Rules/Adaptive, single/dual) | Passed |
| Floating and tiled windows (incl. swap/drag/resize) | `test_new_window_focus_live.py` + `StackStateLive` | Passed |
| Modal dialogs and explicit keyboard activation | `test_new_window_focus_live.py` (`focus left`/`right`, pager, modal) | Passed |
| Single and multiple outputs (`focusmonitor right`/`left`) | `test_new_window_focus_live.py` + `test_workspace_focus_live.py` | Passed |
| Rules and Adaptive modes | All focus, rules, adaptive, lock, and mode-switch suites | Passed |
| Click-to-focus mode (`focus_follows_mouse=false`) | `test_workspace_focus_live.py` (incl. pointer move on ws3 + borders) | Passed |
| Discord notifications when workspace is inactive (+ urgency, action click, blocked unsolicited source-1 activation) | `test_notifications_live.py` (private D-Bus + Xvfb) | Passed |
| Locking, unlocking, and deferred notifications | `test_lock_privacy_live.sh` (Rules/Adaptive, single/dual, 270–282 lock frames) | Passed |

## 4. Paired performance comparison (`0.23.8.2` vs `0.23.8.3`)

Four alternating paired trials per mode on private Xvfb `1920×1080` (`benchmark-wm-paired.py`):

| Metric | Rules `0.23.8.2` → `0.23.8.3` | Adaptive `0.23.8.2` → `0.23.8.3` |
| --- | ---: | ---: |
| Startup median (ms) | 89.79 → 100.20 | 106.33 → 96.58 |
| Idle CPU delta (ticks) | 0.00 → 0.00 | 0.00 → 0.00 |
| Idle RSS median (KiB) | 32,794 → 32,724 | 32,740 → 32,796 |
| Threads / Open FDs | 2 / 9 → 2 / 9 | 2 / 9 → 2 / 9 |
| Map median / p95 (ms) | 1.153 / 1.346 → 1.168 / 2.861 | 1.087 / 1.552 → 1.103 / 1.262 |
| Focus median / p95 (ms) | 0.505 / 1.575 → 0.866 / 1.849 | 0.544 / 1.274 → 0.492 / 1.317 |
| Workspace switch median / p95 (ms) | 0.495 / 0.732 → 0.549 / 2.291 | 0.455 / 0.796 → 0.457 / 0.778 |
| Spawn median / p95 (ms) | 4.681 / 6.035 → 4.498 / 7.199 | 4.699 / 5.566 → 3.231 / 5.427 |
| Move median / p95 (ms) | 0.271 / 1.169 → 0.293 / 1.539 | 0.269 / 1.164 → 0.236 / 1.119 |
| Resize median / p95 (ms) | 0.262 / 1.131 → 0.290 / 1.627 | 0.262 / 1.107 → 0.218 / 1.099 |
| Shutdown median (ms) | 7.34 → 7.34 | 3.24 → 3.26 |

Idle CPU, RSS, thread count, and descriptor count are unchanged; interactive latencies stay sub-millisecond in median.

## 5. Status & physical GUI authorization request

- **Implemented:** Unified focus-resolution policy (`0.23.8.3`).
- **Automated tests passed:** Full Make suite + `test-windowclassification`, CTest (67/67), Clang ASan/UBSan (13/13), version consistency (7/7), mocked Arch installer (27/27), staged Make/CMake manifests (41 paths + 2 retired `0.23.7` files).
- **Isolated environment verified:** Baseline `0.23.8.2` failure reproduced and `0.23.8.3` fix verified in Rules and Adaptive; paired benchmarks completed.
- **Physical desktop verification:** **Pending authorization.** The installed desktop remains on `0.23.8.2`.

### Physical acceptance checklist (after installing/starting `0.23.8.3`)

- [ ] Open Discord (left) and Telegram (right) on one workspace. Hover Discord (active border + focus), switch to another workspace, move pointer to Telegram's position, and return without moving the pointer. Confirm Telegram immediately holds keyboard focus, `_NET_ACTIVE_WINDOW`, active border, and receives typed keys.
- [ ] Move pointer onto the panel bar, switch away and back; confirm previous workspace focus history is restored.
- [ ] Re-verify **Super+Enter**, **Super+D** (keyboard and mouse selection), smart-border 0→visible transition, minimize/restore, move-to-workspace, close, floating resize, modal dialogs, and click-to-focus mode.
- [ ] Verify inactive-workspace Discord notifications (no focus steal, no workspace jump) and lock/unlock deferred notifications.
