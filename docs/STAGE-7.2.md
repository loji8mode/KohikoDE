# Stage 7.2 · Native Discord capture compatibility

KohikoDE Unified 0.23.7.2 builds on `7e21b52`. It corrects an X11 window-type ordering incompatibility that prevented Telegram from appearing in Discord's application source list. The change applies to managed clients in Rules and Adaptive. The installed desktop was left on the user's existing release.

## Telegram enumeration

The user's first screenshot shows Telegram visible beside Discord on workspace 2. Discord's Applications tab shows Zen Browser and Discord while omitting Telegram. The Zen Browser card is black. The second screenshot shows one whole-screen source. The release evidence records these observations without reproducing the private screenshots.

Read-only X11 queries of the running session on workspace 2 found the following. Desktop indexes in the X11 properties start at zero. Title text is omitted from the diagnostic evidence.

| Property | Telegram main window | Discord main window | Zen Browser main window |
| --- | --- | --- | --- |
| `WM_CLASS` | Telegram / TelegramDesktop | discord / discord | Navigator / zen |
| `WM_STATE` and `_NET_WM_STATE` | Normal, no flags | Normal, no flags | Normal, no flags |
| `WM_NAME` | Nonempty STRING | Nonempty UTF8_STRING | Nonempty COMPOUND_TEXT |
| `_NET_WM_NAME` | Nonempty UTF8_STRING | Nonempty UTF8_STRING | Nonempty UTF8_STRING |
| `_NET_WM_WINDOW_TYPE` | KDE override, then NORMAL | NORMAL | NORMAL |
| Mapping and root-relative geometry | Viewable at 965,36, 945×1034 | Viewable at 10,36, 945×1034 | Unmapped at 0,26, 1920×1054 |
| `_NET_WM_DESKTOP` | 1 | 1 | 0 |
| Hierarchy and attributes | Direct root child, no children, depth 24, visual 0x322 | Direct root child, no children, depth 24, visual 0x21 | Direct root child, two children, depth 32, visual 0x90 |
| Override redirect | False | False | False |

All three were in `_NET_CLIENT_LIST`. The root had no `_NET_CLIENT_LIST_STACKING` property. Telegram also had a separate mapped 20×20 override-redirect tray icon with no ICCCM state and no managed-list entry. Its parent was the tray container.

Discord stable 1.0.176 bundles Electron 44.13.2. Its installed desktop core routes the desktop-capture source request to Electron's `desktopCapturer.getSources`. A disposable program ran that same Electron executable on a private Xvfb without the signed-in Discord application. The source-list test used the app's API options for window thumbnails and icons. With the same mapped window and titles, Electron omitted the window when the KDE decoration atom came first. Swapping the two atoms made the window appear with a nonblack thumbnail. Adding the stacking client list had no effect. Electron also omitted the control with an absent legacy title, which Telegram's physical main window had. [Electron desktopCapturer API](https://www.electronjs.org/docs/latest/api/desktop-capturer).

The result also reproduced with the installed Telegram binary in a fresh, logged-out profile. The same Telegram build was absent under 0.23.7.1 and present with a nonblack thumbnail under 0.23.7.2 in both modes. This identifies the type ordering as the exclusion in the native source API, independently of the physical window's different visual and the absent stacking list. The signed-in Discord picker and receiver remain separate physical checks. The earlier isolated check applied upstream WebRTC rules that accept NORMAL elsewhere in a list, which missed the shipped Electron behavior. [Upstream WebRTC X11 window list](https://github.com/webrtc-mirror/webrtc/blob/main/modules/desktop_capture/linux/x11/window_list_utils.cc).

### WM correction

On initial management or a client property update, Kohiko rewrites the exact pair `[_KDE_NET_WM_WINDOW_TYPE_OVERRIDE, _NET_WM_WINDOW_TYPE_NORMAL]` to `[_NET_WM_WINDOW_TYPE_NORMAL, _KDE_NET_WM_WINDOW_TYPE_OVERRIDE]`. Qt uses the KDE atom as a frameless decoration hint. The compatibility rewrite retains both atoms and uses the client's declared NORMAL type for rule matching. Other type combinations, unknown type lists and unmanaged windows such as override-redirect tray icons retain their client-provided properties. A brief server grab around the recheck and write prevents a concurrent hint update from being overwritten. This is a narrow compatibility adjustment to a client-authored EWMH property. [Qt XCB implementation](https://github.com/qt/qtbase/blob/dev/src/plugins/platforms/xcb/qxcbwindow.cpp), [EWMH window type property](https://specifications.freedesktop.org/wm/latest/ar01s05.html).

The capture regression runs against actual X11 windows in both modes. It covers the initial and late correction, unaffected normal and dialog lists, override-redirect helpers, and lifecycle checks for occlusion, resize, withdrawal and destruction. Separate dynamic probes check X11 focus, compact notifications and centered lock input.

## Black frames on inactive workspaces

The exact Electron runtime kept a window with ICCCM NormalState in its list after the X11 client was unmapped, but returned a black thumbnail. An independent observer confirmed that XComposite refuses a new named pixmap for an unmapped source. Remapping creates new storage. A retained pixmap can hold the previous frame, which cannot supply live updates. [XComposite pixmap lifecycle](https://man.archlinux.org/man/XCompositeNameWindowPixmap.3.en).

A single-output Xvfb experiment parked mapped windows beyond the entire root. The Electron probe returned nonblack thumbnails from a parked source and showed its repaint. A separate raw XComposite observer measured rendering and readback using a core X11 painter, Mesa OpenGL and Zen with an offline WebGL page. The evidence includes readback rates, changed frame counts, p95 read times, and process CPU and RSS with and without a reader.

The parked windows stayed outside the sampled desktop, normal mouse and keyboard events went to the focused destination, and the original geometry could be restored. A deliberate genuine X11 focus request to the parked fixture still succeeded because the window remained viewable to the server. That can undermine the focus and notification guarantees that the WM provides by unmapping hidden workspaces. Xvfb used Mesa llvmpipe. Hardware acceleration on the physical AMD device, application-specific power throttling, output reconfiguration and authenticated notification behavior while parked remain unverified. With direct X11 capture, Kohiko has no standard session signal to know which particular windows Discord needs to keep mapped. Applying the strategy to every inactive application would keep the rendering and memory cost independent of whether a share is active.

0.23.7.2 retains workspace unmapping. Live sharing of an inactive workspace's window remains unavailable. For a single-window share, leave the source on a displayed workspace. Isolated tests show live updates from an occluded or unfocused source on that workspace.

## Native workspace sources and privacy

The installed GTK portal has no ScreenCast implementation. The ScreenCast interface exposes monitors, windows and virtual outputs. Electron's PipeWire route delegates selection to the backend. The existing X11 WM has logical window layout per workspace and a displayed output, with no independent framebuffer for an inactive workspace. Exposing a live workspace there would require a separate rendering scene, capture consent and cursor/privacy handling and a verified integration with Discord's selection path. Stage 7.2 omits native workspace sharing. Third-party direct X11 monitor capture can include the lock screen. Stop that stream before locking. [ScreenCast interface](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.ScreenCast.html), [Electron PipeWire capture behavior](https://www.electronjs.org/docs/latest/api/desktop-capturer#linux).

## Physical verification

With Telegram visible beside Discord and the Applications picker open, run these read-only commands from a terminal on that X11 session. The commands use the installed `xprop` and `xwininfo` and redact captions. Collect once on the running release and once after starting 0.23.7.2 when authorized.

```sh
kohiko --version
xprop -root _NET_CURRENT_DESKTOP _NET_CLIENT_LIST _NET_CLIENT_LIST_STACKING
xprop -root _NET_CLIENT_LIST | grep -oE '0x[0-9a-fA-F]+' | while read -r window; do
    case "$(xprop -id "$window" WM_CLASS)" in
        *[Tt]elegram*|*[Dd]iscord*|*[Zz]en*)
            printf '\nXID %s\n' "$window"
            xprop -id "$window" WM_STATE WM_CLASS WM_NAME _NET_WM_NAME \
                _NET_WM_WINDOW_TYPE _NET_WM_STATE _NET_WM_DESKTOP |
                sed -E 's/^((WM_NAME|_NET_WM_NAME)\([^)]*\) = ).+/\1[redacted]/'
            xwininfo -id "$window" -tree | sed -nE \
                's/^(xwininfo: Window id: 0x[0-9a-fA-F]+).*/\1/p; s/^( +((Root|Parent) window id:) 0x[0-9a-fA-F]+).*/\1/p; /child(ren)?:?$/p'
            xwininfo -id "$window" | sed -nE \
                '/(Absolute upper-left|Width:|Height:|Depth:|Visual:|Map State:|Override Redirect State:)/p'
            ;;
    esac
done
```

1. Open a fresh Discord Applications picker with Telegram visible. Check that Telegram appears. Compare its XID and the leading window type with the diagnostic output.
2. In a consenting test call, share a window showing synthetic content with a changing counter. Have the second client verify actual updates while the source loses focus, becomes occluded, resizes, and closes. Record the picker preview and receiver observations independently.
3. Switch workspaces while receiving the selected window and compare the behavior on return. Inactive-window live streaming remains unsupported. Check the whole-screen tab separately.
4. Record the Discord version, Kohiko mode and whether an X11 or a portal picker appeared. Keep chat text, credentials and account information out of diagnostic screenshots.

The screenshots supplied with the report establish the physical baseline. Signed-in picker availability with the new build and third-party receiver output are pending. Capture and installer tests used private displays and mocked package-manager transactions. An initial version query briefly started a secondary Discord process, which logged startup and exited when it detected the existing instance. The matched-runtime tests used a copy of the executable in a disposable profile.
