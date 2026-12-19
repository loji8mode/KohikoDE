# Stage 5.2 · Rendering quality and desktop notifications

Baseline 0.23.5.1, commit 1cc1b4c. This release retains the Stage 5.1 layout, launcher dimensions, application artwork and configurable palette and typography.

## Native rendering

The old rounding path combined Xlib rectangle fills with integer-coordinate arc fills. Both operations assigned a single color to an entire edge pixel. The old native glyphs quantized control points to integers at the drawing size. This was especially visible on headphone outlines, slider thumbs and switch ends.

Native painters now share a Cairo Xlib surface for each frame. Rounded paths use edge coverage and source-over blending on the X11 drawable. Cairo clips match X11 and Xft clips on scrolling surfaces. Xft continues to use the configured font and fontconfig fallback. Window shapes outline the outer corners of tray panels and notification cards on X11 without a compositor. The outermost window boundary is limited to the X Shape extension's binary mask. Cairo blends the visible interior edges against the palette.

Bundled Lucide SVGs are embedded at a pinned upstream revision. librsvg rasterizes each glyph once per physical pixel size and color in a bounded LRU. They cover media and device controls, connectivity, folders, files and common actions. A physical pixel key incorporates the selected draw size. The PNG, SVG and other paths used for third-party application icons remain in place. The system tray bar icons retain their existing drawing path. [Lucide license](https://lucide.dev/license), [bundled assets and attribution](../third_party/lucide/README.md).

## Notification provider

A read-only check of the physical session asked D-Bus for the owner of `org.freedesktop.Notifications`, obtained its Unix process ID and called `GetServerInformation` on that unique bus owner. The service was Dunst 1.13.2 implementing spec 1.2. That explains why changing Kohiko's own X11 toast did not change external desktop notifications.

Kohiko serves the standard name from its existing WM event loop. It uses a private connection to the session bus, declines to queue for the name and never requests takeover of an existing owner. When the name becomes vacant, Kohiko claims it. No system service, autostart file or Dunst preferences are changed. An existing provider's notifications remain under that provider's control. The Notifications page shows the ownership status when opened. [Freedesktop desktop notifications specification](https://specifications.freedesktop.org/notification/latest/).

Kohiko accepts application identity, title, plain-text body, theme icon and optional inline RGB or RGBA avatar. Card layout provides bounded wrapping, ellipses, close and action buttons, and a bounded bottom-right stack on the active output. Cards do not take keyboard focus. Standard lifecycle signals go to the sender. Replacing and closing a card is scoped to its original D-Bus connection. Expiry wakes at the nearest deadline. Kohiko hides its notification content while its lock screen is up.

Notification text and images are application-controlled. The server validates dimensions, row stride, channel count, alpha and payload length and bounds text, actions, requests and visible windows. Named app images come through the installed icon-theme lookup. Arbitrary paths and URIs sent over D-Bus are ignored. Bodies are literal UTF-8 text and are never parsed as markup. Inline action keys return to their sender. The server does not run commands from notifications.

## Preferences

Kohiko Settings includes desktop and per-app switches, a saved timeout override, preview and restore defaults. Global and per-app changes are applied immediately through Kohiko IPC. A zero override uses the client timeout or a five-second default when the client requests one. Existing preference files remain compatible. Applications are identified by reported desktop ID when available and by a normalized application name otherwise. These labels are supplied by the client, so two clients that report identical fallback names can share a preference. The roster stores the ID and display name in XDG state. It stores no messages, images or action contents. Local Audio device toasts retain their existing native path and observe the notification preferences.

## Visual and physical verification

The gallery shows actual Xvfb windows at original resolution and 5× nearest-neighbor comparisons. The same headphone region contains 2 distinct colors in 0.23.5.1 and 63 in 0.23.5.2, including edge coverage values. The Bluetooth switch sample goes from 3 to 54. Both launchers open at 508×300 in the fixture. Audio uses a private PipeWire graph, Network uses a private NetworkManager fixture and Bluetooth uses a fake BlueZ service. Flameshot and notify-send send real notification requests. The avatar and stacked conversation cards use a representative test D-Bus client. Discord account notifications, physical GPU presentation, mixed-output scaling and device behavior on the running desktop require separate physical-session verification.

## Measured performance

The baseline is the verified optimized 0.23.5.1 build. The new optimized build was measured on the AMD Ryzen 3 3200G host, with a 1920×1080 Xvfb screen, private profiles and no compositor. Results are measurements of the fixture rather than physical presentation timing. RSS includes shared pages. Idle time comes from process ticks and a zero reading means the sample was below that clock's resolution.

### Native applications

Five new processes per app and release. The first painted frame determines startup latency. Expose-to-pixel latency is the median of six observations per process. Idle ticks are summed over five 400 ms intervals. Visible states deliberately use unavailable services for this comparison.

| App | Startup, ms | Expose, ms | RSS, MiB | Idle ticks |
| --- | ---: | ---: | ---: | ---: |
| Settings | 33.67 → 35.25 | 2.92 → 3.08 | 23.03 → 26.83 | 0 → 0 |
| Audio | 45.08 → 41.68 | 1.21 → 1.42 | 25.02 → 26.21 | 0 → 0 |
| Network | 40.57 → 41.58 | 1.24 → 2.01 | 23.90 → 27.73 | 0 → 0 |
| Bluetooth | 39.34 → 40.78 | 1.25 → 1.62 | 23.89 → 24.98 | 0 → 0 |

### Launcher

Five isolated WM lifetimes per release, with 500 fixture desktop entries and 2,000 filenames. Open latency requires focus and populated pixels. Keystroke timings end when the WM reports input through IPC. Each lifetime includes 12 warm openings and 48 timed application keystrokes, plus navigation and scrolling. The CPU total covers the active input burst. Times are medians, with p95 where shown.

| Metric | 0.23.5.1 | 0.23.5.2 |
| --- | ---: | ---: |
| First open, ms | 5.52 | 6.01 |
| Warm open, ms | 1.26 / 2.01 | 1.55 / 2.30 |
| Application keystroke, ms | 0.77 / 1.57 | 0.79 / 1.71 |
| Down key, ms | 0.60 / 1.40 | 0.58 / 1.38 |
| Wheel step, ms | 0.47 / 1.26 | 0.74 / 1.44 |
| Active CPU time, ms | 100.00 | 110.00 |
| Active CPU, % of one core | 86.60 | 85.55 |
| Idle CPU, % of one core | 0.00 | 0.00 |
| Open WM RSS, MiB | 31.54 | 34.46 |
| Closed WM RSS, MiB | 29.55 | 30.00 |

### Applications-only launcher

Five additional fresh processes per release use the same fixture with file search disabled.

| Metric | 0.23.5.1 | 0.23.5.2 |
| --- | ---: | ---: |
| Warm open, ms | 1.27 / 1.65 | 1.51 / 2.40 |
| Application keystroke, ms | 0.58 / 1.05 | 0.71 / 1.31 |
| Active CPU time, ms | 60.00 | 70.00 |
| Active CPU, % of one core | 55.39 | 57.93 |
| Idle CPU, % of one core | 0.00 | 0.00 |
| Open WM RSS, MiB | 28.80 | 31.71 |

### Filename query and index

20,000 generated filenames on each physical fixture device. SQLite state is on SSD with independent caches for 0.23.5.1 and the new initial build. The third row on each device reopens the 0.23.5.2 cache. Each warm number is the median and p95 of 16 six-key queries. The figures include XTEST and result publication. The OS page cache may hold freshly generated metadata. These numbers do not establish cold-drive or spin-up latency.

| Device | Release | Index ready, ms | First query, ms | Warm query, ms | Create update, ms | Resting cache, MiB |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| NVMe | 0.23.5.1 initial | 1406.47 | 5.205 | 3.85 / 6.58 | 88.16 | 10.68 |
| NVMe | 0.23.5.2 initial | 1231.34 | 7.023 | 3.46 / 4.86 | 85.64 | 10.68 |
| NVMe | 0.23.5.2 reuse | 83.7 | 6.301 | 3.32 / 7.69 | 89.05 | 10.70 |
| HDD | 0.23.5.1 initial | 1239.31 | 5.461 | 2.73 / 5.11 | 85.76 | 6.79 |
| HDD | 0.23.5.2 initial | 1321.6 | 5.109 | 3.16 / 4.85 | 84.84 | 6.79 |
| HDD | 0.23.5.2 reuse | 102.04 | 6.192 | 4.07 / 6.05 | 89.92 | 6.81 |

The added rendering work costs about 0.29 ms in median warm launcher openings and about 2.9 MiB of open WM RSS in these fixtures. The median application keystroke took 0.79 ms with file search enabled and 0.71 ms with it disabled. Neither idle run registered CPU ticks at the sample resolution. File cache size and reconciliation results are recorded above. The visual evidence includes the raw measurements and the separate seven-run launcher checks.

## Regression coverage

The full Make suite and all 56 Xvfb CTest cases passed. The installer passed 25 mocked cases. The focused live notification test checks another provider's ownership, handoff, capability reporting, sender isolation, stacking, actual X11 focus, action and close signals, timeouts, image validation, block preferences and lock-screen privacy. The pixel test checks antialiasing, clipping and raster cache keys. The Audio probe counts actual notification windows independently of other X11 resources and checks that device transitions still make no external notification method calls.

Focused Clang ASan and UBSan runs passed for notification rendering and delivery, the X11 drawing probe, native application and Settings integration, and launcher frames. Leak detection was disabled for these runs. Release verification compares the extracted ZIP against Git, builds from the extraction, stages both build systems to disposable destinations and tests the staged binaries.
