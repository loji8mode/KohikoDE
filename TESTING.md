# Validation record · 1.0.0 · 2026-12-21

## Reproduce

Use Arch Linux with the full dependencies listed in README.md, plus Xvfb, xvfb-run, xauth, XTEST, xdotool, xprop, xwininfo, Python with python-xlib and Pillow, D-Bus and GObject bindings, dbus-daemon, dbus-run-session, shared-mime-info, xdg-utils, PipeWire, pipewire-pulse, WirePlumber and pactl. Run from the source root. Use a disposable test account, no live display and isolated profile directories. Keep the suites serial since several tests assign their own Xvfb display numbers and temporary paths.

```sh
make -j3 all
cmake -S . -B build-cmake -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS_DEBUG=-O0
cmake --build build-cmake -j3
(
    set -eu
    sandbox=$(mktemp -d /tmp/k3.XXXXXX)
    export TMPDIR="$sandbox" DESTDIR="$sandbox/stage"
    trap 'rm -rf "$sandbox"' EXIT
    unset DISPLAY WAYLAND_DISPLAY XAUTHORITY KOHIKO_CONFIG_PATH KOHIKO_STATE_DIR XDG_SESSION_ID
    export KOHIKO_NO_AUTO_VOLUMES=1 DBUS_SYSTEM_BUS_ADDRESS="unix:path=$sandbox/no-bus"
    export HOME="$sandbox/home" XDG_RUNTIME_DIR="$sandbox/run"
    export XDG_CONFIG_HOME="$HOME/.config" XDG_CONFIG_DIRS="$sandbox/empty"
    export XDG_CACHE_HOME="$HOME/.cache" XDG_DATA_HOME="$HOME/.local/share" XDG_STATE_HOME="$HOME/.local/state"
    export DBUS_SESSION_BUS_ADDRESS="unix:path=$sandbox/no-bus"
    mkdir -m 700 "$HOME" "$XDG_RUNTIME_DIR"
    make -j3 test
    xvfb-run -a ctest --test-dir build-cmake --output-on-failure --timeout 120
)
```

The Make recipe starts individual Xvfb instances for live tests. CTest also uses an outer Xvfb for standalone X clients. For a focused run after Make has built the helpers, use `sh tests/test_mode_switch_live.sh`, `sh tests/test_adaptive_live.sh`, `sh tests/test_window_rules_live.sh`, `sh tests/test_native_startup_live.sh` or `make clipboard-test` in the same isolated environment. Inspect logs for skips even on success. Never point a live test at an existing graphical login.

## Stage 9 · 1.0.0

Version 1.0.0 runs the complete Stage 8.3 Make, CTest, Clang ASan/UBSan, version-consistency, mocked Arch installer, and paired benchmark suites, plus staged Make/CMake parity checks under both `PREFIX=/usr/local` and `PREFIX=/usr LIBEXECDIR=/usr/lib/kohiko`, `/usr/local` → `/usr` wallpaper migration verification, `makepkg` build verification, and disposable-root `fakeroot pacman` install, integrity (`-Qk`), upgrade, and removal checks. See the [Stage 9 report](docs/STAGE-9.md).

## Stage 8.3 · 0.23.8.3

`sh tests/test_workspace_focus_live.sh` exercises both click-to-focus (`test_workspace_focus_live.py`) and focus-follows-mouse (`test_new_window_focus_live.py`) across Rules and Adaptive on single and dual outputs. It verifies Super+Enter, keyboard/mouse Super+D launcher selection, smart-border transitions, stationary pointer workspace return, pointer movement on another workspace before return (the Stage 8.3 reproduction), history fallback over the panel, directional keyboard focus, minimize/restore, move-to-workspace, close, dual-output `focusmonitor`, modal dialogs, and pager activation while checking X11 focus, `_NET_ACTIVE_WINDOW`, internal state, border pixels, and XTEST key delivery. `sh tests/test_notifications_live.sh` adds inactive-workspace Discord notifications, urgency hints, blocked unsolicited source-1 activation, action clicks, and explicit activation. `sh tests/test_lock_privacy_live.sh` verifies lock stacking and deferred notifications across unlock. See the [Stage 8.3 report](docs/STAGE-8.3.md) for the baseline trace, paired benchmarks, and physical authorization checklist.

## Stage 8.2 · 0.23.8.2

Run `sh tests/test_workspace_focus_live.sh` on disposable Xvfb. The fixture starts with one tile and verifies its active border by sampling actual X11 pixels when a shortcut or launcher action adds a second tile. It uses keyboard and mouse launcher selection, untimestamped and timestamped activation requests, real key delivery, internal and EWMH focus, pager activation and click-to-focus. It includes floats and runs in both modes on single and dual outputs when supported. The [Stage 8.2 report](docs/STAGE-8.2.md) records the physical 0.23.8.1 observations and the candidate verification boundary.

## Stage 8.1 · 0.23.8.1

- `sh tests/test_workspace_focus_live.sh` exercises Super+Enter and real launcher selection. It checks a delayed application activation request, actual X11 and EWMH focus, stationary pointer placement and keyboard delivery in both modes and output configurations.
- `sh tests/test_lock_privacy_live.sh` exercises startup lock, managed stacking, root pixel samples, RandR changes, paused and queued notifications, replacement, closure, queued actions, native Audio and overflow. Build the private executable first with `make build/kohiko-lock-fixture`. The equivalent CTest case is `LockPrivacyLive`. Its test authenticator is linked into the fixture alone. Its runner uses a dedicated Xvfb and D-Bus session.
- `sh tests/test_notifications_live.sh` covers standard notification and live preference behavior with the production WM. `bash tests/test_install_arch.sh` runs the installer against mocks. See the [Stage 8.1 report](docs/STAGE-8.1.md) for evidence and the physical checklist.

## Stage 8 · 0.23.8

Run `sh tests/test_workspace_focus_live.sh` for workspace history and new-window focus on one and two outputs. `sh tests/test_panel_live.sh` checks native grouping and clipping with real XEmbed windows. `sh tests/test_tray_restart_live.sh` verifies original XIDs through two WM restarts. `sh tests/test_ipc_responsive_live.sh` checks that a split IPC line leaves X11 and other commands responsive. Add `./kohiko --timing` to that last wrapper invocation to record workspace publication latency. The [Stage 8 report](docs/STAGE-8.md) lists the additional audit and physical checks.

## Stage 7 · 0.23.7

`sh tests/test_panel_live.sh` checks centered panel geometry, XEmbed spacing, the date popup, removed hover labels, lock typography on three wallpaper patterns, and placeholder restoration with dummy input. `sh tests/test_workspace_focus_live.sh` traces actual X11 focus events, EWMH state and keyboard delivery in Rules and Adaptive. `sh tests/test_notifications_live.sh` measures compact cards and exercises the D-Bus provider, image hints and actions. The [Stage 7 report](docs/STAGE-7.md) includes the separate physical Discord checklist.

## Stage 7.2 · 0.23.7.2

`tests/test_windowclassification.cpp` (30 checks on Xvfb) and `sh tests/test_native_capture_live.sh` (Rules and Adaptive) exercise the KDE decoration hint followed by `NORMAL`, normal/dialog/utility/notification/dock controls, 3-atom lists, late writes and override-redirect windows. The [Stage 7.2 report](docs/STAGE-7.2.md) records the matched Electron 44.13.2 and real Telegram before-and-after results, the off-screen parking focus/grab/redirect investigation, single- and dual-output screen-source probes, `0.23.7.1` vs `0.23.7.2` benchmarks and the manual physical Discord verification checklist.

## Stage 7.1 · 0.23.7.1

`sh tests/test_native_capture_live.sh` uses a separate XComposite observer to check occlusion, input focus independence, source liveness, withdrawal metadata and the loss of live pixels on workspace unmapping. The panel fixture measures password mask and placeholder alignment and clipping with dummy input. The mocked installer covers the two obsolete install files and preserves foreign or external paths. See the [Stage 7.1 report](docs/STAGE-7.1.md) for the native Discord verification gap.

## Stage 6.1 · 0.23.6.1

Run `sh tests/test_interactive_settings.sh` in a disposable profile to exercise the native controls with XTEST. Run `sh tests/test_managed_startup_live.sh` for the WM startup, placement and iconification checks. Both also run in Make and CTest. Set `KOHIKO_SETTINGS_LARGE_DIRECTORY=1` to include a generated directory with 4,200 entries. On Xvfb versions that accept `-crtcs`, match each RandR output to its framebuffer dimensions when the defaults differ.

## Stage 6 · 0.23.6

PanelLive exercises real XKB group events, click cycling, independently disabled indicators, crowded layouts, power dismissal and rendered wallpaper contrast. PanelSystem verifies CPU counter deltas and AMD, Intel and missing sensor selection. PanelDevicesLive supplies a private D-Bus for NetworkManager and BlueZ. The audio notification test uses a private PipeWire graph for volume, mute, application stream isolation and quick popup updates.

See the [Stage 6 report](docs/STAGE-6.md) for captured interfaces and physical checks.

## Stage 5.2 · 0.23.5.2

Run \`sh tests/test_notifications_live.sh\` for actual D-Bus requests on a private Xvfb server and session bus. The test covers coexistence and handoff, notification focus and stacking, replacement and close ownership, action signals, malformed images, expiry and live preference reload. UiDrawing checks intermediate coverage values, clipping and SVG cache keys on X11. See the [Stage 5.2 report](docs/STAGE-5.2.md) for results, benchmarks and physical verification gaps.

## Stage 5.1 · 0.23.5.1

Run the regular Make and CTest suites with the isolated profile above. The application test exercises native folder selection and removal, and the native startup probe saves a custom palette and font while Network is open. The tray contract verifies panel placement, dismissal, action dispatch, grab release and third-party input. The tray client unit probe checks that expose events are handled while the popup is mapped. The Bluetooth fixture can present connected, paired and nearby devices with test battery data.

Set KOHIKO_COMPARE_INDEXED=1 when comparing two persistent-index builds with benchmark_files.py. It uses independent caches for the baseline and new build, and preserves the new cache for the reuse sample. Use generated roots on the SSD and HDD. Run the benchmarks serially after verification work has gone idle. See the [Stage 5.1 report](docs/STAGE-5.1.md) for methodology and results.

## Stage 5 · 0.23.5

All 54 CTest cases passed. The full Make sequence passed after resuming at native startup following a terminated runner. The eight focused CTest reruns and targeted Clang ASan and UBSan probes passed. The installer passed 25 mock cases. The named monitor subcase remains unverified on Xvfb.

Use the same private environment. Add xclip for live clipboard interaction. Test both launch modes and keep workloads serial. Choose an empty test directory on each intended device as the storage parent. Only generated children of that directory serve as HOME. A separate temporary directory holds the database. Use a local SSD for TMPDIR. The final device argument names the whole block device for sector samples. Check the mapping first and omit the argument if unavailable.

```sh
./build/test_textedit
./build/test_fileindex
bash tests/test_install_arch.sh
sh tests/test_applications.sh
sh tests/test_native_startup_live.sh
sh tests/test_launcher_frames.sh
sh tests/benchmark_launcher.sh ./kohiko 5
KOHIKO_BENCH_FILE_SEARCH=0 sh tests/benchmark_launcher.sh ./kohiko 5
export KOHIKO_TEST_XVFB=1
mkdir -p "$sandbox/shots"
xvfb-run -a -s '-screen 0 1920x1080x24' python3 tests/benchmark_native.py . "$sandbox/shots" 5
xvfb-run -a -s '-screen 0 1920x1080x24' python3 tests/benchmark_files.py "$old_wm" ./kohiko "$fixture_parent" 20000 "$device"
```

Use a separate 0.23.4 build for `old_wm`. The frame tests inspect X pixels, XTEST, IPC, cache identity and live discovery. FileIndex checks actual Linux watch removal through its own fdinfo. The native startup test connects Settings to the matching local kohikoctl. See [Stage 5](docs/STAGE-5.md) for measured results, sanitizer scope, safety and remaining physical checks.

## Stage 4 · 0.23.4

Use the same disposable environment. The launcher frame and benchmark wrappers create their own Xvfb without a compositor. Use the wrappers so input goes only to the test display. Do not run these jobs concurrently with the full suites. Keep GdkPixbuf XPM support available for the legacy fixture.

```sh
make -j3 build/test_iconresolver build/test_launcherscoring
./build/test_iconresolver
./build/test_launcherscoring
sh tests/test_launcher_frames.sh
sh tests/test_launcher_live.sh
sh tests/test_applications.sh
bash tests/test_install_arch.sh
sh tests/benchmark_launcher.sh ./kohiko 7 > launcher.jsonl
```

The benchmark writes one JSON row per WM lifetime. Compare optimized builds from 22676fa and 0.23.4 with the same harness. Alternate versions, leave the machine otherwise idle and keep debug and sanitizer builds out of the comparison. The first frame sample requires real X input focus and a nonuniform result region. A known PNG colour is sampled separately. XTEST events followed by launcher IPC observations measure typing, navigation and wheel response. The WM includes the launcher. Do not add their RSS figures together.

For sanitizer coverage, use the Clang flags below, build the WM, opener, Settings, test_iconresolver, test_launcherscoring and test_appindex. Run those three unit binaries plus the frame, live launcher and application scripts against their sanitizer targets. The frame script takes the WM as its first argument. See the [launcher report](docs/STAGE-4.md) for results, test fixture corrections and physical checks.

Make and all 52 CTest cases passed on 18 December. CTest took 177.75 seconds. The 20 frame checks, 31 launcher checks, 51 integration checks and 25 mock installer cases passed. Clang ASan and UBSan passed the focused Stage 4 targets with leak detection disabled. Xvfb lacked the named connector for one monitor-specific subcase. Release benchmarks and archive verification continued on 19 December.

## Stage 3 · 0.23.3

The [integration report](docs/STAGE-3.md) covers the 0.23.2 failures, benchmark method and results, deployment, rollback and hardware checklist. The first index fixture in commit `3485e03` reproduced seven failures before the production changes. Link that revision's fixture with its Make objects for AppIndex, DesktopEntry, IniFile, Utils, IconResolver and Xdg to repeat the comparison.

The Make suite and 51 CTest cases passed. Check the log for the real private audio graph. The first run with a long temporary directory skipped audio setup in CTest and exhausted the clipboard Unix socket path in Make. The final runs use short runtime paths. Make skipped one wallpaper rendering subcase without a display. CTest's outer display exercised it. Xvfb supplied a single output without the name `default`, so the connector-specific subcase skipped.

For the focused checks, run inside the disposable environment above, after building all targets. Use the shell wrapper for ApplicationsLive. It creates its own Xvfb, passes isolated XDG roots to the clients and uses dbus-run-session for the test service. The session activation importer is a recorder. Desktop handlers are local recording programs. The Flatpak test verifies the exported entry, handler selection and forwarding arguments. It does not start a real sandbox.

```sh
make -j3 build/test_appindex build/test_appdirwatcher build/test_desktopentry
./build/test_appindex
./build/test_appdirwatcher
./build/test_desktopentry
sh tests/test_applications.sh
bash tests/test_install_arch.sh
```

The catalog passed 13 checks, the watcher 15 and the desktop parser 27. All 48 application integration checks and 25 installer checks passed. The installer fixture uses package and privilege mocks and a forced dry run for separate build and staging targets. The staged Make and CMake file lists matched across 40 files.

The following sanitizer runs also passed. Use Make's X11 helpers and IPC client with the instrumented WM. Leak checking is excluded. See the prior environment limitation below.

```sh
cmake -S . -B build-san -G Ninja -DCMAKE_CXX_COMPILER=clang++ \
    -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_CXX_FLAGS_DEBUG='-O0 -g1 -fno-omit-frame-pointer -fsanitize=address,undefined'
cmake --build build-san -j3 --target kohiko kohiko-open kohiko-settings kohiko-clipboard \
    test_appindex test_appdirwatcher test_desktopentry
export ASAN_OPTIONS=detect_leaks=0:halt_on_error=1
export UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
build-san/test_appindex
build-san/test_appdirwatcher
build-san/test_desktopentry
sh tests/test_applications.sh "$PWD/build-san/kohiko-open" "$PWD/build-san/kohiko-settings"
sh tests/test_launcher_live.sh "$PWD/build-san/kohiko" "$PWD/kohikoctl" "$PWD/build/x11_test_client"
KOHIKO_CLIPBOARD_BINARY="$PWD/build-san/kohiko-clipboard" xvfb-run -a sh tests/test_clipboard_keeper_xvfb.sh
```

## Stage 2 · 0.23.2

The [technical report](docs/STAGE-2.md) includes the reproducer, affected code, idle measurements, limitations and recovery steps. To reproduce the original failures, build commit `c3ba2fd` in a separate temporary source directory and run its `sh tests/test_stack_state_live.sh` under the sandbox above. That revision adds the failing tests to 0.23.1.

For 0.23.2 run these commands inside the isolated environment after building. The test starts its own Xvfb, replaces the WM once and retains the private data directory between runs. Ensure that the python-xlib check runs and both phase totals appear. A skip is insufficient.

```sh
./build/test_placementhabits
sh tests/test_stack_state_live.sh
bash tests/test_install_arch.sh
cmake -S . -B build-san -G Ninja -DCMAKE_CXX_COMPILER=clang++ \
    -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_CXX_FLAGS_DEBUG='-O0 -g1 -fno-omit-frame-pointer -fsanitize=address,undefined'
cmake --build build-san --target kohiko test_placementhabits -j3
export ASAN_OPTIONS=detect_leaks=0:halt_on_error=1
export UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
build-san/test_placementhabits
sh tests/test_stack_state_live.sh "$PWD/build-san/kohiko" "$PWD/kohikoctl"
```

- The Make suite passed. The final optimized WM also passed the focused stacking, placement and Adaptive reruns. CTest passed all 49 cases with the separate CMake build. All 24 simulated installer checks passed. The two DESTDIR manifests matched on 37 files, including 11 binaries and the session script.
- The placement test passed 161 checks. The X11 regression passed 183 checks before WM restart and 86 afterwards. Both also passed with ASan and UBSan. LeakSanitizer reported a blocked ptrace helper on an earlier attempt, so leak detection was disabled in the recorded sanitizer run.
- The X11 tests query the root stack, sample pixels, compare X input focus and the active window property to IPC, inject XTEST input and check client events and rectangles. They cover overlapping and equal-area windows, workspace and policy changes, state atoms, modality, moving, resizing, transfer, iconification, close, restoring a BSP slot, manual sizing, role separation, predictions, overrides and resets.
- An initial CTest run stopped the audio case when its display was already in use. The common harness and affected standalone scripts now skip occupied display numbers and check their server before starting clients. No existing X socket or lock was removed. An earlier asynchronous test now waits for the replayed click before injecting a key.
- The Make wallpaper rendering subcase without a display ran under CTest's outer Xvfb. The case requiring the output name `default` skipped. Physical multi-output and GPU coverage remains outstanding. The WM restart uses a real persisted file, with no physical logout or reboot.

## Arch installer regression · 0.23.1

Run `bash tests/test_install_arch.sh` for the focused test or `ctest --test-dir build-cmake -R '^InstallArch$' --output-on-failure` after configuring. It also runs in `make test`. The fixture copies the install and uninstall scripts to a temporary project. Each scenario runs with a clean environment, isolated home and restricted PATH. Package commands, privilege escalation, builds and service operations are simulated. The test needs no Arch package manager or desktop session.

- The negative control models a newer server candidate under the old sync flags. The successful default path must install KohikoDE through the mock without any package transaction. Repeating it preserves existing session and config files. The uninstall case forbids even a package query.
- Error paths cover missing dependencies, query failures, invalid responses, broken dependency metadata, missing package files, missing build modules and build failure. Check-only mode cannot build, elevate, set up services or write the profile. Invalid arguments must stop safely.
- The incident fixture uses 26.1.0-1 with common 21.1.26-1 and driver 1.5.0-1. Separate cases isolate a split server/common set and mismatched input ABIs in both directions. The rebuilt driver fixture verifies that the script accepts a newer coherent set. These are simulations of installer decisions.
- A separate run of the original script from commit `22957b4` with a recording replacement for sudo and pacman reproduced the exact command from the affected host's transaction log. The corrected `--check` passed against the recovered local database with transactions, make, sudo and systemctl blocked. See the [incident investigation](docs/INSTALLATION-INCIDENT.md).

**Results on 2026-12-18** — Both builds, the Make suite and all 48 CTest cases passed (163.80 seconds for CTest). The final installer fixture passed 24 checks independently and within CTest, including the negative control and removal. ShellCheck passed on the scripts and installer test. Both DESTDIR stages contained the same 37 paths and reported version 0.23.1. The Make wallpaper rendering subcase needed the outer display supplied by CTest. The monitor subcase requiring an output named `default` skipped on Xvfb.

Do not reproduce a partial upgrade on a working machine. Xvfb has no physical keyboard or pointer. A disposable test target with a recovery console is needed for end-to-end graphical login, VT switching and physical keyboard and mouse checks.

## Baselines before unification

Both source ZIPs were hashed, extracted to separate scratch trees, and built with GCC, C++20, Make, -O2, three jobs and ccache. Both full builds succeeded. Only placement and migration baselines were run before unification. No original source ZIP was changed.

| Original | Migration | Placement unit checks | Live Xvfb placement |
| --- | ---: | ---: | ---: |
| Rules 0.22.1 with clipboard keeper | 32 | 158 | 63 |
| Adaptive 0.21.13 | 14 | 137 | 32 |

The Rules baseline expected deletion of Adaptive data. Unified replaces that expectation with retention, no training in Rules and explicit mode precedence. The archived copies matched both hashes.

```text
050f308aef4e85194dd8e391bf2e3f0aeb5993ec9004a2e462a91627df636d26  kohiko_0.22.1_rules_clipboard_keeper_source.zip
62c36f1888a98a6ede40aee406c69012b1ac8311bf853258139f686b846dce38  kohiko_0_21_13_adaptive.zip
```

## Unified results · 0.23.0

- Make full build and `make -j3 test` passed. Separate Ninja/CMake build and **47 of 47 CTest cases passed** in 165.67 seconds. Both DESTDIR installs produced the same 37 paths, including 11 executables and the session wrapper. No system installation or real login was performed.
- Migration passed 45 checks. A separate run against copies of both unmodified source defaults verified the original bytes as a prefix, exact backups, correct mode and an idempotent second run. A malformed profile with a huge workspace count, negative bar height, malformed border size, NaN/infinite percentages and invalid mode, monitor and window directives reached ready, opened the notepad and quit. A blocked backup leaves the original intact.
- The placement unit suite passed 144 checks, also under AddressSanitizer with leak detection and UndefinedBehaviorSanitizer. This covers the placement model and its test dependencies. The complete desktop was not run under a heap profiler.
- Rules passed 63 and Adaptive passed 32 live checks. ModeSwitchLive passed 16 checks. It clicked General and Save in Settings, checked the IPC mode and file, opened learned and rule-pinned clients and compared all clients, monitor JSON, four workspace trees and a client-supplied maximize atom through 40 alternating reloads. It checked restart adoption and invalid-mode fallback. Session tests also exercised recycled XIDs. At 0.23.0 the WM supported fullscreen without an independent maximize layout engine. The test verifies retention of the supplied X property only.
- Additional suites covered BSP, floating stacking, tray docking and latency, workspace clicks, launcher, rule chooser, clipboard, notifications, config recovery, autostart and session supervision. NativeStartupLive opened and closed Settings, Network, Bluetooth and Audio with device services disconnected. Integration tests used a mock NetworkManager, fake BlueZ operations and a temporary audio graph. The native font shutdown crash was reproduced, traced to Xft cleanup and fixed.
- One initial clipboard run failed waiting for the binary MIME item. A trace showed overlapping notification and polling paths. The XFixes path now uses events exclusively for changes. Eight consecutive post-change runs and both final suites passed. Arbitrarily fast owner exit before conversion is still unprotected.
- With no outer DISPLAY the Make wallpaper test skipped a rendering subcase. It ran under CTest's Xvfb. A monitor subcase specifically requiring an output named `default` skipped because Xvfb provided `screen`. This is single-output coverage.

## Resource observations · 0.23.0

The optimized WM alone with a minimal four-workspace profile under Xvfb measured 21,540 KiB RSS in Rules and 21,688 KiB in Adaptive. Each had one thread and accumulated zero additional process CPU ticks in a five-second idle sample at 100 ticks/second. With clients open the final Make switch test measured 21,744 KiB RSS and seven descriptors both before and after 40 changes. These short samples exclude the session's other processes. They cannot establish long-run leak freedom or real hardware performance.

## Physical session checklist

Use a separate test installation and record both monitor and client state before and after switching. Check dual outputs with unequal resolutions, hotplug, fullscreen dialogs, overlapping floats, focus and stacking across hidden workspaces, maximized client hints, drag and resize. Repeat Settings changes while the launcher, clipboard history and tray are active. Verify real Wi-Fi credentials, Bluetooth pairing and audio routes separately. Test lock, suspend, login, logout, restore, and rollback on the test system. Measure startup and long-running memory, descriptors and GPU usage on the target hardware. Screen capture and portal integration remain future work.
