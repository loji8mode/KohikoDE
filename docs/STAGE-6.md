# Stage 6 · Panel and System UI

Baseline 0.23.5.2 at eccb5d6. Verification uses private profiles and displays. Physical verification of Stage 5.2 remains incomplete.

## Panel and indicators

Each output has a clock reservation centered on its horizontal midpoint. The panel repaints the status bands whose content changes. It gives the clock and power button priority in a crowded panel, compressing workspace cells and clipping docked icons to the available tray area. Occupied workspace labels and activity marks, the active pill and X11 urgency hints are represented separately. The XEmbed container and its original third-party icons stay intact as the parent bar changes.

One worker for all outputs measures utilization from Linux CPU counters at two-second intervals and periodically rediscovers CPU temperature channels. The reader selects package or die channels from AMD or Intel CPU drivers, with CPU control or core readings as fallbacks. The tooltip identifies the channel. Disabling both indicators sleeps the worker and stops its reads. [AMD k10temp documentation](https://www.kernel.org/doc/html/v5.13/hwmon/k10temp.html), [Intel coretemp documentation](https://docs.kernel.org/hwmon/coretemp.html).

The keyboard label reflects XKB group, map and name events and cycles the groups already on the server. Panel settings changes leave that group alone. Clock and hover date formats use strftime. [XKB documentation](https://www.x.org/XKB/).

## Tray, audio and power

Native system icons use the pinned Lucide assets and the Stage 5.2 raster cache. NetworkManager and BlueZ deliver asynchronous snapshots to the existing tray event loops. A visible popup updates its rows on backend events and repaints changed rows when the layout is stable. The panel keeps its output anchor and supports Escape and outside-click dismissal.

Quick Audio follows default sink volume, mute and output selection. Full Audio reuses PipeWire node bindings for device and application stream volume and mute. App icons use available icon-name metadata. Audio service loss clears old bindings and schedules a reconnect. Audio device notifications continue to honor their preferences.

The Power panel uses the existing shutdown, restart and suspend commands. It retains the suspend callback and configured commands.

## Lock clock and date

The lock screen samples the actual wallpaper pixmap within each text region. It scores black and white against linear-light relative luminance and draws a contrasting shadow where portions of the sample have low contrast. The result is cached per output and region. Wallpaper and output geometry changes invalidate the cache. A solid background supplies the fallback.

## Physical review checklist

- Confirm clock centering on each real output with mixed resolutions and scaling. Move the primary tray by changing the primary output and reconnect a monitor with tray applications docked.
- Check workspace contrast with the user's palette and check accessible controls under real tray crowding. Verify original Discord and Telegram tray artwork and click behavior.
- Cycle through the real XKB layouts from the panel and through existing shortcuts. Verify that configuring the panel preserves the selected group.
- Check the AMD or Intel sensor name against the hardware. Turn off both indicators and confirm sampling stops.
- Open the Audio, Network and Bluetooth tray panels. Toggle the real audio sink externally, switch output devices, connect and disconnect a Bluetooth device, and change Wi-Fi. Confirm updates arrive with the panels open.
- Play audio in two real applications and adjust and mute each stream. Verify the other application's stream and the default sink retain their settings.
- Confirm the clock and date over bright, dark and detailed physical wallpapers. Check normal lock-screen privacy and unlock behavior in the existing installation procedure.
- Review the configured power commands before exercising real hardware actions.

The visual gallery uses actual Xvfb windows. Audio uses a private PipeWire graph, simulated playback applications and null sinks. NetworkManager and BlueZ use D-Bus fixtures. The two-output panel comparison uses two Bar instances on one Xvfb screen. Physical monitor hotplug, physical device pairing, Discord and Telegram tray behavior, real power actions, and physical lock rendering were not exercised. The narrow layout prioritizes the clock and power indicator. An overfull tray can clip docked icons and there is no overflow drawer in this release. Bluetooth pairing stays in the full app and the popup follows the paired state reported by BlueZ. Audio percentage expresses the existing PipeWire linear gain scale.

## Performance

Measurements used the Ryzen 3 3200G host, a private 1920×1080 Xvfb screen, and optimized builds. Baseline binaries came from the verified 0.23.5.2 archive. WM startup ended at the first painted panel. Panel latency measured the IPC workspace switch through the corresponding X11 pixel change. Idle CPU and RSS were sampled after the workspace sequence. Each panel configuration had five processes per release. The baseline has no CPU indicators and the table uses the matching first set of runs.

| Median measurement | 0.23.5.2 | 0.23.6 |
| --- | ---: | ---: |
| WM start to panel, ms | 97.56 | 30.63 |
| Workspace request to panel pixels, ms | 1.98 | 1.89 |
| Idle CPU, % of one core | 0.00 | 0.00 |
| Idle WM RSS, MiB | 26.79 | 30.61 |
| Launcher first open, ms | 5.49 | 3.57 |
| Launcher warm open, ms | 1.59 | 1.83 |
| Launcher application keystroke, ms | 0.765 | 0.789 |

Launcher results pool seven isolated runs per release. The new panel added about 3.82 MiB of idle WM RSS and warm launcher open took 0.24 ms longer in this fixture. Startup timing includes X11 connection, initialization and the visible first frame. These runs do not isolate the source of the startup difference.

| 0.23.6 monitoring | Both indicators enabled | Both disabled |
| --- | ---: | ---: |
| Idle WM RSS, MiB | 30.61 | 30.59 |
| Median idle CPU, % of one core | 0.00 | 0.00 |
| Workspace request to pixels, ms | 1.89 | 2.08 |

The idle CPU counter could resolve roughly 0.31 percentage points per 3.2-second sample. Both configurations were below that floor in the measured runs. The enabled configuration read the host's k10temp channel. Fixture tests cover Intel, missing channels and GPU or motherboard exclusion.

External XKB changes reached the panel in 1.02 and 1.19 ms in the two Make fixtures. Live popup updates in the same test suite took a median of 8.70 ms for NetworkManager and 3.45 ms for BlueZ, each across five event-to-pixel samples. The Audio mute command and repaint took 11.58 ms before and 12.49 ms after the private PipeWire restart. The baseline tray popups updated their snapshots on reopening, and the baseline lacked a panel keyboard indicator.

Lock-to-pixels took 2,325 ms in 0.23.5.2 and 2,012 ms in 0.23.6, medians of three runs. This includes existing PAM latency and cannot isolate the renderer. A separate Xvfb probe of 50 uncached readbacks and luminance analyses measured 0.089 ms median per 256×24 region, with a maximum of 1.376 ms. The baseline had no regional analysis. Cached regions skip the readback.

The evidence archive contains the raw panel and launcher samples. Use tests/benchmark_panel.py inside an isolated Xvfb session with KOHIKO_TEST_XVFB=1, the absolute directory containing kohiko and kohikoctl, a before or after label, and an output directory containing before and after subdirectories. The launcher harness is tests/benchmark_launcher.sh.

## Regression and release verification

The new regression coverage exercises centered clock geometry through live preference changes, XKB group bursts and click cycling, CPU counter and sensor selection, rendered wallpaper contrast, a mocked power command, tray docking and live popup pixels, separate PipeWire playback bindings and a private PipeWire restart. The installer safety suite runs mocked package transactions. Release staging uses separate disposable Make and CMake destinations. Installed-file hashes are checked against their pre-test baseline.
