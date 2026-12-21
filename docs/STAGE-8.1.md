# Stage 8.1 · Launch focus and lock-screen privacy

KohikoDE Unified 0.23.8.1, based on 0.23.8 at `47c6120`.

## Terminal launch focus

The user's physical test used **Super+Enter**. On the installed 0.23.8 session an authorized reproduction launched the configured Kitty 0.51.1 with the pointer stationary at (350, 440) over a synthetic left-hand tile. The pointer's root child stayed on that tile. Input focus and `_NET_ACTIVE_WINDOW` both changed to Kitty, first sampled 309 ms after the shortcut.

A reproduction with the installed Kitty binary and the same shortcut on a private Xvfb display traced a later `_NET_ACTIVE_WINDOW` client message with application source 1, timestamp 0 and no requesting active window. The map and initial layout already respected the pointer. The later activation request bypassed that decision. The candidate left both the root pointer child and `_NET_ACTIVE_WINDOW` on the left tile with the same Kitty request and shortcut. The regression fixture replays that message after reaching the visible state, exercises Super+Enter and the launcher selection path, and sends a real XTEST key to verify delivery. Its 0.23.8 negative control fails at the shortcut activation assertion. [EWMH activation specification](https://specifications.freedesktop.org/wm/latest/ar01s03.html) · [Kitty’s X11 focus request](https://raw.githubusercontent.com/kovidgoyal/kitty/master/glfw/x11_window.c)

The WM applies the focus-follows-mouse decision to startup activation from an ordinary, previously unfocused client when a different eligible client is under the pointer. Explicit pager activation, timestamped requests, dialogs and previously focused clients retain their existing routes. A direct X11 focus request from an ordinary new client is reconciled when its FocusIn still reflects the actual X server state. The launcher restores its preceding focus before dispatching the selected application or command.

## Lock-screen privacy

The startup lock already ran before autostart. The regression was in the subsequent WM map and stack paths. New clients could be mapped or raised above the cover. Raising the cover again after processing stacking left separate server requests in between.

The WM now raises the cover before mapping it, applies a sibling-below-cover stack constraint before WM-controlled maps and raises, and removes stack changes from raw client ConfigureRequests while locked. RandR reconciliation sizes the cover to the actual root before arranging client windows. Locking closes the WM's launcher, notepad and power surfaces and hides notification cards. PAM, password handling and lock rendering retain the existing implementation.

The private tests observe sample pixels from the root, server visibility and stack changes during startup, rapid fullscreen and modal creation, and output removal and restoration. The cover uses the configured test color and the clients use a distinct synthetic color. The tests also check that ordinary clients receive no locked keyboard input and that focus returns to the displayed workspace on unlock. A dedicated fixture executable links a test authenticator to drive the real success callback through the password field. Both installers stage the production executable linked with PAM.

X11 permits independently managed override-redirect surfaces, direct capture, and other operations by clients with access to the same server. WM stacking protects the managed path and Kohiko's own notification path. Output changes from outside the WM are handled when the X server reports them. Third-party notification daemons, uncooperative X clients and direct capture require separate session isolation for a stronger privacy boundary. [X11 protocol](https://xorg.freedesktop.org/archive/current/doc/xproto/x11protocol.html) · [ICCCM override redirect](https://xorg.freedesktop.org/archive/current/doc/xorg-docs/icccm/icccm.html)

## Notification delivery

Kohiko keeps up to 32 records across the visible stack and waiting queue. Five cards can be displayed at once. Locking hides current cards and records their remaining lifetimes. Arrivals while locked retain their validated payloads and sender callbacks. After successful unlock the existing cards resume and the remaining notifications are presented in arrival order as slots become available. Expiration begins at presentation, including for an alert that waits after unlock behind persistent cards. If an output is gone when delivery resumes, its records fall back to the active output.

Replacement keeps the sender-scoped ID and its place in the queue, with the replacement's requested lifetime. An app may close a queued notification. Delivery honors per-app and global preferences and retains default and named actions. Excess arrivals evict the oldest waiting record with freedesktop closure reason 4. The existing D-Bus rate limit and payload bounds still apply. Native Audio toasts enter the same queue through the WM's existing local socket when it owns presentation.

## Physical verification checklist

Use a separate test session when authorized. The screenshots and frame tests shipped as evidence come from private Xvfb with synthetic clients and notifications.

- [ ] In Rules and Adaptive, put Zen on the left, park the pointer over it and press **Super+Enter**. Confirm that typed keys still go to Zen after Kitty tiles on the right. Repeat by choosing an app from the launcher.
- [ ] Cross to Kitty and type. Confirm mouse focus follows and an intentional keyboard activation or modal dialog still takes focus.
- [ ] Enable startup locking with ordinary, fullscreen and transient windows configured to autostart. Record the display or examine it at frame rate from lock map until unlock. Repeat with two outputs and reconnect one while locked.
- [ ] Receive a short-lived notification, then lock before it expires. Send additional notifications, including a replacement, a persistent message and a source-requested closure. Stay locked beyond the original timeouts. After unlock, confirm delivery order, the remaining lifetime, dismissal and an app action.
- [ ] Trigger a native Audio device change while locked and confirm it is deferred. Check the lock screen's password entry and alignment during the same physical session.

Physical candidate testing is pending. The working installation and its system packages were outside the release staging paths.

## Release evidence

The release evidence ZIP contains the matched 0.23.8 and 0.23.8.1 performance results, verification logs, the Kitty replay, and synthetic lock and notification screenshots. See [TESTING.md](../TESTING.md) for the fixture commands.
