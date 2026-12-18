# KohikoDE Unified 0.23.3 · System integration report

18 December 2026 · Baseline 0.23.2 at `25342cb`

## What failed

The investigation found reproducible failures at three boundaries.

1. **Session and external links.** The previous wrapper supervised the WM without setting the desktop or updating the D-Bus activation environment. The WM supplied only a missing desktop name inside its own process. Activated applications could therefore see a different environment from the WM's children. With an isolated mock browser, an explicit HTTPS association and browser fallback disabled, the host's generic `/usr/bin/xdg-open` returned status 3 without DISPLAY. On Xvfb the same utility split a quoted static argument into two tokens, including the quotation marks. A mock Flatpak HTTP handler outside the original data search path could not be found. A simple native HTTPS entry worked on Xvfb.
2. **Desktop discovery.** Commit `3485e03` reproduces seven failures on 0.23.2. Filtering before ID selection exposed a masked system entry. A second heuristic merged different IDs sharing an executable. Canonicalizing symlinks changed exported IDs. TryExec and localized names were missed. The desktop parser removed everything after the first field code. Checking only directory mtimes reused stale metadata after an in-place edit.
3. **Launching.** The launcher and XDG autostart handed cleaned Exec strings to a shell. Web searches and folder paths were also embedded in commands. That lost argument boundaries and mixed desktop data with shell syntax. Settings had no user association editor.

**Limits of attribution.** The existing HTTP and HTTPS associations both named `zen.desktop`. The installed entry referred to an existing Zen executable. In an isolated profile with those associations and the installed desktop files, the new resolver and Settings both selected Zen. These facts do not establish the precise cause of a particular Telegram or Discord click. There was no trace of a failing production click, sandbox portal call or browser activation. The reproduced failures above are the defects addressed in this release.

## Changes

- `scripts/kohiko-session` supplies missing X11 session variables, preserves existing names and search order, adds Flatpak exports and publishes a limited set of environment variables via [dbus-update-activation-environment](https://dbus.freedesktop.org/doc/dbus-update-activation-environment.1.html). A private `libexec/kohiko/xdg-open` bridge is visible through the session PATH if the existing opener is the system utility or absent. A custom PATH opener remains in control. Absolute paths and sandbox requests can bypass the bridge.
- `Xdg`, `DesktopEntry`, `AppIndex`, `IconResolver` and `AppDirWatcher` share localized desktop metadata, lexical desktop IDs, priority rules, theme lookup, an atomic cache and recursive inotify invalidation. Higher-priority Hidden entries suppress lower copies. NoDisplay entries remain eligible as MIME handlers. The launcher worker coalesces events without rescanning the home-file index on application changes. No new daemon or periodic scan is required.
- `Applications` and `tools/kohiko-open.cpp` use GIO for content types, registered handlers and [desktop argument expansion](https://specifications.freedesktop.org/desktop-entry/latest/exec-variables.html). The opener distinguishes local paths, file URIs and other schemes, groups multiple inputs per handler and preserves UTF-8 and existing escapes. D-Bus activation uses Open, Activate or ActivateAction, with Exec fallback when activation is unavailable. Timeouts do not trigger a duplicate launch. Recursive dispatch and unsafe interpreter handlers are rejected. Local desktop entries still represent installed executable programs. Register only applications you trust.
- `Launcher`, `WindowManager` and `Process` pass desktop IDs and targets as separate arguments. Explicit user command bindings retain their previous shell semantics. The existing containing-folder shortcut respects custom file-manager commands. New profiles follow the directory MIME handler.
- `SettingsWindow` has a Default Applications page with localized names and icons. Save writes the selected rows separately from the WM profile. The CLI provides reusable Open With lists, one-time selection and optional default changes. The editor follows [user association precedence](https://specifications.freedesktop.org/mime-apps/latest/file.html), including existing desktop-specific user overrides. It preserves unrelated groups, comments and fallback IDs. It rejects malformed or symlinked preference files. See the [command examples](../README.md#default-applications-and-open-with).
- `desktop/kohiko-portals.conf` supplies a [desktop portal preference](https://flatpak.github.io/xdg-desktop-portal/docs/portals.conf.html) for GTK with fallback to an available implementation. Higher-priority portal preferences still apply. The inspected GTK backend advertises AppChooser and FileChooser. It does not advertise ScreenCast. Portal services and backend availability remain distribution and session dependent. Stage 7 capture and Stage 4 launcher redesign are outside this release.

## Verification

See [TESTING.md](../TESTING.md) for reproduction commands and the scope of the runs.

| Area | Result |
| --- | --- |
| Build and staging | GCC Make and CMake/Ninja. Matching 40-file DESTDIR manifests, including 12 binaries, the session script, opener bridge and portal preference. Both WMs reported 0.23.3. |
| Regressions | Full Make suite and 51 CTest cases. Includes Rules, Adaptive, mode switching, 161 placement checks and 269 stacking, focus, geometry and restart checks. |
| Application integration | 48 checks with recording applications, a simulated Flatpak executable, a private D-Bus application and real Settings clicks on Xvfb. Includes xdg-mime interoperability, multiple targets, malformed defaults, injection attempts and user override preservation. |
| Discovery | 13 index checks, 15 watcher checks, 27 desktop entry checks and seven icon checks. |
| Installation | 25 mocked installer and dry-run checks. No package transactions. |
| Sanitizers | Clang ASan and UBSan on the WM, opener, Settings, discovery, watcher, desktop entry and clipboard targets. The integration test, 31 launcher checks, discovery tests and four clipboard scenarios passed. Leak detection was disabled because this environment previously blocked the LeakSanitizer helper. |

A development Makefile edit briefly attached the install recipe to `all`. The unprivileged first copy to `/usr/local/bin/kohiko` was denied and make stopped. A byte comparison confirmed the installed binary still matched the original 0.23.2 build. The corrected Makefile keeps installation separate. A new forced dry-run regression checks both build and installation plans. All subsequent builds used a temporary DESTDIR. There was no package operation, privileged retry, production session restart or change to user associations.

A long temporary directory also prevented the clipboard socket from fitting into the Unix socket address. The fixture now uses a short private runtime directory and the clipboard process checks length before either socket copy. The first CTest run skipped its temporary audio graph, so both suites were repeated with short private runtime paths. The monitor-specific check requiring a connector called `default` could not run on the Xvfb output.

## Measurements

The same machine ran the saved optimized 0.23.2 binaries and optimized 0.23.3 builds. The synthetic catalog contained 501 desktop entries using one generic wrapper with distinct arguments, names and IDs. The table shows median wall time over 11 paired runs with filesystem pages warm. The initial build starts without reusable application metadata. The edit measurement includes invalidation and in-memory refresh, excluding disk publication.

| Operation | 0.23.2 | 0.23.3 |
| --- | ---: | ---: |
| Build catalog | 13.016 ms | 13.142 ms |
| Load and validate cache | 0.512 ms | 1.315 ms |
| Refresh one edited entry | 11.972 ms forced rebuild | 2.350 ms incremental |

The old validator missed the edit in every run, so the baseline uses a forced rebuild for correct results. File-level validation costs about 0.8 ms extra on this fixture. Refresh took about one fifth of the prior rebuild time. This workload has no representative icon collection. Cold storage and large icon themes can change these results.

Seven alternating starts per version and mode used new temporary profiles, four workspaces, the same application fixture, no autostart programs and a 1920×1080 Xvfb. Startup ends at the WM ready message. The background index may still be running. RSS was sampled 650 ms later. Each median idle sample had zero additional CPU ticks over the following half second.

| Mode | 0.23.2 startup | 0.23.3 startup | 0.23.2 RSS | 0.23.3 RSS |
| --- | ---: | ---: | ---: | ---: |
| Rules | 119.4 ms | 109.9 ms | 21,672 KiB | 23,780 KiB |
| Adaptive | 118.2 ms | 111.2 ms | 21,680 KiB | 23,908 KiB |

The observed memory increase was about 2.1 MiB. Short startup samples are sensitive to scheduling. They do not establish a hardware speedup or long-term memory stability.

## Safe deployment and rollback

Keep the working desktop available. Use a separate Arch test installation with recovery-console access. Run these commands unprivileged in the source directory.

```sh
set -e
scripts/install-arch.sh --check
make -j3 all
./kohiko --version
stage=$(mktemp -d)
make DESTDIR="$stage" install
find "$stage" -type f -printf '/%P\n' | sort
```

Stop on failed dependency checks. Provision dependencies separately under normal coherent Arch maintenance. The installer performs local checks only for packages. Never perform a partial Xorg upgrade. System packages, Xorg and input drivers need no adjustment for these tests.

1. Compare every staged destination, including absolute system paths, with the test target. Record absent paths, preserve overwritten files and modes, and retain the 0.23.2 build. Back up the Kohiko config, session state, placement files and any user mimeapps.list and desktop-specific overrides. Record which files did not exist.
2. Exit the test graphical session. For an unmanaged test deployment use `sudo make install` from the verified build. For package-owned files use the corresponding package workflow. The optional Arch helper also performs user setup described in the [README](../README.md#deployment). Start through `kohiko-session` at the next login. Do not start a second WM on a running desktop.
3. To roll back, leave the session and restore the saved 0.23.2 installation. Remove only files newly introduced by this deployment, including the private bridge and portal file if absent before. Restore configuration and state snapshots as needed. Review any later user edits before restoring associations. The application index is a disposable cache. The older release can rebuild its own format. Log back in through the prior session and verify its version and handler choices.

## Physical checks still required

- Verify keyboard, mouse and VT recovery at graphical login and after reboot. Compare the desktop, display and data environment for launcher, autostart and D-Bus activated clients.
- Check each HTTP and HTTPS selection in Settings, `xdg-mime` and `kohiko-open --default`. Open a link in Telegram and Discord with Zen closed and with an existing window. Verify one intended tab, full query and fragment, and no loop.
- Repeat from native and sandboxed apps. Test a real Flatpak export, portal chooser, registered AppImage, directory, document and mixed file selection. Verify Open With leaves preferences untouched unless explicitly saved.
- Install and remove a test launcher entry in the disposable profile. Confirm localized names, icons and cache refresh. Recheck maximization, modal focus, workspace changes and remembered sizes in both modes.
- Check real audio routing, multiple monitors and GPU behavior independently. Confirm rollback to 0.23.2 before wider deployment.
