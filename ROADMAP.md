# KohikoDE development roadmap

This sequence is a proposed order for the work after unification. Keep each change independently buildable. Run the previous stage's regressions alongside its replacements.

## Stage 1 · Unified desktop

Implemented in 0.23.0. See TESTING.md for the Xvfb checks, real-session gates and retained limitations. Keep one mode selector and one desktop. The first hardware validation should use a separate test login, matching data backups and a rollback plan.

### Installation correction · 0.23.1

The [Xorg incident](docs/INSTALLATION-INCIDENT.md) led to a local-only Arch dependency check and mocked transaction tests. Keep package provisioning outside KohikoDE. Verify physical keyboard and mouse at graphical login on a separate test target before rollout.

## Stage 2 · Floating stacking and transients

Start with `tests/test_floating_stacking_live.sh`, `WindowManager::Arrange`, `NoteRaised`, `RestackTileBelowFloating`, focus and workspace transitions. Record the actual X stack before hiding a workspace, on return, after drag cancellation and after a mode switch. Reproduce a small overlapping utility disappearing behind a larger float. Specify where explicit focus, parent and child relations, fullscreen, scratchpad and modal overlays take priority. Exercise multiple workspaces per output, separate outputs and hotplug. Preserve intentional user raises. Test pixels in the overlap alongside XQueryTree and focus checks.

## Stage 3 · Application inventory and launcher

Measure startup to first usable search, cold and warm, plus idle wakeups. Expand Xdg, DesktopEntry, AppIndex and AppDirWatcher into the common inventory for Settings and the launcher. Cover user installs, XDG paths, Flatpak exports, desktop ID precedence, duplicates and install/remove bursts. Keep indexing and icon decoding off input callbacks. Design asynchronous refresh with cancellation, stale-result rejection and bounded caches. Test theme inheritance, hicolor, missing icons, SVG/raster variants and scale changes before polishing launcher drawing.

## Stage 4 · Native editing and shared controls

Extend UiWidget, UiWindow and popup primitives. Build accessible editable fields with selection, caret navigation, clipboard operations, UTF-8 input and keyboard focus traversal. Add application selectors, palette controls and a color picker. Adopt them incrementally in Settings, Network, Audio and Bluetooth, retaining device workers and interaction during slow operations. Align tray and popup interaction. Verify shutdown with operations outstanding and no background idle redraw loop.

## Stage 5 · Application integration

Consume the Stage 3 inventory. Respect user MIME defaults, desktop IDs, URI handlers and the default browser. Test external URL, file and directory opening, escaping, missing handlers, installation changes and per-user overrides. Never move package-managed desktop entries. Check cross-source autostart identities for different Flatpak IDs, command arguments and intentional multiple instances.

## Stage 6 · Panel and power

Extend BarLayout and Bar with a physically centered clock, readable workspace indicators, icon-based power controls and an updated menu. Make CPU, temperature, memory, GPU and other indicators configurable. Add hover details and unavailable-sensor states. Share widget rendering, cache metrics, bound sampling and redraw only affected regions. Check narrow outputs, tray contention and mixed resolutions.

## Stage 7 · Screen sharing investigation and implementation

Separate individual X11 windows, physical outputs, the root display and logical workspace content in the source model. Test capture behavior for hidden, occluded and unmapped windows before offering workspace capture. Investigate XComposite, XDG Desktop Portal backends and PipeWire transport, consent, revocation and cleanup. Verify the actual source choices available to Discord and other clients. Do not assume a workspace is a monitor or a client accepts arbitrary sources. No nested server or additional WM.

## Stage 8 · Performance and release validation

Track startup, resident memory, CPU time, descriptor growth, X resource counts, frame times and idle redraws at every stage. Profile on the Ryzen 3 3200G, Vega 8 and 16 GB target. Investigate synchronous habit writes, blocking IPC deadlines and launcher scans using measured loads. Repeat real-device, suspend, lock recovery, multi-output, upgrade, rollback and long-running sessions before release.
