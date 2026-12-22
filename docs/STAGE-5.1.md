# KohikoDE Unified 0.23.5.1 · Native visual redesign

This release implements the approved Stage 5.1 design on the 0.23.5 baseline at c8052af. The review gallery paired the proposal with captures of the old UI. The release evidence compares those captures with the running 0.23.5.1 applications on isolated Xvfb displays.

## Native appearance

- Settings has category symbols, page headings, grouped controls and a window-management choice that shows Rules and Adaptive together. Advanced tiling and search settings expand in place. The schema, legacy keys, writable rule blocks, existing configuration values and user defaults remain available.
- **Launcher & Search** lists home, eligible local volumes and custom directories. Add or remove locations and exclusions and enable individual locations. The folder picker offers an editable path, location shortcuts, keyboard browsing and a Select Folder action. Press Enter in the path field to open the entered folder. Choose a row and use Right or a second click to enter it. The dialog reads a single directory on a worker. Its visible list is bounded to 2,048 folders and 12,000 inspected entries. Use path entry to reach a folder outside that range.
- The file-search toggle still saves only its own value and takes effect immediately. Other edits wait for Save. The index status, Rebuild control, private filename database and disabled-state index retention work as in Stage 5.
- Audio groups output, input, playback streams and advanced controls. Volume and mute use the same PipeWire nodes, with an icon mute button and a value readout. Bluetooth groups connected, paired and nearby devices. Devices expose quick actions and batteries when BlueZ reports them. Network presents active networks first and supports inline connection actions, separate details and secured-network authentication. Existing Stage 2 window-size preferences take precedence over these apps’ preferred sizes. Tiled geometry remains controlled by the WM.
- The launcher retains its monitor-based compact size, title and result focus, async icon loader, application ranking, independent filename index and keyboard navigation. File and folder rows have different symbols and a separate path line. Application rows retain their original icons and have no redundant type label or shortcut footer.
- The color chooser stores the HSV plane and hue strip as reusable X pixmaps for drag updates. The candidate and original swatches sit alongside numeric fields. Open With shows the target, compatible application icons, current default and selected item. Just Once is the primary action and Always uses Stage 3 MIME association logic.
- The password prompt has a focused masked input and separate Cancel and Connect actions. Bluetooth adds a native pairing confirmation. The pairing agent remains responsible for device-supplied code exchanges and authentication. Native toasts show a source and an action or device symbol with the existing lifetime and placement behavior.

## Shared controls and customization

UiTheme derives surfaces, hover, selection and text from the existing bar palette and native field and border colors. Default and fallback colors are built in. State determines the style of buttons, switches, sliders, icon buttons and text inputs. Keyboard focus appears independently of the selected device. The three tray panels share the same drawing and keyboard code, open alongside their tray icons and fit within the anchoring XRandR output, falling back to the X screen. Dismiss them with Escape or an outside click. Their event handling shares the tray's poll loop with backend events. No compositing manager is required.

Noto Sans is preferred through Fontconfig, followed by the local sans-serif fallback. No font is downloaded or bundled. Noto Sans is available under the SIL Open Font License. The existing Font class supplies per-code-point fallback, including Cyrillic. Heading, body and secondary roles use distinct default sizes. A custom general.font continues to be respected. The shipped 0.23.5 monospace pattern is treated as the automatic legacy default for native windows. Users who deliberately selected that exact pattern can set ui.font to the same value to retain it. Existing settings are left on disk. Technical fields remain editable with the user's chosen native font. Hex values and temporary paths keep their textual representation.

The small native outline symbols are original project artwork under the repository's MIT license. Theme icons and third-party application artwork come from existing system and application icon sources, with their respective licenses. The project adds no new icon asset dependency. The system tray icons and top panel drawing remain the same as 0.23.5.

## Differences from the approved mockups

| Surface | Shipped behavior |
| --- | --- |
| Palette and fonts | Captures use the existing Kohiko palette. Custom configuration drives colors. The explicit UI font selector accepts a Fontconfig pattern alongside the automatic fallback. |
| Settings | Existing sidebar category names and all advanced settings were retained. The heading and search field share the top row to provide space for the full category list. File and volume lists reflect the active profile and detected local mounts. |
| Device apps | Defaults are compact. Existing detail controls remain accessible in a second column on wide windows and through scrolling on narrow windows. PipeWire and device capabilities determine which sound, battery and network states appear. |
| Bluetooth pairing | The native prompt confirms the user's intent to pair. System agent requests supply any hardware-dependent code. |
| Launcher | Results occupy the space reserved for footer hints in the mockup. Application results omit the illustrative App tags. |
| Tray panels | Audio, Bluetooth and Network panels use compact status headers without window chrome. They are snapshots taken on open. Reopen a panel for newly reported external state. Audio slider changes update the readout within the open panel. |
| Folder chooser | The list includes accessible real local folder names instead of fixed fixture places. Folder availability follows the existing search path policy. |
| Open With | Existing application dispatch and MIME scope remain. Apps or scripts can invoke the native chooser through kohiko-open --ask. External GTK or portal clients continue to use their configured provider. |

## Verification environment

Xvfb, isolated XDG profiles, a private PipeWire graph, fake BlueZ and mock NetworkManager provide repeatable UI and interaction states. These captures are visual verification against fixtures. Full desktop and device behavior still needs physical verification. Device states, application handlers, names, paths and pairing prompts in the gallery use synthetic data.

Installation preflight and package behavior are unchanged. See [the installer incident](INSTALLATION-INCIDENT.md) and [deployment instructions](../README.md#install-and-start). The installed WM reported 0.23.4 and the twenty recorded installed-file hashes were checked before and after the work.

## Physical verification checklist

- Confirm login input, focus, stacking, modes and remembered native window sizes.
- Check controls at multiple window sizes and on each real display. Review type, Ukrainian input, fallback glyphs and a custom theme.
- Right-click each native icon with the tray at different screen edges. Check keyboard, outside click and the main application entry. Exercise real volume, paired batteries, scanning, connection and password states using a safe test setup.
- Add a generated folder and exclusion on each chosen disk. Pause, restart and resume file search. Check watcher behavior, clip long names and verify file, folder and application icon distinctions.
- Choose a file once and set a default on a disposable profile. Compare the external portal behavior separately. Review both the color picker and pairing confirmation.
- In a test installation, review and confirm rollback using the prior stage, profile snapshots and staged file manifest.

## Safe staging and rollback

Verify the source checksum from its containing directory, unpack the ZIP and run the package preflight in check mode. Compile with Make or CMake and stage with a temporary DESTDIR before deployment. Use an isolated test installation. Back up the prior binaries and the configuration, data, cache policy and MIME preferences. Record any additions in the staged manifest. To roll back, exit the new session, restore the previous files and matching preferences, and remove only new files recorded in the manifest. Avoid combining an installation test with package upgrades.


## Measured performance

The baseline is the verified optimized 0.23.5 build. The new optimized build was measured on the same host, with a 1920×1080 Xvfb screen, private profiles and no compositor. Results are measurements of the fixture rather than physical presentation timing. RSS includes shared pages. Idle time comes from process ticks and a zero reading means the sample was below that clock's resolution.

### Native applications

Five new processes per app and release. The first painted frame determines startup latency. Expose-to-pixel latency is the median of six observations per process. Idle ticks are summed over five 400 ms intervals. Visible states deliberately use unavailable services for this comparison.

| App | Startup, ms | Expose, ms | RSS, MiB | Idle ticks |
| --- | ---: | ---: | ---: | ---: |
| Settings | 29.50 → 36.77 | 2.46 → 2.40 | 22.14 → 23.02 | 0 → 0 |
| Audio | 33.35 → 42.30 | 1.29 → 1.06 | 23.75 → 25.06 | 0 → 0 |
| Network | 42.28 → 38.87 | 1.42 → 1.48 | 23.11 → 23.93 | 0 → 0 |
| Bluetooth | 28.70 → 38.51 | 1.69 → 1.62 | 22.52 → 23.94 | 0 → 0 |

### Launcher

Five isolated WM lifetimes per release, with 500 fixture desktop entries and 2,000 filenames. Open latency requires focus and populated pixels. Keystroke timings end when the WM reports input through IPC. Each lifetime includes 12 warm openings and 48 timed application keystrokes, plus navigation and scrolling. The CPU total covers the active input burst. Times are medians, with p95 where shown.

| Metric | 0.23.5 | 0.23.5.1 |
| --- | ---: | ---: |
| First open, ms | 3.54 | 4.62 |
| Warm open, ms | 1.27 / 4.24 | 1.31 / 1.92 |
| Application keystroke, ms | 0.89 / 2.60 | 0.91 / 1.76 |
| Down key, ms | 0.57 / 1.25 | 0.65 / 1.41 |
| Wheel step, ms | 0.47 / 1.11 | 0.49 / 1.15 |
| Active CPU time, ms | 100.00 | 100.00 |
| Active CPU, % of one core | 82.75 | 71.88 |
| Idle CPU, % of one core | 0.00 | 0.00 |
| Open WM RSS, MiB | 31.16 | 31.79 |
| Closed WM RSS, MiB | 29.46 | 29.67 |

### Filename query and index

20,000 generated filenames on each physical fixture device. SQLite state is on SSD with independent caches for 0.23.5 and the new initial build. The third row on each device reopens the 0.23.5.1 cache. Each warm number is the median and p95 of 16 six-key queries. The figures include XTEST and result publication. The OS page cache may hold freshly generated metadata. These numbers do not establish cold-drive or spin-up latency.

| Device | Release | Index ready, ms | First query, ms | Warm query, ms | Create update, ms | Resting cache, MiB |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| NVMe | 0.23.5 initial | 1210.78 | 4.051 | 2.92 / 5.33 | 84.1 | 10.68 |
| NVMe | 0.23.5.1 initial | 1340.82 | 4.614 | 2.92 / 4.34 | 85.72 | 10.68 |
| NVMe | 0.23.5.1 reuse | 95.89 | 5.779 | 2.56 / 3.80 | 90.45 | 10.70 |
| HDD | 0.23.5 initial | 1330.72 | 6.695 | 2.97 / 5.08 | 108.15 | 6.79 |
| HDD | 0.23.5.1 initial | 1278.22 | 5.281 | 2.96 / 6.53 | 95.88 | 6.79 |
| HDD | 0.23.5.1 reuse | 119.6 | 8.769 | 3.18 / 6.47 | 93.12 | 6.81 |

Warm launcher and application search medians moved by hundredths of a millisecond in this fixture, with lower p95 times. First open took about 1.1 ms longer. The open WM used another 0.63 MiB. The new search field, text face and secondary text rendering add small drawing and font-cache costs. The larger native apps gained about 0.8–1.4 MiB RSS. Settings, Audio and Bluetooth startup took 7–10 ms longer while Network was faster in this sample. Loading proportional font faces and their fallback data adds startup work, and the one-sample-per-launch test also includes scheduler and X server variance. The idle measurements stayed below one tick. This comparison did not isolate the per-face costs.

Warm filename search stayed in the same range. Indexing initial time and update latency vary between the single-run device samples. The index query, directory scan, watch and scoring implementations were kept from 0.23.5. The new launcher rendering path adds secondary text and vector glyphs after results arrive.

## Test results

- The full Make sequence exited successfully. The full isolated CTest suite passed 54/54 in 197.58 seconds. One physical-monitor subcase was skipped because Xvfb did not supply its expected connector. A wallpaper test that requires an outer display ran under CTest.
- Focused runs passed 70 application integration checks, 31 launcher frame checks, 36 tray interaction checks, 20 fake Bluetooth responsiveness checks and 25 mock installer scenarios. The audio test verified virtual sink mute, slider and notification behavior. Native startup verified live palette changes, clipboard editing and the file-search switch. The Rules and Adaptive mode, stacking, placement and session tests ran as part of the full suites.
- Clang AddressSanitizer and UndefinedBehaviorSanitizer covered text editing, file indexing, tray repaint, notifications, launcher frames, Settings, folder and MIME dialogs and native startup. Leak detection was disabled for these probes. A fixture restart once exited early enough to invalidate an idle sample. The revised Bluetooth probe checks process liveness and reports read failures. The repeat passed with a live process and registered zero CPU ticks.
- Use the evidence ZIP for the actual comparison gallery, screenshots, machine-readable measurements, checksum summary and per-suite results.
