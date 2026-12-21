# Stage 8.2 · Focus consistency and launcher regression

KohikoDE Unified 0.23.8.2, based on 0.23.8.1 at `1d223e5`. The user confirmed the physical lock stacking and deferred notification behavior of 0.23.8.1.

## Super+Enter and the active border

The installed 0.23.8.1 reproduced the bug in Rules on one physical output, using a temporary Zen profile on workspace 4. With the pointer stationary at (300, 430), Super+Enter tiled Kitty to the right of Zen. The root child under the pointer, X11 input focus and `_NET_ACTIVE_WINDOW` all stayed on Zen. Zen's local test page received the synthetic key. Zen's X11 border grew from zero to two pixels, but the sampled top border pixel was black. The configured active color was `#89b4fa`.

Smart borders give the only tiled client a zero-width border. At that point the focus code previously skipped assigning an X11 border pixel. Adding a second tile updated the border width. Since focus stayed on Zen, the focus code never set its color again. The WM now sets the selected color whenever it updates focus styling, including when the border width is zero. X11 uses that pixel when layout makes the border visible. [Xlib window border behavior](https://xorg.freedesktop.org/archive/current/doc/libX11/libX11/libX11.html)

## Super+D and delayed application activation

On the physical 0.23.8.1 desktop, Super+D, the query `featherpad`, and Enter opened FeatherPad while the pointer stayed over Zen at (300, 430). X11 input focus, `_NET_ACTIVE_WINDOW`, and the active border switched to FeatherPad. Kitty was also tried through keyboard and mouse launcher selection. It kept X11 focus on Zen and exposed the separate border issue.

The real-app XRecord replay on private X11 showed the launcher relinquish keyboard focus and restore Zen. The WM mapped FeatherPad and assigned its inactive border. FeatherPad then sent `_NET_ACTIVE_WINDOW` with application source 1, a nonzero server timestamp and no requesting window. The baseline accepted it and explicitly set X11 input focus to FeatherPad. A separate synthetic key reached FeatherPad. Kitty sent source 1 with timestamp zero, which the prior guard already handled. [EWMH activation request](https://specifications.freedesktop.org/wm/latest/ar01s03.html)

Under focus-follows-mouse, startup activation from a previously unfocused ordinary window now uses the post-layout pointer test regardless of the request's timestamp or requester hint. An eligible client already under the stationary pointer keeps focus. Dedicated pager activation, WM keyboard selection, click-to-focus, modal and transient windows, and previously focused clients keep their existing paths.

## Verification

The automated regression uses the actual launcher, its desktop-entry selection, XTEST input, private test profiles, and the production WM. It checks the first tile's color from root pixels after smart borders reveal it, the new client's inactive border, actual X11 focus, the WM's client state, EWMH focus and real key delivery. Mouse selection follows the existing interaction of clicking the result row and pressing Enter. The regression covers timed and untimed activation, floats, tiles, click-to-focus, pager activation and modal windows across Rules and Adaptive on one and two outputs.

The candidate also ran with real Zen, Kitty and FeatherPad on private X11. Zen's local test page recorded the next key in Rules and Adaptive after the terminal shortcut and after keyboard and mouse launcher selection. The sampled active and inactive pixels matched the displayed windows when borders were enabled. The suite included tiled FeatherPad and FeatherPad floating away from the pointer.

The authorized physical runs used the installed Rules session and a temporary Zen profile on workspace 4. They restored the prior workspace and pointer. Candidate checks use disposable X11 displays. Candidate behavior on the physical desktop remains pending.

## Physical acceptance checklist

- [ ] In Rules and Adaptive, focus a single Zen tile and park the pointer on its left side. Press **Super+Enter**. Confirm that Kitty appears on the right, Zen receives the next key, and its active border appears as the second tile opens.
- [ ] Use **Super+D** to search for FeatherPad, select the result with the keyboard and press Enter. Keep the pointer on Zen and confirm that Zen retains keyboard focus and its active border.
- [ ] Repeat with mouse selection. Click the result row and keep the pointer over the part of the launcher that will reveal Zen when it closes. Press Enter and check focus and border again with both a tiled app and a float placed away from the pointer.
- [ ] Click the new window and verify that keyboard input and the active border follow it. Check a modal dialog and explicit keyboard window selection.
- [ ] Confirm the active XID using `xdotool getwindowfocus`, `xprop -root _NET_ACTIVE_WINDOW`, and the focused entry in `kohikoctl clients`. Compare the visible border and actual text entry independently.

The release evidence includes the physical baseline measurements, the real-app X11 traces, border images, verification logs and matched performance data.
