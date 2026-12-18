# KohikoDE Unified 0.23.4 · Launcher

19 December 2026 · Compared with 0.23.3 at `22676fa`

The user reported all eight physical checks passing on 0.23.3, including Telegram and Discord opening Zen. All 0.23.4 desktop tests used disposable Xvfb sessions. The installed WM was left in place.

## Who owns Open With?

The repository has no graphical Open With window. `kohiko-open` is a command-line program. Default Applications is a page of Settings. The window-rule chooser edits placement rules.

The installed session preference at `/usr/local/share/xdg-desktop-portal/kohiko-portals.conf` selects GTK first. The installed backend advertises AppChooser. Its embedded `appchooserdialog.ui` has the reported Open With title, a GtkListBox, Cancel and Open buttons and no remember toggle. This is a close match. The local PCManFM/libfm chooser definition instead has an optional set-default control. No window ID or process trace was available from the original observation, so a particular caller cannot be confirmed.

The GTK dialog belongs to the backend. The [OpenURI portal](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.OpenURI.html) also lets callers request an explicit choice. A last choice supplied to a portal is distinct from a user MIME default. Switching a backend would affect other applications and would not by itself implement a saved association. No third-party file or portal policy was changed. There is no additional KohikoDE dialog or modified dialog screenshot.

Use **Settings → Default Applications** to save a supported type. For other types, list the handlers and substitute a returned desktop ID for the example. Pick one of the last two commands.

```sh
kohiko-open --list ./notes.txt
kohiko-open --with org.example.Editor.desktop -- ./notes.txt
kohiko-open --with org.example.Editor.desktop --remember -- ./notes.txt
```

The second line is **Just Once**. The last line is **Always**. It persists a user-level association after launch succeeds. If writing preferences fails, the program reports the error and the application may already be open. Inspecting a list never saves a choice. A separate process verifies the saved association. No reboot was performed.

## Launcher findings and changes

| 0.23.3 finding | 0.23.4 implementation |
| --- | --- |
| The WM created the launcher once, but its application data waited behind the entire home scan. Refreshing an open view could redraw old data indefinitely. | The worker publishes applications first, then home files. Completion wakes the X11 event loop. Existing windows, fonts and query state survive application changes. |
| Disk metadata contained resolved icon paths. Only the prefix containing the theme index was searched. An inherited exact size could beat a child theme. | AppIndex v5 stores raw icon names, localized names and original names. The shared resolver applies each theme index across XDG roots, checks physical sizes and scaled directories, then follows inheritance, hicolor, unthemed icons and pixmaps. No desktop entries move. |
| Imlib2 decoded the first occurrence on the drawing thread, stretched images into a square, used a one-bit mask and retained pixmaps indefinitely. | A worker starts on demand, decodes the visible batch and sleeps between requests. Cairo handles PNG, librsvg handles SVG and GdkPixbuf handles XPM where available. Alpha is blended into the backing pixmap. The theme lookup also serves application selectors and size-aware tray lookups. |
| The caret, Expose, navigation and edits all cleared the entire window. Negative bottom padding let the renderer draw beyond the navigable rows. | A single viewport calculation controls scrolling, keyboard selection, clipping and resize. Xft draws text offscreen. A single blit presents completed rows. Expose reuses the frame. The caret changes two columns without shifting text. |
| Byte-wise lowercasing missed Unicode names. Popularity was recomputed per key. Long descriptions matched unrelated short queries. Ctrl+U left stale results. | GLib case folding and compatibility normalization run once per field and once per query. Original names, desktop IDs, executable basenames, keywords and generic names participate. Name exact and prefix matches get separate ranking bands. Secondary metadata requires contiguous matches. Shortcuts, history, acronym search, ASCII typo matching, URL handling and containing folders remain available. |

The worker keeps at most 128 decoded entries. At the largest 56-pixel size this is about 1.53 MiB of ARGB pixel data plus current and pending visible images, decode scratch space and object overhead. Requests supersede older viewports. Icons sharing a path and size share the decoded image. Missing and corrupt icons use a built-in four-square mark. Inotify tracks consulted theme directories, GTK 3 settings, absolute image parents and resolved symlink target directories. An event invalidates the resolver and raster cache together. There is no polling timer or new launcher service.

## Measurements

Seven alternating runs of each optimized Make binary on the Ryzen 3 3200G used 1920×1080 Xvfb without a compositor. Each new WM used an empty cache, 500 mock applications, 48 shared 96-pixel PNGs and 2,000 home files. Filesystem pages could be warm. The preserved 0.23.3 binary was measured before implementation, then measured again alongside 0.23.4 using the final harness. Values below are medians and nearest-rank 95th percentiles. For seven observations the tail is the largest sample.

| Measurement | 0.23.3 median | 0.23.3 p95 | 0.23.4 median | 0.23.4 p95 |
| --- | ---: | ---: | ---: | ---: |
| WM start to ready, ms | 77.98 | 84.53 | 83.38 | 89.36 |
| First open to focused frame, ms | 16.75 | 19.52 | 3.73 | 5.03 |
| First open to sampled icon, ms | 17.05 | 19.69 | 5.71 | 6.44 |
| Warm open to focused frame, ms | 4.44 | 8.28 | 1.52 | 2.09 |
| Warm open to sampled icon, ms | 4.57 | 8.39 | 1.68 | 2.27 |
| Typing, ms per key | 3.59 | 4.99 | 0.81 | 1.37 |
| Down arrow, ms per step | 0.77 | 1.24 | 0.60 | 1.42 |
| Wheel, ms per step | 0.32 | 0.77 | 0.56 | 0.91 |
| Edited entry to cache replacement, ms | 6.61 | 9.73 | 5.53 | 9.51 |
| WM CPU time for input workload, ms | 310.00 | 350.00 | 70.00 | 100.00 |
| Busy WM, % of one core | 85.63 | 88.88 | 59.49 | 75.52 |
| Open idle WM, % of one core | 0.00 | 0.83 | 0.00 | 0.00 |
| WM before first open, KiB | 24,456 | 24,544 | 27,516 | 27,616 |
| WM after input, KiB | 26,728 | 26,784 | 29,080 | 29,184 |

Cold here means first launcher activation in a fresh WM after the application cache exists and a 250 ms settling period. It includes first image loading. WM start is reported separately. A focused, nonuniform result region is the first usable frame proxy. Sampling the red PNG immediately afterward includes a second X round trip. Each lifetime then contributes 12 warm opens, 48 typed letters, 60 Down keys, 30 wheel events and five in-place desktop edits. XTEST to observed IPC state includes test and scheduling overhead. The refresh metric ends at atomic cache publication, before display. The live test separately verifies visible updates.

The active CPU interval includes deletion of typed queries. Process CPU counters have tick granularity. Idle samples span 1.2 seconds with the launcher visible. A zero median means no additional tick was observed in the median sample. The launcher runs inside the WM, so RSS includes all WM components and shared libraries. The measurement excludes X server memory.

Median first-open time fell by about 78%, warm-open time by 66% and typing response by 77%. The input workload used 240 ms less WM CPU time. Median WM startup rose by 5.4 ms, wheel response by 0.23 ms and RSS by approximately 3.0 MiB before opening and 2.3 MiB after the workload. Down-arrow p95 also increased. These samples support the earlier first paint and reduced typing cost. They do not show an improvement in every operation.

## Screenshots

These are direct X11 captures of the release build. The search for `zen` ranks Zen Browser first. A lower-ranked subsequence in another application name remains possible.

![Launcher with the application inventory](images/launcher.png)

![Zen Browser selected after typing zen](images/search.png)

![Kohiko tools and files in the disposable profile](images/tools.png)

## Tests and limitations

| Coverage | Automated result |
| --- | --- |
| Full Make suite and CTest | Passed. 52 of 52 CTest cases in 177.75 seconds. Includes Rules, Adaptive, live mode changes, 161 placement checks and 269 stacking and restart checks. |
| Search and discovery | 28 scoring checks, 16 resolver checks, 13 application index checks, 15 watcher checks and 27 desktop entry checks. |
| Launcher | 20 Xvfb frame checks and 31 launch, focus and workspace checks. Eight visible rows sharing one PNG decoded it once. Fifteen close and reopen cycles did not increase that count. |
| System integration | 51 checks with a private D-Bus, mock applications and Settings. Includes one-time selection, remembered file handler after a fresh process, missing application, malformed configuration and preservation of unrelated defaults. |
| Installer | 25 mocked cases including detection of an install recipe in an ordinary build. No system package operations. |
| Clang ASan and UBSan | Passed the scoring, icon and index binaries, frame checks, launcher live suite and application integration. Leak detection was disabled. |

Make ran the live tests on their own displays and skipped one standalone wallpaper rendering check without an outer display. CTest exercised it under an outer Xvfb. The check requiring a connector named `default` could not run on this virtual output. The private audio graph passed connect and disconnect checks. Its optional default-output notification was not seen on these virtual sinks.

- One paired benchmark attempt stopped before the WM started because the X server refused the second connection. On this host, xvfb-run processes options in order. A trailing fixed display number overwrote automatic selection, and the wrapper signals the old server without waiting for exit. The exact server exit reason was unavailable. The benchmark, launcher and application wrappers now use automatic allocation alone. Partial data was discarded and both versions were measured again.
- After that wrapper adjustment the affected CTest cases and frame sanitizer test passed again. One additional combined verification job ended with signal 15 during the application rerun, with no diagnostic in its buffered log. The cause is unknown. Three isolated, unbuffered ASan/UBSan repeats all passed the 51 checks, including two with the same short temporary path layout.
- The initial benchmark included two host Flatpak exports. With the new viewport, the red fixture marker was outside the sampled area. The final harness masks those exports only in its disposable profile and runs the same workload on both binaries.
- The XPM fixture initially hid the system GdkPixbuf loader descriptions. An isolated loader probe reproduced the error. The final fixture exposes only loader and MIME data from the system, and allows rounding of up to two colour levels. Another regression test caught a desktop ID outranking an exact application name. Exact names now take priority.
- A real application list exposed irrelevant matches for “zen” through scattered letters in comments. The focused test covers the corrected ranking. The screenshots show Xvfb sessions with a fresh profile and the system application directories. They contain no user history.
- Physical scaling follows the configured font metrics. There is no independent per-output fractional-scale protocol. The launcher follows GTK 3 settings.ini and the fallback theme. Desktop-specific live theme services that do not write that file are outside this lookup. Use `kohikoctl reloadlauncher` after an unobserved change or if inotify limits are exhausted.
- The home index remains a recursive, manually refreshed background scan. Very large trees can increase memory and filtering costs. The measurements cover a fixed synthetic workload. They do not establish GPU frame timing, performance under a compositor, full hardware latency or long-duration memory stability.

## Safe installation on a test target

Keep the working system available. Verify the archive checksum from its containing directory. Extract into an empty directory on a separate Arch test installation with a recovery console. Run these checks as an ordinary user.

```sh
set -e
sha256sum -c KohikoDE-Unified-0.23.4.zip.sha256
unzip KohikoDE-Unified-0.23.4.zip
cd KohikoDE-Unified
scripts/install-arch.sh --check
stage=$(mktemp -d)
export DESTDIR="$stage"
make -j3 all
./kohiko --version
make install
find "$stage" -type f -printf '/%P\n' | sort
```

Stop if any check fails. The full build uses librsvg, GdkPixbuf and Cairo with Xlib support. The installer only checks installed dependencies. Handle missing dependencies separately through normal coherent system maintenance. Do not partially upgrade Xorg or change drivers for this test.

1. Compare every staged path with the test installation, including paths under /etc and /usr. Save replaced files and modes and record absent paths. Keep the 0.23.3 build. Back up Kohiko config, placement history, floating preferences, session data, launcher history and any MIME preferences before testing.
2. End the test graphical session. Use the owning package workflow for package-managed paths. For an unmanaged test installation, start a fresh shell in the verified build directory without DESTDIR and run `sudo make install` only on that target. See [deployment](../README.md#install-and-start) for the helper's additional setup. Start the next test session through `kohiko-session`.
3. To roll back, exit the test session, restore the recorded 0.23.3 files and modes, and remove only paths previously absent. Restore matching user data if needed after reviewing newer changes. The disposable application cache is rebuilt on a version mismatch. Re-enter the prior session, check the version, inspect defaults and verify launch and placement.

## Physical verification still needed for 0.23.4

- Check graphical login, keyboard, pointer and VT recovery on the test target. Verify the 0.23.4 version, working session wrapper and existing associations.
- Open immediately after login and repeatedly under load. Check focus, first icons, rapid typing, Unicode, Backspace, Ctrl+U, arrows, pages, mouse wheel, selection, Enter and Escape.
- Inspect PNG, SVG, XPM, a real Flatpak, registered AppImage, missing image, local override and renamed icon. Change the GTK theme. Install, edit and remove one disposable desktop entry with the launcher open.
- Change font size and monitor geometry. Check mixed displays, scaling, clip edges, long labels, caret, workspace changes, scrolling and framebuffer artifacts with and without a compositor.
- Test one-time and remembered file choices with an isolated user. Recheck after login and reboot. Try Cancel in any external chooser. Confirm Telegram and Discord still open Zen, including an existing browser process.
- Exercise Rules and Adaptive, maximized focus, modal dialogs, learned floating sizes, restart and rollback. Measure long-session CPU, RSS, X resources and GPU behavior before wider deployment.
