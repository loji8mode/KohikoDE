# Validation record · 0.23.1 · 2026-12-18

## Reproduce

Use Arch Linux with the full dependencies listed in README.md, plus Xvfb, xvfb-run, xauth, XTEST, xdotool, xprop, xwininfo, Python with D-Bus and GObject bindings, dbus-daemon, PipeWire, pipewire-pulse, WirePlumber and pactl. Run from the source root. Use a disposable test account, no live display and isolated profile directories. Keep the suites serial since several tests assign their own Xvfb display numbers and temporary paths.

```sh
make -j3 all
cmake -S . -B build-cmake -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS_DEBUG=-O0
cmake --build build-cmake -j3
(
    set -eu
    sandbox=$(mktemp -d)
    trap 'rm -rf "$sandbox"' EXIT
    unset DISPLAY WAYLAND_DISPLAY XAUTHORITY KOHIKO_CONFIG_PATH KOHIKO_STATE_DIR XDG_SESSION_ID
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
- Rules passed 63 and Adaptive passed 32 live checks. ModeSwitchLive passed 16 checks. It clicked General and Save in Settings, checked the IPC mode and file, opened learned and rule-pinned clients and compared all clients, monitor JSON, four workspace trees and a client-supplied maximize atom through 40 alternating reloads. It checked restart adoption and invalid-mode fallback. Session tests also exercised recycled XIDs. The WM has fullscreen but no independent maximize layout engine. The test verifies retention of the supplied X property only.
- Additional suites covered BSP, floating stacking, tray docking and latency, workspace clicks, launcher, rule chooser, clipboard, notifications, config recovery, autostart and session supervision. NativeStartupLive opened and closed Settings, Network, Bluetooth and Audio with device services disconnected. Integration tests used a mock NetworkManager, fake BlueZ operations and a temporary audio graph. The native font shutdown crash was reproduced, traced to Xft cleanup and fixed.
- One initial clipboard run failed waiting for the binary MIME item. A trace showed overlapping notification and polling paths. The XFixes path now uses events exclusively for changes. Eight consecutive post-change runs and both final suites passed. Arbitrarily fast owner exit before conversion is still unprotected.
- With no outer DISPLAY the Make wallpaper test skipped a rendering subcase. It ran under CTest's Xvfb. A monitor subcase specifically requiring an output named `default` skipped because Xvfb provided `screen`. This is single-output coverage.

## Resource observations

The optimized WM alone with a minimal four-workspace profile under Xvfb measured 21,540 KiB RSS in Rules and 21,688 KiB in Adaptive. Each had one thread and accumulated zero additional process CPU ticks in a five-second idle sample at 100 ticks/second. With clients open the final Make switch test measured 21,744 KiB RSS and seven descriptors both before and after 40 changes. These short samples exclude the session's other processes. They cannot establish long-run leak freedom or real hardware performance.

## Physical session checklist

Use a separate test installation and record both monitor and client state before and after switching. Check dual outputs with unequal resolutions, hotplug, fullscreen dialogs, overlapping floats, focus and stacking across hidden workspaces, maximized client hints, drag and resize. Repeat Settings changes while the launcher, clipboard history and tray are active. Verify real Wi-Fi credentials, Bluetooth pairing and audio routes separately. Test lock, suspend, login, logout, restore, and rollback on the test system. Measure startup and long-running memory, descriptors and GPU usage on the target hardware. Screen capture and portal integration remain future work.
