# Stage 7 · Screen sharing and UI polish

KohikoDE Unified 0.23.7 builds on 0.23.6.1 at `9f0b4a6`. The release adds a separately launched X11 source preview, refines the panel and lock screen, compacts desktop notifications, and synchronizes focus across workspace switches. All captures in the release evidence are synthetic Xvfb fixtures. The physical Discord preview and receiving-client checks are pending at the user's direction.

## Discord capture investigation

| Where | Observation |
| --- | --- |
| Installed Discord | Arch package `1:1.0.176-2`. The running native client came from the managed stable 1.0.176 application bundle. Read-only inspection found the XFixes cursor and ScreenCast portal strings in that bundle. This establishes compiled code paths. The active backend, selected source, cursor handling and remote result require a real stream. |
| Desktop portal | The installed GTK backend advertises no ScreenCast interface. Kohiko's current portal configuration uses GTK as its default. PipeWire is installed, but the stock Kohiko X11 session supplies no ScreenCast backend for the portal to select. |
| Electron and WebRTC | Electron exposes screen and window sources. With Linux PipeWire delegation it returns a single selected source. WebRTC includes X11 capture paths and optional PipeWire paths. The portal defines monitor, window and virtual outputs with negotiated cursor modes. Workspace is absent from its source-type enum. |

The available desktop controls provided no native Discord window to operate. No channel was joined, stream started, receiving client used or account setting changed. The evidence does not establish which backend Discord would select on this session or establish a root cause for its behavior. In particular, the GTK portal finding explains why the stock session cannot satisfy a portal ScreenCast request. It does not establish that Discord makes such a request for its X11 source picker. [Electron desktopCapturer API](https://www.electronjs.org/docs/latest/api/desktop-capturer), [WebRTC desktop capture build](https://webrtc.googlesource.com/src/+/lkgr/modules/desktop_capture/BUILD.gn), [XDG ScreenCast portal](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.ScreenCast.html).

The 0.23.7 capture relay was retired in 0.23.7.1. Current capture behavior and privacy boundaries are described in the [Stage 7.1 report](STAGE-7.1.md).

## Panel and lock screen

The clock remains centered on every output. CPU utilization, temperature and keyboard badges retain their measurements, visibility controls and input behavior. Hovering the clock opens a compact shaped Cairo date popup with the configured format, locale and cached Lucide calendar icon. The XEmbed tray still draws original icons. The keyboard, tray and power regions use a consistent four-pixel gap when present.

The lock screen centers its clock, date and password field in one group. Default clock and date sizes are 52 and 17 pixels, with smaller faces on compact outputs. `lockscreen.clock_size` and `lockscreen.date_size` override the two sizes. The configured font family and existing lock text, wallpaper and logo preferences still apply. Each line samples the resized wallpaper region behind its new bounds, with the existing contrast shadow on difficult backgrounds. The rounded field uses the configured field and foreground colors with an accent focus border. Its centered placeholder returns when the field is cleared. PAM, password input, authentication feedback, input grabs and notification privacy follow the existing paths.

## Compact notifications

Kohiko measures the application and sender header, the widest message line and explicit action labels. It sizes the card to those measurements within a 122–380 pixel width range when the output permits. A single header line shares space with the close target. Empty rows and unavailable images consume no space. Longer messages wrap at word or character boundaries, preserve explicit line breaks, and ellipsize after at most six lines. Buttons wrap when the available width permits. Card height remains bounded by the output.

Application icons use a 26-pixel slot and avatars use a 30-pixel slot. The provider validates raw image hints before reducing them to thumbnail size. A bounded cache reuses rasterized application icons across messages and invalidates them if the source changes. The server retains the painted card backing for exposure and moves stacked cards without rerendering them. Notifications continue to use the existing provider, configured colors, timeout and dismissal rules, per-app filters and action signals.

## Focus across workspaces

An X11 trace of the earlier Stage 7 build captured the outgoing client's unmap before its FocusOut and before Kohiko updated `_NET_ACTIVE_WINDOW`. X11 eventually moved input focus away from the hidden window. The trace did not reproduce permanent X11 focus on an unmapped window. Returning to the workspace could focus the window under a stationary pointer instead of the last focused client. A workspace click on another output also briefly took focus from a still-visible client on the original output.

Kohiko now queues input focus departure and the EWMH reset before unmapping the outgoing workspace. It restores the most recently focused eligible client on the destination through the existing modal and stacking resolver. Empty destinations use root focus with an unset EWMH active client. Real pointer movement still follows the configured focus policy. A switch on another output leaves the active client in place when it remains visible. Focus history is separate from stacking order and belongs to live windows, so destroyed or recycled X11 IDs cannot retain that history.

The two-output fixture tests Rules and Adaptive modes. It traces FocusIn, FocusOut and EWMH ordering, occupied and empty destinations, rapid return trips, keyboard delivery and background output switches. Discord unread state, Telegram and browser-specific behavior remain pending physical review.

## Verification and evidence

The 0.23.7 evidence gallery records panel and lock contrasts, six pairs of notification fixtures and the focus regression. Isolated test results and hardware gaps were recorded with that release.

## Physical verification checklist

An operator should stage any proposed desktop update using the existing review process and obtain separate authorization before replacing or restarting the working session.

1. Verify local keyboard and mouse, panel centering and XEmbed interactions on each real output. Check layout cycling, date hover dismissal and a lock/unlock cycle without recording password input.
2. In the authorized private Discord channel only, use synthetic test content. Record the exact client and backend evidence, then compare the actual Discord preview, the receiver's view and the helper's preview. Keep private Discord data outside release evidence.
3. Check direct monitor and selected-window availability. Verify multiple resolutions, popup and video motion, pointer shape changes, resize, move, fullscreen and repeated start/stop at the receiver. End direct screen capture before exposing the lock.
4. Focus Discord on one workspace, then switch to an occupied workspace and an empty workspace. Use a consenting sender in the authorized environment to deliver a synthetic message. Observe Discord's own unread state and notification settings. Check focus departure and return with Telegram and a browser when available.
5. Measure desktop responsiveness and real encoding/network overhead separately from the local preview. Stop and leave the authorized voice channel after testing.
