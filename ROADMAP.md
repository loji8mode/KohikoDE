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

The redesigned panel centers the clock on each output, adds optional CPU and XKB status, and presents live tray controls. The lock screen adapts clock and date contrast to the wallpaper. See the [Stage 6 report](docs/STAGE-6.md) for evidence and physical checks.

## Stage 6.1 · Interactive Settings

Clock and date presets, XKB layout management, shortcut editing, startup application selection and wallpaper browsing are covered by the [Stage 6.1 report](docs/STAGE-6.1.md). Physical verification remains a release review step.

## Stage 7 · Screen sharing and UI polish · 0.23.7

The [Stage 7 report](docs/STAGE-7.md) covers panel and lock-screen refinements, compact notifications and workspace focus.

## Stage 7.1 · Native capture compatibility and lock polish

The 0.23.7 relay was retired. Stage 7.1 fixes X11 source metadata, centers lock input text and records the native capture investigation. See the [Stage 7.1 report](docs/STAGE-7.1.md).

## Stage 7.2 · Native Discord capture compatibility

The [Stage 7.2 report](docs/STAGE-7.2.md) covers the verified Telegram enumeration correction, the off-screen feasibility test and the remaining physical picker and receiver checks.

## Stage 8 · Bug fixes, stability and performance

The [Stage 8 report](docs/STAGE-8.md) records pointer-based focus on new windows, panel grouping, tray restart recovery, IPC responsiveness, validation and physical review. Stage 8 awaits user acceptance before website or stable-release work.


### Stage 8.1 · Physical regression fixes and lock-screen privacy

0.23.8.1 addresses the terminal-launch focus regression and protects WM-managed windows and Kohiko notifications while locked. The [Stage 8.1 report](docs/STAGE-8.1.md) distinguishes the physical baseline reproduction from candidate verification. Stage 9 awaits user acceptance.

### Stage 8.2 · Focus consistency and launcher regression

0.23.8.2 keeps the active border through smart-border transitions and applies the pointer focus policy to application startup activation after launcher selection. See the [Stage 8.2 report](docs/STAGE-8.2.md) for the physical baseline and candidate evidence. Stage 9 awaits physical acceptance.

### Stage 8.3 · Unified focus policy and regression prevention

0.23.8.3 unifies focus resolution across map, workspace switching, pointer crossings, drag/resize, presentation changes, output switching and unlock paths, fixing the workspace-switch regression where a pointer moved on another workspace was ignored upon return. See the [Stage 8.3 report](docs/STAGE-8.3.md). The user physically verified and accepted Stage 8.3.

## Stage 9 · KohikoDE 1.0.0 stable release and distribution

Promotes the accepted 0.23.8.3 desktop to stable **1.0.0** with packaging-safe `PREFIX`/`LIBEXECDIR` install support, license installation, `/usr/local` → `/usr` wallpaper migration fallback, Arch Linux `PKGBUILD` and `.SRCINFO`, AUR and signed Pacman repository preparation, historical release preservation inventory, and manually gated GitHub Actions workflows. See the [Stage 9 report](docs/STAGE-9.md).

## Stage 10 · Official website

Standalone React + TypeScript + Vite static site (`kohikode-website`, separate from the desktop source tree) featuring real isolated 1.0.0 screenshots, an interactive browser-based KohikoDE simulation, verified benchmark charts, downloads, documentation, changelog, and light/dark themes prepared for GitHub Pages deployment pending approval.
