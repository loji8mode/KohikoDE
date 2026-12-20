# Stage 7 · Screen sharing and UI polish

KohikoDE Unified 0.23.7 builds on 0.23.6.1 at `9f0b4a6`. The release adds a separately launched X11 source preview and refines the panel and lock screen. All captures in the release evidence are synthetic Xvfb fixtures. The physical Discord preview and receiving-client checks are pending at the user's direction.

## Discord capture investigation

| Where | Observation |
| --- | --- |
| Installed Discord | Arch package `1:1.0.176-2`. The running native client came from the managed stable 1.0.176 application bundle. Read-only inspection found the XFixes cursor and ScreenCast portal strings in that bundle. This establishes compiled code paths. The active backend, selected source, cursor handling and remote result require a real stream. |
| Desktop portal | The installed GTK backend advertises no ScreenCast interface. Kohiko's current portal configuration uses GTK as its default. PipeWire is installed, but the stock Kohiko X11 session supplies no ScreenCast backend for the portal to select. |
| Electron and WebRTC | Electron exposes screen and window sources. With Linux PipeWire delegation it returns a single selected source. WebRTC includes X11 capture paths and optional PipeWire paths. The portal defines monitor, window and virtual outputs with negotiated cursor modes. Workspace is absent from its source-type enum. |

The available desktop controls provided no native Discord window to operate. No channel was joined, stream started, receiving client used or account setting changed. The evidence does not establish which backend Discord would select on this session or establish a root cause for its behavior. In particular, the GTK portal finding explains why the stock session cannot satisfy a portal ScreenCast request. It does not establish that Discord makes such a request for its X11 source picker. [Electron desktopCapturer API](https://www.electronjs.org/docs/latest/api/desktop-capturer), [WebRTC desktop capture build](https://webrtc.googlesource.com/src/+/lkgr/modules/desktop_capture/BUILD.gn), [XDG ScreenCast portal](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.ScreenCast.html).

## Kohiko Share

Launch **Kohiko Share** from the launcher, or run `kohiko-share`. `--list` prints the exact monitor names, numeric X11 window IDs and workspace numbers. `--monitor NAME`, `--window XID` and `--workspace N` select explicitly. The default is 30 FPS. Pass `--fps 60` to request a faster preview. Close the window, click **Stop sharing** or press Escape in the preview to release it. To change source, stop and open the picker again.

| Source | Implementation and boundary |
| --- | --- |
| Monitor | Exact active RandR output rectangle. Copies the displayed root pixels including apps, popups and desktop chrome. Matches connector name and ID, checks current bounds and pauses if the preview intersects the source. |
| Individual window | Discovers managed, visible X11 windows. Reads the selected window's XComposite pixmap including content occluded by other windows. XDamage reuses unchanged window pixels. Separate top-level transient windows and menus are outside this source. Hidden and unmapped windows pause. Closing the selected window ends capture. |
| Workspace | Reads the exact output currently displaying the selected workspace. It pauses when hidden, if any foreign or unclassified surface overlaps, or if the output geometry is ambiguous. It resumes when the same workspace is safely visible again. Output-local panel pixels can appear. Separate menus and popups with ambiguous ownership pause this source, including some desktop-native popups. |

Kohiko publishes its capture generation on the existing EWMH support window. It closes the gate before lock mapping, workspace changes and output reconfiguration, and reopens it after the relevant X operations. The capture process checks the owner and generation on both sides of the read. A workspace capture also watches root-level changes during readback so a brief popup cannot be ignored just because it disappeared before the final list query. Missing, invalid or changed state pauses acquisition and clears the published preview frame. This protocol coordinates participating clients within a trusted X11 session. A third-party client with direct access to the same X server can independently record root or lock pixels. Stop direct screen sharing before locking. Share the Kohiko Share preview window if the conferencing client enumerates it and lock exclusion is required.

XGetImage and MIT-SHM read pixels without the X server's hardware cursor. XFixes supplies the active cursor's premultiplied color, transparency, hotspot and position, including shape changes. The helper composites it once, clipped to the selected region. For individual windows the pointer must also be on that window's own X11 tree. Cursor motion does not trigger extra frame acquisitions. Unchanged window pixels remain cached, and the preview repaints when the cursor or captured content changes.

The preview owns X11 reads, rendering and capture resources outside the WM. It uses a private MIT-SHM attachment when available and falls back to XGetImage. It limits frame size and accepts the common native 24/32-bit TrueColor pixel layouts. Closing the helper releases its pixmap, redirection, shared memory, XDamage objects and X11 connections. Capture starts only after the user selects a source. The helper is neither a daemon nor a portal or PipeWire provider. It supplies a normal X11 relay window and performs no encoding, network transfer or audio capture. Monitor and workspace relays need room on another output, and the preview needs to remain mapped for reliable conferencing-client capture. The helper cannot stop a third-party stream or negotiate that client's cursor overlay behavior.

The optional build uses XRandR, XComposite, XDamage, XFixes and Xext development libraries. The installer continues to validate the existing local package set and performs no package transaction. A build without the optional capture libraries leaves the core desktop available. No compositor, Wayland session or extra window manager is required.

## Panel and lock screen

The clock remains centered on every output. CPU utilization, temperature and keyboard badges retain their measurements, visibility controls and input behavior. Hovering the clock opens a compact shaped Cairo date popup with the configured format, locale and cached Lucide calendar icon. The XEmbed tray still draws original icons. The keyboard, tray and power regions use a consistent four-pixel gap when present.

The lock screen centers its clock, date and password field in one group. Default clock and date sizes are 52 and 17 pixels, with smaller faces on compact outputs. `lockscreen.clock_size` and `lockscreen.date_size` override the two sizes. The configured font family and existing lock text, wallpaper and logo preferences still apply. Each line samples the resized wallpaper region behind its new bounds, with the existing contrast shadow on difficult backgrounds. The rounded field uses the configured field and foreground colors with an accent focus border. Its centered placeholder returns when the field is cleared. PAM, password input, authentication feedback, input grabs and notification privacy follow the existing paths.

## Verification and evidence

The release evidence includes separate baseline and Stage 7 panel and lock views and five native capture views. The capture screenshots use two Xvfb RandR outputs and synthetic windows, popups, motion and cursor shapes. Only dummy keystrokes appear as a masked field. The recorded checks exercise real input focus and pixels, XEmbed geometry, the date tooltip, lock contrast and field behavior, capture enumeration, changing window contents, resize and presentation geometry, cursor shape/alpha/hotspot, same-output recursion, off-screen workspaces, popup exclusion and preview resource release. The application startup tests and mock installer verify normal entry points. Benchmark results and exact validation outcomes are recorded in the release evidence.

## Physical verification checklist

An operator should stage any proposed desktop update using the existing review process and obtain separate authorization before replacing or restarting the working session.

1. Verify local keyboard and mouse, panel centering and XEmbed interactions on each real output. Check layout cycling, date hover dismissal and a lock/unlock cycle without recording password input.
2. In the authorized private Discord channel only, use synthetic test content. Record the exact client and backend evidence, then compare the actual Discord preview, the receiver's view and the helper's preview. Keep private Discord data outside release evidence.
3. Check direct monitor and selected-window availability. Verify multiple resolutions, popup and video motion, pointer shape changes, resize, move, fullscreen and repeated start/stop at the receiver. End direct screen capture before exposing the lock.
4. Test the Kohiko Share relay as a Discord window if it appears in the source picker. Keep the relay visible on a different output for monitor and workspace tests. Check for a single cursor and verify the receiver sees a blank view while the workspace is hidden or the session is locked. Resume the same workspace and verify that unrelated content never appears.
5. Measure desktop responsiveness and real encoding/network overhead separately from the local preview. Stop and leave the authorized voice channel after testing.
