# KohikoDE development roadmap

This sequence is a proposed order for the work after unification. Keep each change independently buildable. Run the previous stage's regressions alongside its replacements.

## Stage 1 · Unified desktop

Implemented in 0.23.0. See TESTING.md for the Xvfb checks, real-session gates and retained limitations. Keep one mode selector and one desktop. The first hardware validation should use a separate test login, matching data backups and a rollback plan.

### Installation correction · 0.23.1

The [Xorg incident](docs/INSTALLATION-INCIDENT.md) led to a local-only Arch dependency check and mocked transaction tests. Keep package provisioning outside KohikoDE. Verify physical keyboard and mouse at graphical login on a separate test target before rollout.

The user confirmed working physical keyboard and mouse after installing 0.23.1 and rebooting.

## Stage 2 · Window management and placement · 0.23.2

Implemented geometry-based floating order, shared focus and input targeting, modal and transient handling, reversible per-axis maximization, fullscreen and iconification. Added persistent manual floating sizes, independent Adaptive preferences, scoped editing and automated restart tests. See [validation](TESTING.md) and the [Stage 2 report](docs/STAGE-2.md). Physical multi-output, hardware input and GPU testing remain release checks on a separate test system.

## Stage 3 · System integration · 0.23.3

Implemented shared XDG and Flatpak discovery, cache invalidation, MIME and URI dispatch, Default Applications, Open With, X11 session environment propagation and portal backend selection. See the [technical report](docs/STAGE-3.md). The user reports that all eight Stage 3 physical checks passed, including Telegram and Discord links in Zen.

## Stage 4 · Launcher design and rendering

Implemented in 0.23.4. The launcher shares the Stage 3 inventory, uses Unicode search, loads visible icons asynchronously, and buffers X11 drawing. See the [launcher report](docs/STAGE-4.md). The user reported nine of ten physical checks passed. Slow file search and the large default size led to the Stage 5 follow-up.

## Stage 5 · Native applications and personal search

Implemented in 0.23.5. Compact dimensions, a persistent filename index, an immediate applications-only switch, shared editing, native color and Open With dialogs and device UI changes are covered in the [Stage 5 report](docs/STAGE-5.md). Real desktop, hardware and third-party portal verification remain separate. Further work includes richer accessibility support and broader device coverage.

## Stage 5.1 · Native visual redesign

The approved direction brings proportional text, compact device controls, graphical search locations and anchored tray panels to 0.23.5.1. See the [Stage 5.1 report](docs/STAGE-5.1.md) for evidence and remaining physical verification.

## Stage 5.2 · Rendering and notifications

Native controls use Cairo paths and cached Lucide icons. Kohiko serves desktop notifications on the session bus with live per-app settings. See the [Stage 5.2 report](docs/STAGE-5.2.md).

## Stage 6 · Panel and power

Extend BarLayout and Bar with a physically centered clock, readable workspace indicators, icon-based power controls and an updated menu. Make CPU, temperature, memory, GPU and other indicators configurable. Add hover details and unavailable-sensor states. Share widget rendering, cache metrics, bound sampling and redraw only affected regions. Check narrow outputs, tray contention and mixed resolutions.

## Stage 7 · Screen sharing investigation and implementation

Separate individual X11 windows, physical outputs, the root display and logical workspace content in the source model. Test capture behavior for hidden, occluded and unmapped windows before offering workspace capture. Investigate XComposite, XDG Desktop Portal backends and PipeWire transport, consent, revocation and cleanup. Verify the actual source choices available to Discord and other clients. Do not assume a workspace is a monitor or a client accepts arbitrary sources. No nested server or additional WM.

## Stage 8 · Performance and release validation

Track startup, resident memory, CPU time, descriptor growth, X resource counts, frame times and idle redraws at every stage. Profile on the Ryzen 3 3200G, Vega 8 and 16 GB target. Investigate synchronous habit writes, blocking IPC deadlines and launcher scans using measured loads. Repeat real-device, suspend, lock recovery, multi-output, upgrade, rollback and long-running sessions before release.
