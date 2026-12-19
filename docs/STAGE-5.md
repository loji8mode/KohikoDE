# Stage 5 · Native applications and personal search

KohikoDE Unified 0.23.5 builds on release `4a3212c`. The user reported nine successful physical checks out of ten for 0.23.4, with slow file search and an oversized launcher. The verification below covers isolated X11 sessions and generated files on two local devices. The installed 0.23.4 desktop stayed in place.

## What changed for the user

In **Settings → Launcher & Search**, the first row is **Search files and folders**. Click the switch or its label. The focused control also works from the keyboard. This switch saves immediately. Other draft fields still wait for **Save**. If the profile cannot be written the switch reverts. If the WM cannot be reached, Settings reports that the preference was saved and the running instance could not apply it.

| Switch | Launcher prompt | What happens |
| --- | --- | --- |
| On, the default | Search apps, files and folders | Apps appear immediately. Matching local file and folder names follow. Existing web and command preferences apply. |
| Off | Search apps | Only installed applications are eligible. File hits disappear from the open view, indexing stops and Rebuild is unavailable. No command, URI or web fallback. |
| On again | Search apps, files and folders | The saved database reopens, directory watches return and changes made during the pause are reconciled. A query already on screen is refreshed. |

The preference is in `~/.config/kohiko/kohiko.conf`. Set `launcher.file_search=false` before first login to avoid even the initial scan. For manual changes to file preferences use `kohikoctl reloadsearch`. This command leaves the application inventory, keyboard bindings and window graph alone. `kohikoctl launcher` exposes `file_search`, `index_active`, `file_pending`, `files` and `placeholder`. Active means the index owns resources, including when waiting for an event. It does not measure CPU work. Diagnostic output can include the current query and selection. Keep it private.

![Launcher and Search settings](images/stage-5/after/search-settings.png)

[Paused search settings](images/stage-5/after/search-disabled.png) · [Full search](images/stage-5/after/launcher.png) · [Apps only](images/stage-5/after/apps-only.png) · [Application results](images/stage-5/after/search.png)

## Why the launcher was slow

The 0.23.4 application inventory was already asynchronous. A separate part of the same worker walked the home directory and produced an in-memory file list. Each edit scored that collection on the X11 thread. The cost rose with collection size. A new session repeated the scan and live changes could leave stale results. Extending that design to an entire HDD would have amplified both costs.

The compact size follows the 0.23.3 monitor-area calculation. At 1920×1080 the automatic size returns from 600×365 to 508×300. The 1280×800 test gets 357×300. Explicit pixel dimensions take precedence within screen bounds. Row count, scroll limits and clipping use the actual window and font. The Stage 4 visible icon cache, X11 backing pixmap, theme invalidation, desktop metadata ranking and launch history stay in use.

The foreground now scores the application inventory and merges a bounded result set. A low-priority writer owns directory discovery, metadata updates and watches. A reader handles the latest normalized query. SQLite supplies private local storage, transactions, indexed prefixes, FTS5 trigram substring lookup and concurrent WAL reads without another service. A flat persistent list would still require linear substring searches. One- and two-character searches use prefixes. Longer queries can also match inside a name. The database contains full paths, parent paths, folded names, entry type, directory stamps and indexing policy. It never reads document bodies for indexing. Up to 120 candidates per lookup feed at most 40 file results. Matching and ranking are intentionally bounded, so a very common term can omit lower matches.

### Storage and maintenance

| Preference | Default | Use |
| --- | --- | --- |
| `launcher.width`, `launcher.height` | 0, 0 | Automatic compact size. Explicit ranges are 240–16384 and 120–16384 pixels. |
| `launcher.file_search` | true | Immediate switch between full and installed-app search |
| `launcher.default_exclusions` | true | Skip common generated data. Turn off to include these names. System and permission protections still apply. |
| `launcher.search_directories` | empty | Additional local roots |
| `launcher.excluded_directories` | empty | Exclude specific paths and their descendants |
| `launcher.disabled_volumes` | empty | Unchecked storage paths, including Home if desired |

Use absolute paths separated by semicolons. Remove a path to undo a custom choice. Literal semicolons in names cannot be represented. Select **Save** to apply edits. **Reset** stages defaults for all visible fields, including dimension and web options on this page. Review them before saving.

- The login user's home and eligible local mounts under `/mnt`, `/media` and `/run/media/<login>` are candidates. This includes an accessible local disk at `/mnt/hdd`. The mount parser recognizes common local filesystems, rejects network and virtual mounts for discovery, and keeps nested mounts separate. A different HOME and `KOHIKO_NO_AUTO_VOLUMES=1` independently suppress automatic drive discovery for fixtures.
- System roots, other home trees, links, special files and unreadable entries are rejected. Local volume roots may belong to root. Traversed children must belong to the current UID. Shared root-owned intermediate folders, unsupported mounts and non-UTF-8 names can therefore be absent. Paths identify results. A file with several hard links can appear under multiple distinct paths.
- Default filters cover caches, trash, editor temporary files, VCS internals, virtual environments, dependency trees, common build directories and selected game or package data. Source, documents, media, downloads and configuration files are generally eligible. A personal directory named `build` or `target` also matches the filter. See [SearchPaths.cpp](../src/SearchPaths.cpp) for the complete policy.
- The private directory is `$XDG_CACHE_HOME/kohiko/files-v1` or `~/.cache/kohiko/files-v1` with mode 0700. The database is `index.sqlite` with mode 0600. SQLite may also create WAL and shared-memory files. The index is local, unencrypted and sensitive. Pausing preserves old names. Do not share or package the cache. **Rebuild** requests a fresh inventory of saved locations and refreshes the launcher caches. To recover a corrupt database, exit the WM and move only the private `files-v1` directory aside before starting again. Keep the moved copy private.
- Startup compares device, inode and nanosecond directory modification stamps, descending known directories to restore watches. Unchanged directories reuse their indexed entries. Changing exclusion policy or requesting a rebuild resets stored rows. Losing a location prunes its subtree separately. Reconnection schedules reconciliation. Matching candidates undergo current path and access checks. Permission-only changes while offline can require a rebuild to discover previously unreadable files.
- The writer yields for 2 ms per 256 insertions, commits at directory boundaries after 2,048 processed entries and caps the collection at 500,000. Very large single folders can hold a larger transaction. Up to 8,192 inotify watches coalesce events over 70 ms. Mount changes, overflow and lost watches rearm discovery. Watch exhaustion enables a ten-minute reconciliation interval. Settings shows progress, readiness, limits or errors. Ordinary idle operation waits on descriptors.
- The switch invalidates both query and configuration generations. SQLite progress callbacks interrupt stale work. Traversal checks cancellation at directory and entry boundaries and rolls back uncommitted work. A system call in progress must return before cleanup finishes. After pausing, worker threads can remain asleep on their wake descriptors with no database, mount monitor, directory watches or timer. Disabled startup creates no file workers. Application and icon discovery have their own watchers in either mode.

## Native inventory and shared controls

| Surface | Audit and implementation |
| --- | --- |
| Settings, Default Applications and rule editors | The old mode value cycled without showing both choices. Radio controls, a buffered frame, keyboard traversal, field validation and a dedicated search page improve discoverability. The existing schema, raw rule blocks, migration and MIME editor remain. Ctrl+F finds settings and Ctrl+S saves. |
| Appearance and color picker | A color swatch opens one transient picker with hue, saturation/value, HEX, RGB and preview. Apply edits the draft. Save persists it. Escape or Cancel discards the picker draft. Invalid input stays editable. Existing profile colors represent RGB, so there is no alpha field. |
| Launcher and Notepad | Share the text editor, clipboard and selection primitives. Notepad retains multiline navigation and file persistence. Launcher retains result navigation and X11 focus restoration. |
| Audio | Rebuilding every row on volume updates risked interrupting drags. Updates coalesce over 40 ms and refresh matching controls in place. Topology changes rebuild the device lists. Output and input choices, current device, mute and active playback streams use PipeWire. Level metering runs only on the advanced page at 80 ms intervals. |
| Network and password dialog | NetworkManager snapshots and operations use worker queues. Ethernet, Wi-Fi and VPN status, filtering and connection actions retain the existing backend. Search survives filtering. Passwords are masked and exclude copy, cut and undo history. |
| Bluetooth | BlueZ snapshots leave the event handler. Device actions show busy and error states. Pairing and removal require a second activation, with Escape to cancel. The existing agent handles protocol authentication. |
| Open With | Explicit chooser for one file, directory or URI. Compatible handlers, icons, current default, selection, scroll and arrow navigation. English and Ukrainian labels. Lookup and launch run off the display thread. |
| Choose Window, lock screen and clipboard keeper | The scoped rule chooser retains its established controls. Lock masking counts Unicode characters. PAM, recovery and clipboard ownership protocols remain separate. |
| Audio, Bluetooth and Network tray clients, menus and notifications | Retain XEmbed clients, shared popup menu, notification lifecycle and single-instance support. Existing WM bar, workspace view and power menu are outside this redesign. The session wrapper, kohikoctl and command-line opener remain nonvisual entry points. |

**Component guide.** UiWindow dispatches focus, Tab traversal, hover, press/release, keyboard activation, transient windows, clipping, tooltips and descriptor events. UiTheme derives surfaces, selected and hover fills, borders, text, accent contrast and errors from existing colors. UiWidget provides labels, separators, headers, cards, buttons, icon buttons, switches, sliders, icon views, badges and text fields. UiListRow, UiSidebar, UiScrollView and UiPopupMenu handle selection, navigation, scrolling and dropdown or context menus. NotificationPopup and NotificationCenter retain their own lifecycles. Settings keeps custom Xft rows for its checkboxes, mode radio buttons, switch and editors. No additional toolkit or universal accessibility layer was introduced.

**Text input.** XIM handles composed input. Shortcut recognition uses the base physical layout for Ctrl combinations. The editor tracks UTF-8 boundaries, horizontal visibility, keyboard and mouse selection, Home/End, word movement and deletion. Ctrl+A/C/X/V and Ctrl+Z/Ctrl+Shift+Z work in ordinary editable fields. Undo retains at most 48 recent snapshots within a roughly 4 MiB target. Single-line edits and clipboard transfers are limited to 64 KiB. The editor handles UTF8_STRING and TARGETS and does not implement incremental clipboard streaming. Movement is by code point, so combining sequences may require multiple steps. Screen-reader interoperability, complex shaping, custom keyboard maps and real IMEs still need physical review.

**Open With integration.** Run `kohiko-open --ask -- "./report.pdf"`. Enter chooses **Just Once**. **Always** explicitly updates the relevant preference and opens the target. Cancel leaves associations unchanged. The existing typed application dispatcher revalidates handlers, preserves unrelated MIME keys and reports launch or preference errors. Preference changes and a later application launch are separate operations. The [Stage 4 portal investigation](STAGE-4.md) identified GTK as a likely source of the external dialog. A caller that requests the desktop portal still gets its configured backend. A general replacement would require a portal provider and routing policy. No third-party files or portal configuration changed.

### Screenshots

The before and after images show disposable 0.23.4 and 0.23.5 sessions. Device snapshots deliberately show service-unavailable states. The search progress display and application choices use fixtures.

| Window | Before | After |
| --- | --- | --- |
| Settings | [0.23.4](images/stage-5/before/settings.png) | [0.23.5](images/stage-5/after/settings.png) |
| Audio | [0.23.4](images/stage-5/before/audio.png) | [0.23.5](images/stage-5/after/audio.png) |
| Network | [0.23.4](images/stage-5/before/network.png) | [0.23.5](images/stage-5/after/network.png) |
| Bluetooth | [0.23.4](images/stage-5/before/bluetooth.png) | [0.23.5](images/stage-5/after/bluetooth.png) |
| Launcher | [0.23.4](images/stage-5/before/launcher.png) | [0.23.5](images/stage-5/after/launcher.png) |

[Appearance](images/stage-5/after/appearance.png) · [Color picker](images/stage-5/after/color-picker.png) · [Open With](images/stage-5/after/open-with.png)

[Audio with a virtual output](images/stage-5/after/audio-test.png) · [Bluetooth with a simulated paired headset](images/stage-5/after/bluetooth-test.png)

## Measurements

Same host, isolated 1920×1080 Xvfb, optimized builds of 0.23.4 and 0.23.5. Measurements include launch and scheduling overhead. CPU time comes from process ticks. RSS includes shared libraries. A zero idle sample means activity stayed below the sampling resolution. These are short measurements without a compositor, GPU presentation or real device traffic.

### Launcher and the file-search switch

Five WM lifetimes per column, 500 desktop entries, 48 generated icons and 2,000 personal filenames. Each lifetime includes 12 warm opens, 48 timed application keystrokes, 60 Down keys, 30 wheel steps, five inventory edits and a 1.2 second idle interval. Open time requires X focus and a populated image. The icon sample waits for the fixture color. Event times end when IPC reflects the input. Active CPU covers typing, deletion and navigation inside the WM. The disabled-start run also asserts that the file cache was never created. Times in milliseconds show median / p95 where shown. Memory and CPU are medians.

| Metric | 0.23.4 | 0.23.5 on | 0.23.5 off |
| --- | ---: | ---: | ---: |
| WM ready | 69.73 | 81.47 | 71.50 |
| First open | 3.22 | 3.02 | 2.91 |
| First icon | 4.72 | 5.09 | 3.75 |
| Warm open | 1.45 / 2.00 | 1.31 / 1.77 | 1.15 / 1.76 |
| Warm icon | 1.56 / 2.25 | 1.41 / 2.05 | 1.26 / 1.89 |
| Application keystroke | 0.85 / 1.44 | 0.65 / 1.19 | 0.58 / 1.01 |
| Down | 0.70 / 2.06 | 0.53 / 1.13 | 0.39 / 0.93 |
| Wheel | 0.65 / 1.77 | 0.46 / 0.95 | 0.36 / 0.91 |
| Entry refresh | 4.65 / 8.58 | 5.36 / 9.15 | 5.46 / 9.28 |
| Closed RSS, MiB | 26.82 | 29.46 | 27.18 |
| Open RSS, MiB | 28.36 | 31.18 | 28.57 |
| CPU time, ms | 70.00 | 90.00 | 60.00 |
| Active CPU, % of one core | 50.67 | 89.21 | 60.67 |
| Idle CPU, % of one core | 0.00 | 0.00 | 0.00 |

### Native applications

Five processes per app and build. Each cell shows the median before → after. Start measures process creation through the first nonuniform painted sample. Response measures six X Expose requests per process through restored pixels. The idle sample lasts 400 ms per process. Idle numbers sum the five tick counts. Fake or absent device services keep the comparison repeatable.

| App | Start, ms | Expose, ms | RSS, MiB | Idle ticks |
| --- | ---: | ---: | ---: | ---: |
| Settings | 31.24 → 33.23 | 1.87 → 2.83 | 18.60 → 22.09 | 0 → 0 |
| Audio | 32.60 → 33.70 | 1.39 → 1.41 | 23.28 → 23.67 | 1 → 0 |
| Network | 51.12 → 45.57 | 1.76 → 1.51 | 22.71 → 23.09 | 0 → 0 |
| Bluetooth | 41.31 → 28.27 | 1.60 → 1.44 | 22.68 → 22.52 | 0 → 0 |

### Generated collections on SSD and HDD

Each drive held a new, isolated home fixture with 20,000 generated project filenames in 100 folders and two unique PDF names. The profile and SQLite cache were on SSD. One WM lifetime per row. Old readiness uses the first matching result from the legacy snapshot. New readiness waits for the writer’s Ready status. The first result can precede completion. Initial CPU and RSS include WM startup. First query is the first timed six-key search for a different name after readiness. Warm figures are median / p95 across 16 alternating six-key queries. Increment measures creation through appearance in an already open search. Deletion was also checked.

| Device and build | First hit, ms | Ready, ms | CPU, s | RSS, MiB | First query, ms | Warm, ms | Increment, ms | Resting index, MiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| NVMe 0.23.4 | 99.25 | 99.26 | 0.1 | 42.14 | 15.645 | 13.88 / 15.44 | — | — |
| NVMe 0.23.5 initial | 170.57 | 1203.28 | 0.99 | 36.61 | 7.428 | 2.74 / 6.30 | 84.25 | 10.68 |
| NVMe 0.23.5 reuse | 75.27 | 75.45 | 0.07 | 30.42 | 10.976 | 2.81 / 7.59 | 97.22 | 10.7 |
| HDD 0.23.4 | 87.49 | 87.5 | 0.11 | 36.65 | 13.629 | 13.63 / 15.28 | — | — |
| HDD 0.23.5 initial | 187.75 | 1308.61 | 1.08 | 36.66 | 2.602 | 2.87 / 5.48 | 93.74 | 6.79 |
| HDD 0.23.5 reuse | 104.41 | 104.59 | 0.1 | 35.36 | 7.155 | 4.03 / 5.58 | 114.16 | 6.81 |

In table order, whole-device read-sector deltas during warm searches were 0, 0, 0, 0, 0, 0. Process read-byte deltas were 0, 0, 0, 0, 0, 0. The largest live cache snapshot including WAL and auxiliary files was 16.21 MiB. The two-second closed idle samples registered 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 CPU seconds.

First use pays for persistence and watch registration. The repeat query figures include XTEST and IPC. The fixtures were recently created, so the OS page cache was warm even on the first query. No cache flush, forced spin-down or physical cold-seek test was performed. The physical HDD fixture establishes response on that device under these conditions. It cannot predict a sleeping disk, an uncached collection or a full personal profile. Sector counts also include unrelated host activity. Searches can still touch a device to check matching paths when enabled.

### Reading the trade-offs

Warm median lookup on the HDD fixture fell from 13.63 ms to 2.87 ms in the first indexed session and 4.03 ms after reopening the cache. The first database build took 1.31 s and 1.08 CPU seconds on that fixture. The different absolute fixture path lengths also affect database size. The initial scan can take much longer with large real profiles.

Application keystrokes and warm opening improved in both configurations. Enabling the index added about 2.6 MiB of open WM RSS and 30 ms of CPU time compared with the disabled workload. The active percentage describes a short, uninterrupted input burst. Desktop-entry refresh took slightly longer in both new configurations. Network and Bluetooth startup improved in this service-unavailable sample. Settings gained about 3.5 MiB RSS and its median exposure response rose by about 1 ms with the new controls and buffered rendering. These measurements do not establish physical display latency.

## Verification and issues found

- The full CTest suite passed 54/54 under Xvfb in 186.45 seconds. The Make suite also drives separate live tests. The Make environment had no outer display for a wallpaper subcase, covered by CTest. A named XRandR monitor subcase could not run on this Xvfb. Real monitors remain a physical check.
- Applications passed 68 integration checks and launcher frames passed 31 checks. The 31 launcher behavior checks cover submission and workspace context. The live mode test checks 40 switches with stable windows, geometry and descriptor count and verifies a disabled restart. Window stacking and focus passed 183 live checks and 86 post-restart checks. Installer tests passed 25 mocked scenarios covering preflight, refusal, uninstall and build separation.
- The index fixture covers local and network mount classification, home, additional roots, duplicate paths, exclusions, symlinks, access, UTF-8, rapid superseding queries, rename, movement, deletion, simulated removal and reconnection, persistent reuse and explicit rebuilding. It pauses during traversal of a 3,000-file fixture and checks the kernel watch list. XTEST checks open results, app-only fallback suppression, application installation, database timestamp and inode, live resume, explicit size and multiline editing. A separate Settings test runs the real switch through the matching kohikoctl.
- The old Settings click test targeted the previous mode selector. It failed after the radio control was introduced. The updated test clicks Adaptive and checks both the profile and running WM. A path validation test initially supplied the prohibited top-level temporary directory. It now uses a permitted synthetic child. Repeated picker opens uncovered an X11 error during display initialization. The modal picker now shares its parent display and passed a 20-open stress run.
- A timed Open With click occasionally arrived before selection was available or remained queued during repaint. The exact cause of the original timeout could not be isolated. The event loop now checks Xlib after drawing before blocking on the socket. The probe waits for the actual selected row to paint. Subsequent runs cover Cancel, Enter, explicit Always and unrelated MIME defaults.
- The audio fixture uses its own Pulse socket, PipeWire runtime and D-Bus PID. BlueZ operations use a simulated bus and NetworkManager checks use disposable service fixtures. The tests never require a change to live network, pairing or sound settings. Profile migration, clipboard ownership, service unavailability, theme and icon changes, the rule chooser and existing Stage 3 dispatch remain in the test scope.

The full Make sequence completed in two parts. The execution session ended with SIGTERM during the native startup test. That test and the remaining audio and tray tests were run again to completion. The first mixer interaction probe skipped because the fixture exposed more than one output. Restricting the private WirePlumber instance to its policy profile left a single virtual sink. Both the external mute → UI unmute check and the slider volume check passed. The virtual setup did not consistently generate a separate default-change toast. Hotplug notification creation, classification and expiry were verified. All eight focused CTest reruns passed after the fixture and mode updates.

Clang ASan and UBSan runs used `-O0 -g1 -fno-omit-frame-pointer -fsanitize=address,undefined` and halted on errors. Leak detection was disabled. The covered targets were TextEdit, FileIndex, AppIndex, IconResolver, LauncherScoring, launcher frame and launch behavior, application/MIME dialogs and native startup with live editing. These checks do not measure long-session memory growth.

The release material includes the measured JSON rows, an automated verification summary and the screenshots. Release validation uses a fresh ZIP extraction, a comparison to Git, staged Make and CMake manifests, the mock installer and staged Xvfb probes. Twenty installed files are checked against the baseline hashes. No user profile, index or original project archive belongs in the source ZIP.

## Deployment and rollback

1. Verify the source ZIP from the directory containing the checksum, then unpack it in a fresh location. Use a test account or a disposable Arch installation first.

   ```sh
   sha256sum -c KohikoDE-Unified-0.23.5.zip.sha256
   unzip KohikoDE-Unified-0.23.5.zip
   cd KohikoDE-Unified
   scripts/install-arch.sh --check
   make -j3 all
   ./kohiko --version
   stage=$(mktemp -d)
   make DESTDIR="$stage" install
   find "$stage" -type f | sort
   ```

2. Stop on a failed preflight. SQLite with FTS5 trigram support is required. The helper queries installed dependencies. It never refreshes repositories, upgrades, downgrades, pins or bypasses checks. Plan any necessary Arch maintenance separately. Leave Xorg and input drivers alone for this release.
3. Review the staged paths, save the previous installation and record which files did not exist. Back up the Kohiko profile, state, placement history, desktop-specific and general MIME preferences, session startup files and any affected service settings. The shipped sample has startup programs. Preserve the existing profile. Set file search off before the first test login if desired.
4. Only on the intended test target, use the reviewed manual `sudo make install` procedure in the [README](../README.md). Log in through the session wrapper. Do not start a second WM on an existing display. The alternative Arch helper has additional user setup steps, including optional Bluetooth agent activation. No installation on the working desktop is part of these tests.
5. To revert, exit the new session. Restore the previous package or recorded 0.23.4 files, remove only staged additions that were absent before, and restore the matching configuration, state and MIME preference backups. Restore any changed user-service choices. The 0.23.5 filename cache is independent of placement history and can be left private and unused. Restoring a profile alone cannot undo overwritten binaries.

## Physical checklist · pending

- [ ] Verify graphical-login input, bindings and workspace switching under Rules and Adaptive. Check maximization, dialogs, restored geometry and placement memory.
- [ ] Check launcher clipping and font size on each connected monitor. Try multilingual input, actual themes, Flatpak and desktop-entry changes. Test both placeholders.
- [ ] With a generated test folder on each chosen local volume, check creation, rename, movement, deletion, exclusions and storage selection. Safely eject and reconnect a removable test drive. Observe the indexing status and real disk activity.
- [ ] Pause mid-index. Confirm application-only results, continued app discovery, no search watches on the drives and no periodic file scanning. Change test files and log out. Verify paused startup, then resume, reconcile and rebuild.
- [ ] Review color contrast, selection, Tab order, clipboard, Ukrainian input and cancelled edits. Check Open With on a disposable file, both one-time and remembered. Test external portal callers separately.
- [ ] In a controlled session check actual PipeWire input, output, streams, mute and hotplug. Test Bluetooth confirmation and errors on a spare device. Check Ethernet, Wi-Fi credentials and connection feedback on a test network. Keep existing production connections untouched.
- [ ] Measure longer idle periods, wake from disk sleep, suspend, resource growth, GPU frame pacing and rollback on the target before broad deployment.
