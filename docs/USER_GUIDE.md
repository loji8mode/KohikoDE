# KohikoDE feature guide

The examples use the shipped bindings. Existing profiles keep their own bindings.

## Configuration

The format is deliberately simple: `key=value`, one per line, `#` for
comments. Four kinds of key are allowed to repeat (`bind=`, `exec.<name>=`,
`windowrule=` - see [Window rules](#window-rules) - and `monitor=` - see
[Multi-monitor](#multi-monitor)); every other key is a single setting
where the last occurrence wins. See
[`config/default.conf`](../config/default.conf) for the full annotated set -
the highlights:

```ini
general.inner_gap=6              # gap between tiled windows
general.outer_gap=8              # gap around the edge of the screen
general.border_size=2
general.border_color_active=0x89b4fa
general.border_color_inactive=0x45475a
general.smart_gaps=true          # gaps collapse to 0 with only one tiled window
general.smart_borders=true       # same, for the border
general.min_tile_width=100       # a new tile - or any existing one - never shrinks below this...
general.min_tile_height=60       # ...tries the other split direction/shrinking first, then another workspace, then floating
general.tiling_misbehavior_threshold=3    # how many conflicting resize requests in a row counts as "fighting" tiled geometry
general.tiling_misbehavior_fallback=floating  # floating | new_workspace - where a misbehaving window goes instead
general.bar_height=26
general.focus_follows_mouse=true

workspace.count=10
scratchpad.width=70%
scratchpad.height=70%
notepad.width=40%
notepad.height=50%

exec.terminal=xterm              # referenced from `bind=... exec terminal`
exec.screenshot=flameshot gui    # referenced from `bind=Print exec screenshot`

auto_start_programs=flameshot      # launched once per login session - see Autostart below

workspace1=zen-browser             # same, but its window also opens on that workspace
workspace2=discord telegram-desktop
workspace3=steam

keyboard.layouts=us,ua           # XKB layouts, applied via setxkbmap
keyboard.layout_toggle=grp:alt_shift_toggle

mouse.swap=SUPER+BTN1
mouse.resize=SUPER+BTN3

bind=SUPER+RETURN exec terminal
bind=SUPER+Q close
bind=SUPER+SHIFT+W choose_window        # opens the window-rule dialog for the focused window

windowrule=app:firefox workspace:3 horizontal:right mode:tiled   # see Window rules below
windowrule=fullscreen class:flameshot   # legacy single-word form still works
windowrule=tile class:tlauncher

monitor=HDMI-1,workspace=1              # see Multi-monitor below
```

### Kohiko Settings

A native settings GUI ships as part of Kohiko itself: `kohiko-settings`,
built from this same repository (`make`/`sudo make install` or the CMake
equivalent build and install it right alongside `kohiko`/`kohikoctl` - see
[Building](#building)), with no extra dependency beyond what Kohiko
itself already needs (plain X11/Xft - no GTK/Qt here either, same as
every other Kohiko-drawn window). Installing Kohiko always installs
Kohiko Settings; there's no separate package or opt-in step.

Unlike the bar/launcher/notepad/power menu/lock screen - all windows the
`kohiko` process draws for itself - `kohiko-settings` is a completely
ordinary, separate application, run and window-managed exactly like any
other program. It's discoverable the same way too: `sudo make
install`/CMake's `install()` drop a standard `.desktop` entry
(`desktop/kohiko-settings.desktop`) and icon
(`assets/icons/kohiko-settings.svg`) into the usual XDG locations, so it
shows up in Kohiko's own launcher (`Super+D`, type "Kohiko Settings") or
any other standards-compliant launcher/menu through completely ordinary
desktop-file indexing - nothing is hardcoded into `Launcher.cpp`/
`AppIndex.cpp` to make that happen. You can also just run
`kohiko-settings` directly from a terminal.

What it gives you, on top of hand-editing `kohiko.conf`:

- A **category sidebar** (General, Appearance, Launcher, Bar, Input,
  Monitors, Workspaces, Autostart, Window Rules, Power, Notepad,
  Scratchpad, Developer, Lock Screen), with settings further **grouped
  under sub-headings** within a category (e.g. Appearance's
  Layout/Colors/Text) instead of one long flat list. Each tab has one
  responsibility, so no two settings compete for the same job:
  **Workspaces** is workspace configuration (how many);
  **Autostart** is everything that *launches programs*
  (`auto_start_programs=` and the per-workspace `workspace<N>=` lines);
  **Window Rules** is where specific applications' windows go (the
  rules themselves, plus how a saved session and a rule are reconciled).
- **Search** (top of the window) that filters across every category at
  once by key, label, description, or group - clicking a category again
  clears it.
- An **(i) info icon** beside every setting; click it to expand a short
  panel with its description, default value, allowed values (for
  anything enum-like), and any recommendation, then click again to
  collapse it.
- **Inline validation** - a number field that doesn't parse, a color
  that isn't `0xRRGGBB`, a percentage missing its `%`, or a window
  rule/monitor rule/keybinding/named-command line that doesn't match its
  expected syntax gets a red outline and a short error message right
  there, rather than silently writing something Kohiko wouldn't
  understand.
- **Click-to-position caret** - clicking anywhere inside any text
  field, in a plain setting or a structured row alike, places the
  caret exactly where you clicked rather than always jumping to the
  start or end; arrow keys/Home/End/Tab still work exactly as before.
- **Save** and **Reset to Default** at the bottom. Save validates,
  writes every valid, changed setting to `kohiko.conf`, and asks a
  currently-running Kohiko to pick it up immediately (`kohikoctl
  reload`) - all without closing the window, so there's never a
  reason to restart Kohiko, or even leave Settings, after changing
  something; Reset to Default resets whatever's currently in view
  (the selected category, or the current search results) back to its
  shipped default - nothing is written to disk until you Save
  afterward.

`windowrule=` (under Window Rules) and `monitor=` (under Monitors) each
get a **structured, row-based editor**: one row per rule. A window rule
is three lines - the application (plus optional `instance:`/`title:`
fields to narrow it); then its **window kind**, a `role:` field (the
window's `WM_WINDOW_ROLE`) and a click-to-cycle **Type:** button (Any,
normal, dialog, utility, ...) with a caption saying what the rule covers
(`Window kind: All windows`, `role PictureInPicture`, ...); then its
Workspace field and click-to-cycle **Horizontal** (Default/Left/Right),
**Vertical** (Default/Top/Bottom) and **Mode**
(Default/Tiled/Floating/Fullscreen) buttons, where *Default* always means
"this rule has no opinion about that". Leave role and type empty for a
rule about every window of the application; fill them for one kind of
window - a normal browser window and its Picture-in-Picture overlay are
two rows, and editing, adding or deleting one never touches the other
(see [One application, several kinds of window](#one-application-several-kinds-of-window)).
Editing any other field of a row keeps its role and type. A monitor
rule is an output name and a workspace number. Tab moves between a
row's fields and on to the next row, and each row gets its own `x` to
remove it, plus an "+ Add rule" button below the last one. What
actually gets saved to `kohiko.conf` is still exactly the
`windowrule=app:firefox workspace:3 ...`/`HDMI-1,workspace=2` syntax -
the structured editor is purely a friendlier way to produce it, never a
different underlying format - and a rule Kohiko would refuse to load is
flagged right there with the parser's own error message.

`bind=` (under Input's "Keybindings" group) and `exec.<name>=` (under
Developer) are, by contrast, each edited as their own small block of
raw config syntax (one entry per line, exactly like you'd write it in
the file) - a keybinding or a named command doesn't decompose into a
handful of independent selector fields the way a window/monitor rule
does, so a structured editor wouldn't actually be simpler than typing
the line itself. `workspace<N>=` autostart, on the other hand, *is* a
plain per-workspace text field (one per workspace, under "Launch on a
workspace" in the Autostart category) since each is genuinely its own
distinct key rather than one repeated one.

Throughout, **`kohiko.conf` remains the actual source of truth**: Save
edits the file's existing lines in place - preserving every comment,
blank line, and setting you haven't touched through the GUI at all -
rather than regenerating it, so hand-editing the same file before, after,
or interleaved with using Kohiko Settings is always fully supported. A
setting the GUI has never touched keeps its exact original text (`yes`
stays `yes` rather than being silently rewritten to `true` the next time
you click Save, for instance); a genuinely new key Kohiko Settings adds
that didn't already have an active line gets appended under a clearly
marked `# --- Added by Kohiko Settings ---` section at the end of the
file instead of guessing where else it might belong.

Reload after editing `kohiko.conf` by hand without restarting: `kohikoctl
reload` (also bound to `Super+Shift+C` by default, and what Kohiko
Settings' Save does automatically). Workspace count is applied at WM startup.
Autostart runs once per login session. Neither mode switching nor a reload
launches startup programs again.

## Window rules

Both modes read explicit rules. Moving a window never rewrites a rule.
Adaptive can use those moves as evidence for future placements. See the
[mode guide](../README.md) for configuration and recovery.

### Setting a rule: `Super+Shift+W`

Focus a window and press **`Super+Shift+W`** (`choose_window`; or run
`kohikoctl dispatch choose_window`). A small dialog opens for that
window. It is told what the window says about itself - read from X11 at
that moment, not remembered from when it first appeared:

```
Window Rules
Application: zen
class: zen   instance: Toolkit
role: PictureInPicture   type: utility
Rule matches: app:zen role:PictureInPicture  (only windows with role PictureInPicture)

Applies to   [All windows] [role PictureInPicture] [type utility] [role PictureInPicture + type utility]
Workspace    [Default] [1] [2] [3] [4]
Horizontal   [Default] [Left] [Right]
Vertical     [Default] [Top] [Bottom]
Mode         [Default] [Tiled] [Floating] [Fullscreen]

[Reset rule]                          [Cancel] [Save]
```

**Applies to** says *which windows of this application* the rule is for,
and the `Rule matches:` line shows the exact selectors that will be
written, so you always see whether you are editing a rule for the whole
application or for one kind of window. A browser and its
Picture-in-Picture overlay share a `WM_CLASS` (`zen`) but not a
`WM_WINDOW_ROLE` (`browser` vs `PictureInPicture`), so they can have
independent rules - see [One application, several kinds of
window](#one-application-several-kinds-of-window). The row offers `All
windows` plus a kind for each of the window's role, its type and the two
together, but only for what the window really declared: a window with no
role and no type has just one kind, and then the row is not shown. Each
kind keeps its **own** values, **Save** and **Reset rule** act only on
the kind that is selected, and no other rule - the application-wide one
included - is ever touched. The dialog opens on the rule that applies to
the window (the most specific one already saved); if the application
already has role/type rules but this window's kind has none yet, it opens
on this window's own role, so a new kind gets its own rule instead of
rewriting the application-wide one; otherwise it opens on `All windows`.
You can change the kind in the dialog before saving.

Every other row has an explicit **Default** meaning "no opinion", so you
can say "always on workspace 3" without touching position, or "always on
the right" without touching the workspace. **Save** writes the selected
kind's rule, **Cancel** changes nothing, **Reset rule** deletes that
kind's rule - after which those windows are back to the next less
specific rule, or Kohiko's default placement. Keyboard: Up/Down (or
`k`/`j`) pick a row, Left/Right (or `h`/`l`) change the choice (on the
`Applies to` row, the kind), `1`-`9` pick a workspace directly, Enter
saves, Delete resets, Escape cancels. A rule applies to windows opened
*afterwards*; saving never moves a window that's already open. Only the
dialog's `Save`/`Reset` write anything: `kohiko-choose-window` is a
separate program (it needs nothing but X11 and Xft) that edits one
`windowrule=` line and tells Kohiko to reload.

`choose_window` takes an optional scope to open the dialog on a specific
kind: `choose_window app`, `choose_window role`, `choose_window type` or
`choose_window role+type` (the window must have declared that role/type;
otherwise nothing opens and the reason is logged). Without one, the dialog
picks as described above.

Scripting uses the same code, without a window:

```sh
kohiko-choose-window --list
kohiko-choose-window --app firefox --show
kohiko-choose-window --app firefox --set "workspace:3 horizontal:right vertical:top mode:tiled"
kohiko-choose-window --app firefox --delete

# one kind of window of an application (the application-wide rule is untouched):
kohiko-choose-window --app zen --role PictureInPicture --scope role \
    --set "workspace:5 horizontal:right mode:floating"
kohiko-choose-window --app zen --role browser --scope role --show
kohiko-choose-window --app zen --role PictureInPicture --scope role --delete
```

`--scope app|role|type|role+type` (default `app`) says which rule the
command acts on; `--role` and `--type` give the role/type that scope is
about (`--scope role` needs `--role`, and so on - a scope the window
cannot satisfy is an error, never a broader rule).

### The rule format

```ini
windowrule=app:firefox workspace:3 horizontal:right vertical:top mode:tiled
windowrule=app:telegram-desktop workspace:2 horizontal:right vertical:bottom mode:floating
windowrule=app:kitty workspace:1 mode:fullscreen
windowrule=app:feather workspace:1 mode:floating        # no position: that part stays automatic
```

A rule is whitespace-separated `key:value` tokens in any order: at
least one **selector** and at least one **property**.

| Selector | Matches |
|---|---|
| `app:<key>` | the application: **exact**, case-insensitive match on the window's `WM_CLASS` class, falling back to its `WM_CLASS` instance only if the class is empty. This is what the dialog writes. Never the title, PID or window id (X11 window ids are recycled). |
| `class:<text>` | case-insensitive substring of `WM_CLASS` class |
| `instance:<text>` | case-insensitive substring of `WM_CLASS` instance |
| `title:<text>` | case-insensitive substring of the window title |
| `role:<name>` | the window's `WM_WINDOW_ROLE`: **exact**, case-insensitive (`role:browser` never matches `PictureInPicture` or `browser-popup`). A window with no role never matches. |
| `type:<name>` | the window's primary `_NET_WM_WINDOW_TYPE` - `normal`, `dialog`, `utility`, `toolbar`, `menu`, `splash`, `dropdown_menu`, `popup_menu`, `tooltip`, `notification`, `combo`, `dnd`, `desktop` or `dock` (the full `_NET_WM_WINDOW_TYPE_*` atom name is accepted too). Exact. A window that declares no type never matches. |

All selectors given must match. Spaces and `%` in a value are written
`%20`/`%25` (`app:My%20App`). `xprop` (click the window) shows a
window's real class/instance/title/role/type (see
[Checking what a window really says](#checking-what-a-window-really-says)).

| Property | Meaning |
|---|---|
| `workspace:<N>` | open on workspace N (1-based), whichever is current |
| `horizontal:left\|right` | open on that side of the layout |
| `vertical:top\|bottom` | open at the top/bottom of the layout |
| `mode:tiled\|floating\|fullscreen` | always tile it (even if it's a kind of window Kohiko would float), always float it (centred, at its own natural size), or open it fullscreen |

A property you leave out is not part of the rule: Kohiko's normal
behaviour applies to it. The old single-word forms still work anywhere in
a rule - `tile`, `float`, `fullscreen` (same as the `mode:` values) and
`nofullscreen` (never allow real fullscreen for this application,
whether it asks itself or `Super+F` does; it stays tiled/floating) - so
every `windowrule=float class:pavucontrol`-style line from earlier
versions keeps working unchanged.

**Position.** For a *tiled* window, `horizontal`/`vertical` walk the new
window toward that edge by trading places with its neighbours, exactly
like pressing `Super+Shift+h/j/k/l` repeatedly - so other windows shift
to make room, and with a lone window there is nothing to move. For a
*floating* window it is placed flush to that edge of the screen (inset
by `general.outer_gap`). Horizontal is applied before vertical.
Position is ignored for fullscreen.

**Several rules match one window?** They are applied from the least to
the most specific (the number of selectors; `role:` and `type:` each
count as one), and equally specific rules in file order. For each
property the most specific rule that sets it wins, and a property a rule
leaves at Default is inherited from the less specific rules; a later line
beats an earlier one only between rules of equal specificity. The order
of the lines never decides between rules of *different* specificity.
`app:telegram workspace:2` plus `class:telegram title:photo workspace:8`
therefore sends only the media viewer to workspace 8. If two matching
rules disagree on the mode, only one mode ever applies (the most
specific one). `nofullscreen` is cumulative: if any matching rule has it,
real fullscreen is denied.

**Typos are loud, not silent.** A line Kohiko can't apply exactly as
written - an unknown key, a bad value, no selector (it would match
every window) or no property - is skipped and logged as a warning, never
half-applied. The Settings editor shows the same error beside the row.

**Priority.** For a new window's workspace: a restored session (only if
you set `session.restore_priority=session`, and only for windows already
open when Kohiko started) > a window rule > a restored session > a
`workspace<N>=` autostart > its transient parent > a valid Adaptive prediction > the current workspace.
`session.restore_priority` defaults to `config`, which keeps your rules
authoritative.

### One application, several kinds of window

Some programs open different kinds of window under one `WM_CLASS` and
tell them apart by `WM_WINDOW_ROLE` and `_NET_WM_WINDOW_TYPE`. A Zen
Browser (and Firefox) main window and its Picture-in-Picture overlay are
the example this was built for. The properties collected from a real Zen
Browser on Arch Linux:

| | normal window | Picture-in-Picture window |
|---|---|---|
| `WM_CLASS` (instance, class) | `"Navigator", "zen"` | `"Toolkit", "zen"` |
| `WM_WINDOW_ROLE` | `browser` | `PictureInPicture` |
| `_NET_WM_WINDOW_TYPE` | `_NET_WM_WINDOW_TYPE_NORMAL` | `_NET_WM_WINDOW_TYPE_UTILITY` |
| `WM_TRANSIENT_FOR` | not set | not set |

Both are the application `zen`, so `app:zen` matches both; the role (and
type) tell them apart. Three rules - written by the dialog, by Settings
or by hand - keep them independent:

```ini
windowrule=app:zen workspace:2
windowrule=app:zen role:browser workspace:3 horizontal:left mode:tiled
windowrule=app:zen role:PictureInPicture workspace:5 horizontal:right mode:floating
```

- The **plain `app:zen` rule** applies to both windows - unless a more
  specific rule sets the same property. With only this rule, both open on
  workspace 2.
- The **`role:browser` rule** applies only to the normal window, and
  wins over `app:zen` for every property it sets (here: workspace 3,
  left, tiled).
- The **`role:PictureInPicture` rule** applies only to the video
  window (workspace 5, right, floating).
- **File order does not matter** between them: the specific rules win
  whether they are written before or after the plain one. A specific rule
  that leaves a property at Default (say no `workspace:`) takes it from
  the plain rule.
- **Missing or different metadata never widens a rule.** A window that
  has no role (or a different role) does not match a `role:` rule at all
  - the rule is not treated as `app:zen` - and the same for `type:`. It
  still gets the plain `app:zen` rule, if there is one.
- Matching uses the window's properties as read from X11 when it is first
  managed: `WM_CLASS` is (instance, class) in that order and the class is
  the application; `WM_WINDOW_ROLE` is read by that property name; and
  `_NET_WM_WINDOW_TYPE` is compared as a real atom, not as text. (Kohiko
  also re-reads them when a client changes them, so `kohikoctl clients`
  and the dialog see the current values - but rules are only applied when
  a window first appears.)

**Creating, editing and deleting these rules.**
- **Dialog**: focus the normal window, press `Super+Shift+W`, choose the
  `role browser` kind under *Applies to*, set workspace/position/mode,
  Save. Do the same from the Picture-in-Picture window with
  `role PictureInPicture`. Saving either one leaves the other and the
  plain `app:zen` rule exactly as they were.
- **Settings > Window Rules**: every rule is a row. Besides the
  application/instance/title cells it has a **`role:`** cell and a
  **`Type:`** button (click to cycle Any, normal, dialog, utility, ...)
  on its own line, with a `Window kind:` caption (`All windows`, `role
  PictureInPicture`, ...), then the workspace/position/mode choices.
  Editing any cell keeps the rest of the row, including its role and
  type; `x` deletes just that row; `+ Add rule` adds a new one. Clearing
  the `role:` cell is an explicit edit: that rule then applies to every
  window of the application.
- **By hand** in `kohiko.conf`, as above.

### Checking what a window really says

To see what a window declares, click it after running:

```sh
xprop WM_CLASS WM_WINDOW_ROLE _NET_WM_WINDOW_TYPE WM_TRANSIENT_FOR _NET_WM_PID _NET_WM_NAME
```

(`WM_CLASS` prints instance first, class second.) To see what Kohiko read
from X11 for every window, including role and type, use
`kohikoctl clients` (or `kohikoctl activewindow` for the focused one).
The log says which rules matched each newly managed window and which
rules written for the same application did *not*, for example:

```
window 83886085 (class "zen", instance "Toolkit", role "PictureInPicture", type "utility") matched 2 window rule(s), least specific first: app:zen workspace:2; app:zen role:PictureInPicture workspace:5 horizontal:right mode:floating
window 83886085 (...) did not match these rules for the same application: app:zen role:browser workspace:3 horizontal:left mode:tiled
```

**What has and has not been verified.** The Zen behaviour above is tested
against synthetic X11 clients that carry exactly the properties listed in
the table (under Xvfb), including the real dialog driven with real key
events. That has **not** been confirmed with a running Zen Browser: if a
rule does not apply to your real Zen, compare `kohikoctl clients` and the
log lines above with the `xprop` output.

### What happens with no rule

Every window still gets sensible behaviour with **no** rule at all:
transient windows (anything with `WM_TRANSIENT_FOR` set) and every
dialog/utility/splash/toolbar/popup-menu `_NET_WM_WINDOW_TYPE` float
automatically and never enter the BSP tree - only a plain window with
neither (EWMH's definition of NORMAL) ever gets tiled. A transient
child additionally always lands on whatever workspace *and monitor*
its parent is actually on right now (bringing that workspace into view
on the focused monitor if the parent isn't visible anywhere), opens
centered over the parent's own window rather than the middle of the
monitor, and takes focus the moment it appears - so a GIMP color
picker, an IntelliJ/Android Studio dialog, a file picker, a
confirmation prompt, or TLauncher's own update/login prompts always
show up attached to the window that spawned them instead of floating
in the wrong place or getting silently left behind on another
workspace. A floating window starts with its requested size
unless a session rectangle or saved size applies. Finish a Super+right-button
resize to save dimensions for that application, instance, role and type.
See [remembered sizes and placement](../README.md#remembered-sizes-and-placement).

## Multi-monitor

Kohiko detects every connected output via XRandr (falling back to
treating the whole X display as one monitor if XRandr isn't available)
and gives each one its own independent workspace, exactly like
i3/bspwm/Hyprland: switching workspace on one monitor never touches
what any other monitor is showing, each has its own completely
separate `BSPTree`, its own bar, and fullscreen only ever covers the
monitor it was toggled on.

```
Monitor 1 (HDMI-1) -> Workspace 1        Monitor 1: Workspace 1 -> Workspace 2
Monitor 2 (DP-1)   -> Workspace 5   ->   Monitor 2: Workspace 5 (unchanged)
```

**Focus follows the mouse, monitor for monitor** - whichever monitor
the cursor is currently over is "the focused one": where a new window
opens, which one `workspace <N>`/`movetoworkspace <N>` operate on, and
so on. Just move the pointer there - onto a window, or onto bare
desktop - there's no keybind for it and nothing to press first. (This
is a separate, always-on mechanism from `general.focus_follows_mouse`,
which only controls whether hovering a *specific window* steals its
focus within a monitor; which monitor is focused follows the cursor
either way.) `focusmonitor`/`movetomonitor <left|right|up|down|N>`
still exist as plain commands if you'd rather bind explicit keyboard
control yourself (`kohikoctl dispatch focusmonitor right`, or a `bind=`
line) - nothing is bound to them by default anymore.

Several transitions - switching workspaces, a Swap/Rotate/Flip
rearranging the tiled layout, and adopting whatever session survived a
restart - can leave a different window under the pointer than
whatever was focused a moment before, since none of them are
triggered by an actual pointer crossing (the pointer, in screen
terms, never moved - only the content under it did). Since 0.20.4,
Kohiko explicitly re-checks and corrects this right after each one,
under the same `general.focus_follows_mouse` setting above.
`focusmonitor`/`movetomonitor` are the one exception in the *other*
direction: switching monitors explicitly warps the pointer onto the
newly-focused monitor instead (also gated on
`general.focus_follows_mouse`), since correcting *focus* to match
wherever the pointer already sits would just undo the switch that was
just requested. A brand new window grabbing focus regardless of
where the pointer happens to be resting is deliberately not "corrected"
by any of this - that's the ordinary, intended policy, not a case of
the two falling out of sync.

**Every monitor has its own bar**, each showing that monitor's *own*
active workspace - Monitor 1's bar highlights workspace 1 while
Monitor 2's highlights workspace 5, independently, exactly matching
whatever `kohikoctl monitors` reports for each. The clock
and the scratchpad/notepad indicators appear on every bar. The system
tray is a single X11-wide selection, so it can only
ever dock on one bar - it stays on whichever monitor is Primary().

**Dragging a floating window (Super+LMB) across a monitor boundary
transfers it live** - grab it, drag past the edge, and it belongs to
the new monitor's workspace immediately, still glued to the cursor;
releasing the button just clamps its final position to whatever
monitor it's over so it can't end up partly off-screen. (Super+LMB on
a *tiled* window keeps doing what it always did - pick it up and drop
it onto another tile to swap the two - dragging is only "move it
around" for a floating one.)

**Workspace conflicts are rejected, never swapped or stolen:** asking
a monitor to switch to a workspace that's already visible on a
*different* monitor does nothing to either monitor except show a
notification (right there on the requesting monitor's own bar, for a
few seconds) explaining why:

```
Workspace 3 visible on monitor 1
                                        Result: nothing changes -
User asks monitor 2 to switch to it -> monitor 2's bar shows
                                        "Workspace 3 is already
                                         visible on monitor 1"
```

**New windows** open on whichever monitor is currently focused (i.e.
under the cursor), except a transient/dialog child, which always
follows its *parent's* monitor instead (see [Window rules](#window-rules)
above) - so a launcher on monitor 2 always gets its own update dialog
on monitor 2 too, even if the cursor is over monitor 1 at that instant.

**Hotplug** is handled automatically: connecting or disconnecting a
monitor re-detects the whole layout, gives any newly-connected output
its own workspace (see `monitor=` below), rebuilds each monitor's own
bar to match, and re-homes any floating window whose position no
longer lands on *any* remaining monitor onto whichever one now shows
its workspace, so nothing is ever left positioned in space that no
longer exists. A tiled window needs no such fixup - its layout ratios
simply apply to whatever monitor ends up showing that workspace next.

Pin a specific output to a specific starting workspace with
`monitor=<name>,workspace=<N>` (run `kohikoctl monitors` to see the
exact output names XRandr knows your monitors by):

```ini
monitor=HDMI-1,workspace=1
monitor=DP-1,workspace=2
```

This only affects an output the *next* time it connects (plugging it
in, or starting Kohiko with it already attached) - it deliberately
never yanks a workspace already on screen out from under a monitor
just because a rule for it changed underneath it. The `monitor=`
syntax is intentionally the same `key,key=value,...` shape
`windowrule=` uses, so more per-monitor settings can be added later
without a new config syntax.

`kohikoctl monitors` dumps the full live state as JSON - id, XRandr
output name, geometry, `workArea` (geometry minus that monitor's own
bar), which workspace is active there, and whether it's the
primary/focused one:

```json
[{"id":1,"name":"HDMI-1","x":0,"y":0,"width":1920,"height":1080,
  "workArea":{"x":0,"y":26,"width":1920,"height":1054},
  "workspace":1,"primary":true,"focused":true}]
```

## Wallpaper

Six wallpapers ship with Kohiko itself (installed to
`/usr/local/share/kohiko/wallpapers/`), and `wallpaper.default` is
already set to one of them out of the box - see `config/default.conf`.
Point it at your own image instead, or comment it out entirely for a
plain `wallpaper.background_color` background:

```
wallpaper.default=/usr/local/share/kohiko/wallpapers/nebula.png
wallpaper.mode=fill                # fill / fit / center / stretch
wallpaper.background_color=0x000000
```

- **fill** scales the image to cover the whole monitor, cropping
  whatever overflows - no distortion, but part of the image may not be
  visible.
- **fit** scales it to fit entirely within the monitor, preserving
  aspect ratio - `wallpaper.background_color` fills the letterbox/
  pillarbox bars left over on whichever axis doesn't exactly match.
- **center** shows it at its own native size, centered - cropped if
  larger than the monitor, padded with `wallpaper.background_color` if
  smaller.
- **stretch** fills the monitor exactly on both axes independently -
  simple, but distorts the image unless its aspect ratio already
  happens to match the monitor's.

Independent per-monitor and per-workspace wallpapers, on top of
`wallpaper.default` above - each is a repeatable rule, same
`key,key=value,...` shape `monitor=`/`windowrule=` already use:

```
wallpaper.monitor=eDP-1,path=/path/to/image.png
wallpaper.monitor=HDMI-1,path=/path/to/other.png,mode=fit
wallpaper.workspace=3,path=/path/to/workspace-3.png
```

`mode=` is optional on either kind of rule - falls back to
`wallpaper.mode` when left off. Where a monitor is currently showing a
workspace that also has its own rule, the workspace rule wins (see
`WallpaperManager.h` if you're curious about the exact priority
chain); `kohikoctl monitors` shows your own output names.

The wallpaper is applied the standard X11 way - a single composite
image spanning every connected monitor, set as the root window's
background, the same technique `feh`/`nitrogen`/`xwallpaper` use - so
there's no separate "wallpaper window" for gaps between tiled windows
or an empty workspace to show through; it just happens automatically.
It's also watched live: editing a wallpaper file in place, or
replacing it entirely (an editor's own atomic-save-via-rename included),
is picked up and re-applied automatically, no reload needed.

**Lock screen wallpaper** is independently configurable - its own
image, or reusing whatever the desktop is currently showing:

```
lockscreen.background_image=/path/to/lockscreen-only-image.png
lockscreen.background_mode=fill
lockscreen.use_desktop_wallpaper=false
```

If `lockscreen.background_image` is set, that's always what shows on
the lock screen, regardless of the setting below it. Leave it empty
and turn on `lockscreen.use_desktop_wallpaper` instead to have the
lock screen simply mirror the desktop wallpaper - including
per-monitor/per-workspace rules, resolved per monitor at lock time.
Leave both alone and the lock screen just uses
`lockscreen.background_color`, exactly as if no image were configured
at all.

## Autostart

Autostart does one thing: **launch programs**, once per login session.
It never decides where a window goes - that is a [window
rule](#window-rules)'s job (the one exception, `workspace<N>=` below, is
launch-and-place shorthand). In Kohiko Settings it is the **Autostart**
tab; nothing launches a program anywhere else.

Three mechanisms can name a program to start:

| Mechanism | Does |
|---|---|
| `workspace<N>=` | launch it, **and** put its window on workspace N |
| `auto_start_programs=` | launch it |
| XDG autostart `.desktop` entries | launch it (entries apps and packages install themselves) |

### `auto_start_programs=`

A space-separated list of commands, each launched once, right after the
bar/tray/launcher finish starting up - no keybind needed:

```ini
auto_start_programs=flameshot
```

Each entry runs exactly the way `exec.<n>=` does (through `/bin/sh -c`,
forced onto this session's `DISPLAY`), so anything you could put after
`exec.terminal=` works here too. Leave it empty, or delete the line, to
autostart nothing.

### Autostart on a specific workspace

`workspace<N>=` (N from 1 to `workspace.count`) is the same thing, except
each program listed also gets pinned to workspace N once its window
actually appears, instead of landing on whichever workspace happened to
be focused when Kohiko itself started:

```ini
workspace1=zen-browser
workspace2=discord telegram-desktop
workspace3=steam
```

Kohiko places it by matching the window's own `_NET_WM_PID` back to the
process it just spawned for that line, walking up the process tree to
find it (`/bin/sh -c` itself already forks one extra level before ever
running your command, and a program with its own launcher script - e.g.
Steam - adds more on top of that), which is also why this only ever
affects a window that shows up within a minute or so of Kohiko
starting - long enough to cover even a slow starter, but not so long
that the same program opening some unrelated window an hour into the
session gets redirected too. A `windowrule=` with a `workspace:` for the
same window (see [Window rules](#window-rules)) always wins over this if
both apply, since that's a more specific, deliberate override.

Landing on a workspace nothing is currently showing is deliberate:
the window opens quietly, in the background, without stealing focus
from whatever you're doing right now - exactly like a window rule's
`workspace:N` does for the same reason. That's paired with a one-line
notification on whichever monitor you're actually looking at ("Discord
opened on workspace 2") specifically so "quiet" doesn't also mean
"indistinguishable from the application having failed to open at
all" - switching to workspace N is still how you actually get to it,
this just tells you it's there.

### One program, one launch

A program named by more than one mechanism is **launched once, by the
most explicit one**: `workspace<N>=` beats `auto_start_programs=`, which
beats an XDG entry (a workspace line also says where the window goes; an
XDG entry is something a package dropped in, not something you wrote).
Kohiko logs each duplicate it skipped and why:

```
[INFO] not launching auto_start_programs entry Telegram - also listed under a workspace<N>= line, which launches it
```

"The same program" means the same executable name - path and case
ignored, leading `env`/`VAR=value` words skipped - so `Firefox`,
`/usr/bin/firefox` and `env MOZ_X11_EGL=1 firefox` are one program,
while `firefox` and `firefox-esr` are two. Two differently *named*
launchers for one application (`Telegram` and `telegram-desktop`) are
not recognised as the same; list an application in one place.

Listing a program more than once **within one mechanism** is an explicit
request for several instances and is honoured exactly as written
(`auto_start_programs=xterm xterm` opens two). There is deliberately no
global "deduplicate by executable name".

(0.21.x could start `Telegram`, `discord` and `zen-browser` twice: the
config migration appended the built-in `auto_start_programs` default - a
list that overlapped the shipped `workspace1=`/`workspace2=` lines - to
any config that lacked the key. That default is now just `flameshot`, the
same as `config/default.conf`, and the launch plan above removes any
remaining overlap in configs migrated earlier.)

### Once per login session

Autostart is a property of the login session, not of the Kohiko
process. `kohiko-session` restarts `kohiko` after a crash within the
same session, with every autostarted application still running - so the
first start of a session launches the startup programs and records that
on the X root window, and later starts in the same session leave them
alone (`autostart already ran in this login session`). The record is
tied to the login (`$XDG_SESSION_ID` where logind provides one), so a
display manager that reuses one X server for the next login still
launches that user's autostart, and it disappears with the X server. It
is also why `kohikoctl reload` never relaunches anything. To run the
list again inside a live session, start the programs yourself.

### XDG autostart (`.desktop` entries)

Alongside the two config-driven mechanisms above, Kohiko also runs
every `.desktop` entry it finds (unless the program is already launched by
one of them - see [One program, one launch](#one-program-one-launch)) under `~/.config/autostart/` and
`/etc/xdg/autostart/`, per the [freedesktop Desktop Application
Autostart Specification](https://specifications.freedesktop.org/autostart-spec/latest/) -
this is what actually launches the audio/network/Bluetooth tray
widgets (see [System tray](#system-tray) below), since their
`.desktop` files are installed to `/etc/xdg/autostart/` by `make
install`/`cmake --install` rather than listed in `auto_start_programs=`.
It runs anything else placed in either of those two directories too -
by a package, or by hand - the same way any other XDG-autostart-aware
desktop would.

An entry is skipped if it sets `Hidden=true` or
`X-GNOME-Autostart-enabled=false`, if its `TryExec=` (when set) can't
be found, or if `OnlyShowIn=`/`NotShowIn=` excludes `Kohiko` (Kohiko
sets `$XDG_CURRENT_DESKTOP=Kohiko` itself if nothing already has -
see below). A `~/.config/autostart/foo.desktop` completely overrides
(not merges with) a `/etc/xdg/autostart/foo.desktop` of the same
name, so copying one there and adding `Hidden=true` is the standard
way to turn off a single system-wide entry without touching the
original file. Like the two mechanisms above, this runs once per login
session, right after the bar/tray/launcher finish starting up, and never
again on `kohikoctl reload`.

This is also the one place `$XDG_CURRENT_DESKTOP` matters to Kohiko:
a display manager that honours `desktop/kohiko.desktop`'s
`DesktopNames=Kohiko` will usually already have set it before Kohiko
even starts, but a manual `startx`/`~/.xinitrc` launch has no display
manager around to do that translation at all - so Kohiko sets it
itself (to `Kohiko`, without overwriting an existing value) early in
startup, so `OnlyShowIn=`/`NotShowIn=` on *any* autostart entry - not
just Kohiko's own - behaves identically either way.

## Keyboard layouts / languages

Kohiko applies `keyboard.layouts=` via `setxkbmap` once at startup (and
again on reload), so it isn't limited to English - list any XKB layouts
you want, comma-separated:

```ini
keyboard.layouts=us,ua
keyboard.layout_toggle=grp:alt_shift_toggle
```

This is real XKB, so every layout listed works everywhere - in every
window, not just some of them - the same as it would under any other
window manager. `keyboard.layout_toggle` is any `setxkbmap` `grp:`
option; the default above cycles through the listed layouts with
Alt+Shift and is ignored while only one layout is configured.

Kohiko's own keybinds are unaffected by any of this either way:
`KeyboardManager` grabs `bind=` entries by physical keycode (see
[Architecture](#architecture)), so `Super+H/J/K/L` and the rest keep
working identically no matter which layout above is currently active -
only what other programs see you type changes.

## Default keybindings

| Bind                  | Action                                   |
|-----------------------|-------------------------------------------|
| `Super+Return`         | launch `exec.terminal`                    |
| `Super+D`              | toggle the native launcher                |
| `Super+N`              | toggle the native notepad                 |
| `Super+Q`              | close the focused window                  |
| `Super+Space`          | toggle floating                           |
| `Super+F`              | toggle fullscreen                         |
| `Super+F1`             | toggle scratchpad                          |
| `Super+R`              | rotate the focused split (vertical <-> horizontal) |
| `Super+Shift+R`        | flip the focused split (mirror the two panes) |
| `Print`                | screenshot via `exec.screenshot` (flameshot by default) |
| `Super+Shift+D`        | re-scan applications/files for the launcher (live update) |
| `Super+H/J/K/L`        | move focus left/down/up/right             |
| `Super+1..0`           | switch to workspace 1-10                  |
| `Super+Shift+1..0`     | send the focused window to workspace 1-10 |
| `Super+Shift+W`        | set the window rule for the focused window's application (`kohiko-choose-window`) - see [Window rules](#window-rules) |
| `Super+Shift+C`        | reload the config                         |
| `Super+Shift+Q`        | quit Kohiko                               |

A config you created before 0.22.0 won't have the `Super+Shift+W` bind
(the config migration adds missing *settings*, never keybindings).
Add `bind=SUPER+SHIFT+W choose_window` to `kohiko.conf` to get it.

Which *monitor* is focused isn't a keybind at all - it just follows
the mouse pointer (see [Multi-monitor](#multi-monitor)); `Super+LMB`
drag on a floating window also carries it across monitor boundaries
live. `focusmonitor`/`movetomonitor` remain available as commands for
anyone who wants an explicit keybind of their own.

All of the above are just entries in `kohiko.conf` - remove, remap, or add
to them freely; nothing is hardcoded.

## System tray

The bar implements the freedesktop System Tray Protocol, so applets that
dock an icon there show up at the right edge of the bar, just left of
the clock, the same way they would in any other status bar. No
configuration needed - Kohiko takes ownership of the tray selection on
startup and lays out whatever docks itself with it, left to right, in
the order it arrived. On a multi-monitor setup (every monitor has its
own bar - see [Multi-monitor](#multi-monitor)) the tray is a single
X11-wide selection, so it can only ever live on one of them - it stays
on whichever monitor is Primary(), following it if a hotplug changes
which one that is.

Kohiko ships its own native audio/network/Bluetooth tray widgets (see
the next section) rather than expecting a third-party applet like
`nm-applet` or `blueman-applet` - those still dock into the same tray
just fine if you run them instead, since this is a completely ordinary
implementation of the standard protocol either way, but there's no
need to for these three in particular.

### Tray icons are infrastructure, not managed windows

A docked tray icon is never tiled, never gets a taskbar entry, is
never eligible for normal keyboard/click focus, and is never persisted
by Session Restore - it's WM-level plumbing, the same category as the
bar itself, not an application window. This is enforced generically,
not by recognizing any particular tray application by name:
`WindowManager::Manage()` skips any window that carries an
`_XEMBED_INFO` property (the freedesktop XEmbed specification's own
required marker for a window that intends to be embedded into someone
else's window rather than managed as a normal top-level one - see
`TrayIconClient::Create()`, the only thing in this codebase that
currently sets it), so any future tray widget built the same way gets
the same treatment automatically, with no code changes needed here.
Opening the *actual* Audio/Network/Bluetooth app - as opposed to its
tray icon - creates a completely ordinary, normal, tiled window, since
that app's own window never sets this property; only the small tray
icon does.

This matters for timing as much as classification: a tray client maps
its own window immediately after requesting a dock, without waiting
for Kohiko to actually reparent it first (see
`TrayIconClient::TryDock()`'s own comment for why), so the check has
to win a real race, not just clean up after one - by the time
`SystemTray` gets around to reparenting the window into the tray a
moment later, a `WindowManager::Manage()` that didn't check this
already would have fully tiled it. See `CHANGELOG.md`'s 0.20.2 entry
for how this was found and fixed - it was a real, if fairly obscure,
consequence of the tray widgets never having actually run before
0.20.1 (see the entry just above it) meant Kohiko had genuinely never
had to classify one of these windows on a real session until then.

## Audio, network, and Bluetooth

Three standalone native applications, installed and built alongside
`kohiko`/`kohiko-settings` (see [Building](#building)) but not part of
the window manager process itself - each is an ordinary X11 client
you can also launch, alt-tab to, or window-rule like any other. All
three share one visual language with `kohiko-settings` (same dark
violet-accented theme, same card/row/badge/button styling - see
[docs/ARCHITECTURE.md](ARCHITECTURE.md#ui-toolkit-uiwidget--friends))
and are laid out for a tiling window manager first: no fixed-size
assumptions, comfortable from a ~420px-wide tiled sliver up through a
fullscreen ultra-wide monitor. A narrow window gets a single stacked
column; a wide one splits a list from its details panel (network/
Bluetooth) or reflows a row onto two lines instead of clipping
(audio); very wide windows cap their content width and center it
rather than stretching every row into one long line. Each app's main
page deliberately mirrors its own design mockup closely - anything the
mockup doesn't have room for (level meters, Ethernet/VPN management,
per-device Bluetooth trust) lives one level down, behind that page's
own "Advanced Settings" link, rather than being dropped.

- **`kohiko-audio`** - OUTPUT DEVICES and INPUT DEVICES lists (icon,
  name/type, a Default badge, live volume, and a Mute/Unmute button
  per device - click a row anywhere else to make it the default
  device), backed entirely by PipeWire (and whatever WirePlumber
  policy is in effect for it) - Kohiko doesn't talk to ALSA or
  PulseAudio directly, and doesn't replace WirePlumber's own session/
  policy management, just the UI in front of it. Live output/
  microphone level meters and a "notify when the default device
  changes" toggle are one level down, on Advanced Settings.
- **`kohiko-network`** - a Wi-Fi/VPN toolbar, a live-filtering search
  field, an AVAILABLE NETWORKS list, and a details panel for whichever
  network is selected (status, signal strength, IPv4/gateway/DNS,
  Disconnect/Connect). Backed entirely by NetworkManager over D-Bus.
  Ethernet (connect/disconnect, IPv4/IPv6/DNS/gateway/MAC info) and
  VPN (activate/deactivate existing profiles) management are one level
  down, on Advanced Settings. Setting up a brand-new VPN profile isn't
  in scope either way - that's `nm-connection-editor` or your VPN
  provider's own setup tool's job; kohiko-network manages profiles
  that already exist.
- **`kohiko-bluetooth`** - adapter power/discoverable toggles, a scan
  button, CONNECTED DEVICES and NEARBY DEVICES lists, and a details
  panel for whichever device is selected (connection status, battery
  where the device reports one, trusted status, and Pair/Connect/
  Disconnect/Forget actions appropriate to that device's current
  state). Backed entirely by BlueZ over D-Bus. The actual trust
  on/off toggle (the details panel only ever *shows* trusted status)
  is one level down, on Advanced Settings.

  Pairing needs one more piece `kohiko-bluetooth` doesn't provide
  itself: BlueZ's `Device1.Pair()` (what the Pair button calls) needs
  something registered as the system's `org.bluez.Agent1` to actually
  handle the PIN/passkey/confirmation exchange, or it has nothing to
  ask. That's `bt-agent` (from `bluez-tools`) - a genuine, minimal,
  headless agent with no GUI, no tray icon, and no notifications of
  its own. Provision the Bluetooth packages separately. With BlueZ,
  bluez-tools, bt-agent and systemctl available, the
  [Arch installer](../README.md#arch-preflight) tries to enable
  `kohiko-bt-agent.service`, a `systemd --user` unit. This
  deliberately isn't `blueman-applet`'s own pairing-agent plugin: that
  plugin is hard-coupled, in Blueman's own source, to Blueman's own
  tray icon plugin, so there's no supported way to get one without the
  other. During Bluetooth setup the script suppresses `blueman-applet`'s autostart
  entirely (a `~/.config/autostart/blueman.desktop` override, not a
  change to the system copy Blueman's own package owns) so
  `kohiko-bluetooth` is the only Bluetooth UI, while `bt-agent` takes
  over the one piece of backend functionality Blueman was otherwise
  providing. `blueman-manager` and Blueman's other GUI tools are left
  installed and still work fine if you launch them yourself - only
  the auto-started applet is suppressed. The resulting chain is:
  `bluetoothd` (BlueZ) ← `bt-agent` ← `kohiko-bluetooth` ← Kohiko's UI.

Each has a matching tray widget (`kohiko-audio-tray`,
`kohiko-network-tray`, `kohiko-bluetooth-tray`) that docks into the
system tray described above and autostarts by default via their
`desktop/kohiko-*-tray.desktop` entries, installed to
`/etc/xdg/autostart` by `make install`/`cmake --install` and run by
Kohiko's own XDG autostart handling - see [XDG
autostart](#xdg-autostart-desktop-entries) above for exactly what runs
them and when, since `auto_start_programs=` is a different,
config-driven mechanism that has nothing to do with these three.
All three tray widgets share **one mouse convention**: **left click opens
the application's main window** (or raises it, unchanged, if it is
already open - never a second copy), and **right click opens a compact
quick-action menu** whose last item is "Open ...". (Before 0.22.1 the
network and Bluetooth widgets had the two swapped relative to audio.) A
quick-menu action runs only after the menu has let go of the pointer and
keyboard, so a slow action can no longer freeze the desktop's input, and
a quick second click on the icon never runs the menu's first item. The audio tray widget's scroll wheel
adjusts the default output's volume directly. Clicking a tray widget's
"open the full app" action raises the already-running window instead
of launching a second one, the same single-instance behavior as
opening the app any other way.

**Slow operations never freeze a window.** In the Bluetooth and Network
windows, pairing, connecting, disconnecting, forgetting, trusting, VPN,
radio/power and scan operations run on worker threads with their own
private D-Bus connections (a Bluetooth connect can take 15 s, pairing 30
s; connecting to a Wi-Fi network may wait on a keyring prompt), so the
window keeps redrawing and responding. While one runs the control shows
"Working..." and is disabled, a second copy of the same operation is
refused, and when it finishes - or fails - the result is reported on the
device/network and as a desktop notification instead of being swallowed.
Closing the window never waits for a running operation. The audio
(PipeWire) window needed none of this: its operations were already
asynchronous. See [docs/AUDIO_NETWORK_BLUETOOTH.md](AUDIO_NETWORK_BLUETOOTH.md#tray-mouse-contract-and-slow-operations)
for the design.

**How this was verified.** The native apps were tested under Xvfb against
a scripted fake D-Bus (no real BlueZ, NetworkManager or PipeWire) and
synthetic input; they have **not** been run against real Bluetooth
hardware, a real NetworkManager with real networks, or a real PipeWire
graph in this release's testing.

None of these three apps or their tray widgets are built at all if
`libdbus-1-dev`/`libpipewire-0.3-dev`/`librsvg2-dev` aren't present at
build time (see [Building](#building)) - `kohiko`, `kohikoctl`, and
`kohiko-settings` build and work exactly as before either way.

Icon rendering for the tray widgets goes through the system icon theme
(`~/.config/gtk-3.0/settings.ini`'s `gtk-icon-theme-name`, falling
back to `hicolor` - see [docs/AUDIO_NETWORK_BLUETOOTH.md](AUDIO_NETWORK_BLUETOOTH.md#icon-loading)
for exactly what that does and doesn't find), then to a real file -
raster formats (PNG, XPM, ...) through Imlib2 exactly as before, but
`.svg`/`.svgz` files through `SvgRenderer` (librsvg and Cairo,
directly - see `include/SvgRenderer.h`'s own comment), not through
Imlib2's own bundled SVG loader plugin. That's a change from 0.20.1:
real testing found Imlib2's own SVG-to-pixmap bridge unreliable under
repeated use within one process (both a heap corruption and a
separate, highly reproducible pattern of X11 `BadPixmap` errors,
neither reproducible in the SVG files themselves or in librsvg's own
rendering), so 0.20.2 bypasses it entirely for vector icons rather
than attempt to work around a third-party rendering bridge with a
demonstrated reliability problem - see `CHANGELOG.md`'s 0.20.2 entry
and that same doc's "Icon loading" section for the full investigation.

See [docs/ARCHITECTURE.md](ARCHITECTURE.md) for how these three
apps are put together internally (the shared `UiWindow`/`Widget`
toolkit, the responsive layout conventions, current limitations, and
recommendations for anyone picking this up next).

## EWMH support

Kohiko advertises itself as a compliant window manager on startup, per
the EWMH/NetWM spec: it creates an invisible check window and publishes
`_NET_SUPPORTING_WM_CHECK` (proof there's a *live* WM, not a stale
property left over from one that already exited) and `_NET_SUPPORTED`
(the list below). It then keeps two more properties current for the
lifetime of the session:

- `_NET_CLIENT_LIST` - every window Kohiko currently manages, updated
  the moment one is added or removed.
- `_NET_ACTIVE_WINDOW` - whichever window is currently focused (unset
  when nothing is).

`_NET_WM_NAME` is honoured both ways: Kohiko reads it from client
windows for their title (used for `windowrule=title:` matching, and to
know when a redraw is worth triggering - not displayed directly in the
bar, see the 0.20.4 CHANGELOG entry for why), and sets it on its own
check window for the round-trip above.

Kohiko also implements the one EWMH window *state* it needs to:
`_NET_WM_STATE_FULLSCREEN`. A client can ask for it either of the two
ways the spec allows - a `_NET_WM_STATE` `ClientMessage` (add/remove/
toggle) once it's already mapped, or setting the property directly
before it's ever mapped at all (the form some toolkits use instead,
since the `ClientMessage` form is only meaningful for an already-mapped
window) - and Kohiko honours both, updating the property back to match
reality either way. `windowrule=fullscreen`/`nofullscreen` (see
[Window rules](#window-rules)) sit on top of this same mechanism.

This is what lets EWMH-aware tools that check for a compliant window
manager before trusting anything - flameshot's screenshot overlay is
the motivating example - work correctly under Kohiko instead of falling
back to less reliable window discovery, *and* actually receive the real
fullscreen they ask for once they do.

## The mouse: swap, move, and resize

These are the gestures the whole layout is built around:

- **`Super` + left-click and drag on a *tiled* window** picks it up: it
  detaches and follows the cursor exactly, and nothing else on screen
  moves while you're dragging - this is deliberately not a live
  swap-on-hover, so the only thing that happens *is* the thing you're
  doing. Whichever tiled window you're currently over gets a highlighted
  border as a preview of what you're about to swap with. Release over a
  window and the two trade places, each sliding smoothly into its new
  tile; release over empty space (or back over the window you picked up)
  and it slides back home instead. Geometry itself never changes - only
  which window occupies which tile does - the sliding motion is just
  confirming that for you, not decoration.
- **`Super` + left-click and drag on a *floating* window** just moves
  it, 1:1 with the cursor, the classic i3-style floating drag - and on
  a multi-monitor setup, dragging it across a monitor boundary
  transfers it onto the destination monitor's workspace immediately,
  live, mid-drag (see [Multi-monitor](#multi-monitor)); releasing the
  button clamps it to stay fully on whichever monitor it ends up over.
- **`Super` + right-click and drag** resizes: on a *tiled* window, the
  window you grabbed grows or shrinks in whichever direction you drag
  it, and its neighbour shrinks or grows to match, exactly like
  dragging the divider between them - updated on every reported mouse
  movement with no queued-up lag, even under a fast/laggy pointer
  (Kohiko collapses a backlog of motion events down to the latest one
  rather than working through it one at a time). On a *floating*
  window it resizes that window directly instead - whichever edge(s)
  you grabbed nearest to (an edge, or a corner for both axes at once)
  grow or shrink with the cursor while the opposite edge(s) stay put,
  clamped to the window's own minimum size and to whichever monitor
  it's on.

Both left-click gestures share one bind (`mouse.swap=`, default
`SUPER+BTN1`) - which one happens just depends on whether the window
under the cursor is tiled or floating. Resize is separately rebindable
via `mouse.resize=` (e.g. `SUPER+BTN2` for the middle button).

### The bar: workspace numbers

**Left-click a workspace number on the bar to switch to that workspace** -
exactly the same transition as `Super+<N>` (an open Launcher follows,
see above). The number boxes tile the strip with no gaps, so a click near
an edge activates the number it is on and never its neighbour; a right
or middle click, or a click beside the numbers, does nothing. Every
configured workspace has a number to click (`workspace.count`).

### Stacking, maximization and fullscreen

Smaller overlapping floats normally stay above larger floats. Click an
exposed area to focus the larger one. Equal-sized floats follow activation
history. Super+drag selects the client under the pointer. An ordinary tile
returns below floats after a drag. Dialogs and explicit above requests
have separate priorities.

Use `kohikoctl dispatch maximize` for the work area, or Super+F for the
whole output. Restore to return to the saved floating rectangle or tile
slot. A dialog remains accessible over its expanded parent.

## The launcher (Super+D)

`Super+D` opens a small centered input box - about a twelfth of the
screen's area, wide rather than square, so it reads as "a line to type
into" rather than a dialog. It opens with the cursor already in the field;
type a command, press `Enter`, and it runs (via the same `/bin/sh -c`
mechanism as `exec.*=` entries) and the box closes itself. `Escape` cancels
without running anything, and clicking anywhere outside the box also
dismisses it.

This replaced the earlier default of shelling out to `dmenu_run` - it's
Kohiko's own window, drawn the same plain-Xlib way as the bar, with no
external launcher binary required. If you'd rather use dmenu, rofi, or
similar instead, the general `exec.<name>=` + `bind=... exec <name>`
mechanism is still there for it; see the commented-out example in
`config/default.conf`.

It also stays raised above everything else for as long as it's open -
including a program that opens *while* it's up. The launcher deliberately
never uses an `XGrabKeyboard` (see its own header comment for why), so it
depends entirely on actually holding X input focus, on top, to be usable
at all; Kohiko re-raises it after every single window-stacking change for
exactly that reason, the same way `Super+N`'s notepad below does.

The application list (from `/usr/share/applications/*.desktop`,
`~/.local/share/applications/*.desktop`, and anywhere else
`$XDG_DATA_DIRS` points) and the file index (from `$HOME`) are both
cached in memory rather than re-scanned on every `Super+D` - walking
your entire home directory on every keystroke would make the launcher
feel slow. The application list watches those directories automatically
(via `inotify(7)`, no polling) and refreshes itself the moment a
`.desktop` file is installed, edited, or removed - install something new
and it just shows up, no restart or manual action needed. The file index
doesn't watch `$HOME` the same way (that would mean a watch per
subdirectory, for comparatively little benefit); `Super+Shift+D` or
`kohikoctl reloadlauncher` refreshes both immediately, live, if you ever
need to force it.

### Opening links and files

In Settings open **Default Applications**. Choose a handler and use the page's Save button. Set both HTTP and HTTPS if you want the same browser for each. Reload discards staged edits. Use `kohiko-open --list PATH` to see compatible desktop IDs, localized names and icon paths. See [Open With](../README.md#default-applications-and-open-with) for one-time selection, per-type defaults and registered URI schemes.

The launcher passes pasted URIs to their registered handlers and sends web searches to the configured browser. File search keeps its containing-folder behavior. Set `launcher.file_manager=default` to follow the directory preference. The launcher hides disabled desktop IDs even when you opt in to showing NoDisplay entries.

### While the Launcher is open

- **Your shortcuts still work.** A key that is one of your configured
  `bind=` shortcuts goes to Kohiko, not to the Launcher's input field -
  `Super+3` switches to workspace 3 instead of typing a "3". Everything
  else (digits, letters, Enter, Escape, the arrows) is the Launcher's.
- **It follows a workspace switch.** Switching workspace with it open -
  by keyboard, by clicking a workspace number on the bar, or with
  `kohikoctl` - keeps its query, selection and keyboard focus and moves
  it to the monitor that is focused now. When it closes, focus goes to a
  window on the workspace you are *on*, not to the (now hidden) window
  you opened it from.
- **A program opens where you are.** A window started from the Launcher
  appears on the workspace that is current when the *window* appears,
  never on the one the Launcher was opened on - so starting something
  slow and switching away does not drag you back. An explicit
  `workspace:` [window rule](#window-rules) still wins.
- **Enter launches exactly what was selected.** The selection is taken
  once, as a snapshot (`LaunchRequest`: the command or path as values),
  and submitted exactly once; anything typed or any list change after
  Enter cannot alter it. A launch that fails is cleaned up and does not
  leave the Launcher stuck. `kohikoctl launcher` prints its state
  (open, query, selection, position, current workspace) as JSON.

## The notepad (Super+N)

`Super+N` toggles a small native scratch-notes box: free-form multi-line
text (typing, `Enter` for a new line, `Backspace`/`Delete`,
`Ctrl+Backspace`/`Ctrl+Delete` for whole-word deletes, arrow keys,
`Home`/`End`), saved automatically to `~/.config/kohiko/notepad.txt` and
restored from there on every restart. `Escape` hides it again (saving on
the way out) without closing or discarding anything.

The bar shows a `[N]` indicator whenever the notepad has any saved content
or is currently open - a bracketed-letter indicator in the same style as
the scratchpad's `[S]`, rather than an actual emoji glyph, since relying on
one specific emoji being installed (and rendering as more than a
missing-glyph box) is fragile in a way a plain letter never is.

Deliberately, this is *not* "spawn a text editor into a hidden special
workspace and toggle it," which is the common pattern in the Hyprland
ecosystem for this kind of quick-notes utility - it's a genuinely native
widget with its own tiny text buffer, again with no toolkit or external
process involved. The trade-off is a correspondingly small feature set: no
undo, no selection, no copy/paste - it's meant for jotting something down,
not replacing a real editor.

Both the launcher and the notepad always open centered on whichever
monitor currently has the mouse cursor (falling back to the focused
monitor, then the primary one, if the cursor is outside every monitor) -
not pinned to a single monitor regardless of where you're actually
working.

## The power menu

Every bar has its own `[Power]` button on the right, next to the clock.
Clicking it opens a small popup directly under the button with exactly
three rows - Shutdown, Restart, Suspend - each running a plain shell
command configured via `power.shutdown_command`/`power.restart_command`/
`power.suspend_command` (`systemctl poweroff`/`reboot`/`suspend` by
default; see `config/default.conf`). Click a row to run it, or click
anywhere else / press `Escape` to dismiss the menu without running
anything. Whether Suspend locks the screen first is governed by
`lockscreen.after` - see [Suspend integration](#suspend-integration).

## Native lock screen

`Super+Shift+L`, `kohikoctl dispatch lock`, automatically right before
Suspend, or automatically after a period of no input (depending on
`lockscreen.after`/`lockscreen.idle_timeout_minutes` - see below) locks
the screen: full-screen on every monitor, a password field with hidden
input, `Escape` clears whatever's typed (it never unlocks), `Enter`
authenticates. No dependency on `i3lock`, `betterlockscreen`, or any
other external locker.

`lockscreen.idle_timeout_minutes` (0 by default, disabled) locks
automatically after that many minutes with no keyboard/mouse input
anywhere on the display, independent of `lockscreen.after`'s own
Suspend/startup triggers - so, for instance, `lockscreen.after=manual`
plus `lockscreen.idle_timeout_minutes=10` locks after 10 idle minutes
or on request, but never merely for suspending. Idle time is measured
via the X11 XScreenSaver extension (`XScreenSaverQueryInfo` - not
Kohiko watching its own windows' input, which would miss activity in
any other application entirely), checked roughly once a second; if
that extension isn't available at build or run time, idle-timeout
locking simply never fires; every other lock trigger is unaffected.
Watching a video (see [Display sleep](#display-sleep) below) keeps the
*display* on, but doesn't by itself reset this timer or keep the
session unlocked forever. Still fully subject to `lockscreen.after=
never`, which disables locking altogether, on-demand or automatic.

Authentication goes through PAM, using a service named `kohiko` - install
`pam/kohiko` from this repo as `/etc/pam.d/kohiko` first (see
[Building](#building)). Without it, PAM falls through to
`/etc/pam.d/other`, and what happens next depends on your distro:
Arch/Fedora/RHEL ship a strict deny-everything `other`, so the lock
screen shows up and runs but no password is ever accepted; Debian/Ubuntu's
default `other` just includes the same common-auth stack a real password
would already pass, which means an *unconfigured* lock screen could still
silently accept the right password there. Either way, install the file
rather than relying on whatever your distro's fallback happens to do.

If the current user's account has no password configured at all, locking
unlocks immediately - checked by attempting to authenticate with an empty
password right then, the same way a real attempt would be, rather than
parsing `/etc/shadow` directly.

While locked, Kohiko holds an active keyboard and pointer grab - not just
window stacking and real X input focus the way the launcher/notepad get
away with. Stacking alone wouldn't stop Kohiko's own global hotkeys
(bound as passive grabs on the root window) from still firing underneath,
or a misbehaving client that calls `XSetInputFocus` on itself directly
from stealing keystrokes - including the password itself.

That grab keeps keystrokes safe regardless of what's stacked where, but
the lock screen still needs to stay the thing actually *visible*, too:
since 0.20.4, any window that opens while locked - a startup/autostart
application in particular, which has no way to know a lock happened
after it was launched - stays behind the lock screen, never in front of
it, checked again every time. Before 0.20.4 this wasn't guaranteed:
`LockScreen` only raised itself once, at the moment of locking, so a
window opening afterward could end up on top of it - completely, not
just partially - with nothing on screen indicating the session was even
still locked. Login/keystroke safety itself was never affected either
way (the grab above already covers that independently), but a lock
screen you can't see is still a real problem of its own.

Whatever's typed is wiped from memory (overwritten with zeros, not just
`.clear()`'d - see `Utils::SecureErase`) the moment it's no longer
needed: right after a successful authentication, right after a failed
one, and on `Escape`. This is a best-effort mitigation, not a guarantee -
it can only ever reach Kohiko's own copy of the string, not anything a
prior reallocation or swap may already have copied elsewhere - but it
means a plaintext password doesn't just sit in Kohiko's own heap for the
rest of the session the way a plain `clear()` would leave it.

Integrated with systemd-logind's own session-lock mechanism, rather than
being an isolated WM feature: `loginctl lock-session` (or anything else
that asks logind to lock the current session - a suspend hook, for
instance) triggers this same lock screen, and locking/unlocking here
reports the session's locked state back to logind via `SetLockedHint()`,
so `loginctl session-status` and a display manager's own user switcher
see the truth. This is one-way on purpose: Kohiko does *not* act on
logind's own `Unlock` signal, since honoring an external unlock request
would mean bypassing the PAM check above entirely - there is still
exactly one way to unlock a locked Kohiko session, the same as always.
Gracefully absent (falling back to exactly the local-only behavior
described above) on any system without a session bus, without logind
running, or where Kohiko isn't running as a logind-managed session at
all (a bare `startx` outside any login manager, for instance) - none of
which are errors.

Surviving a crash while locked is a separate guarantee from all of the
above, and since 0.20.4 an explicit one: `kohiko-session` restarts a
crashed Kohiko automatically (see its own comment), but the restarted
process otherwise has no memory of what state the previous one was in.
Without a specific check for this, that resumes into a fully exposed,
completely unlocked desktop - confirmed by direct reproduction (lock,
then `kill -9` the running process to simulate a crash) before this
existed. A small marker file, written whenever the screen locks and
removed whenever it unlocks again normally, is checked once at startup;
if it's still there, the previous process never got as far as unlocking,
so Kohiko locks again immediately - independent of `lockscreen.after`
entirely, since this is safety recovery, not a matter of preference. A
deliberate logout while still locked clears the marker too, so a fresh
login afterward doesn't come up pre-locked for no reason.


## Suspend integration

`lockscreen.after` controls when the lock screen engages automatically:

- `never` - not even the manual lock command/keybind will lock (a
  deliberate full opt-out - e.g. a trusted single-user machine that
  doesn't want a lock screen at all).
- `manual` - only locks when you ask it to (`Super+Shift+L`/`kohikoctl
  dispatch lock`); Suspend does not lock automatically.
- `suspend` (the default) - also locks automatically right before
  Suspend.
- `always` - also locks once at Kohiko startup, on top of `suspend`'s
  automatic-before-Suspend behavior - so a freshly started (or just
  restarted) session is never reachable unlocked either.

Suspend integration itself doesn't depend on `logind`/DBus sleep
signals: since Kohiko itself is what spawns `power.suspend_command` (see
[The power menu](#the-power-menu)), it locks the screen *before* issuing
that command rather than trying to detect the resume afterward. Suspending
freezes the whole machine - X server, Kohiko, and every active grab
included - and resumes it exactly as it was, so "lock right before
suspending" and "the lock screen is already there the instant it wakes
back up" end up being the same thing, with no separate wake-detection
needed at all. If the account has no password configured, the lock screen
still briefly appears then unlocks immediately, same as any other time it
locks - see above.

Configurable via `lockscreen.*` in `config/default.conf`: background
color, an optional background image (stretched to fill each monitor) and
an optional logo (centered above the password field, drawn at a fixed
size), foreground/field/error colors, and font (falls back to
`general.font` if unset); a clock and date (each independently toggled
on/off, with their own `strftime()` format string); and independent
toggles for showing the username and/or hostname above the password
field (shown as `user@host` if both are on).

**A security note, same as every other X11 screen locker's own
documentation says of itself:** this locks the X *session* - it's exactly
as trustworthy as X11 itself is against someone with hardware access to
the machine (a VT switch, physically power-cycling it, or ptrace-level
access to the process from another account), which is a limitation of
the X11 security model generally, not something specific to Kohiko's own
implementation.

## Display sleep

By default (`general.inhibit_sleep_during_playback=true`), Kohiko keeps
the display from powering off via DPMS while there's a reason it
shouldn't, and otherwise leaves DPMS's own configured timeout (set with
`xset dpms <standby> <suspend> <off>`, same as on any other X11 window
manager - Kohiko doesn't set or manage that timeout itself) completely
alone:

- **D-Bus inhibit (the primary mechanism).** Kohiko provides the
  standard `org.freedesktop.ScreenSaver` and `org.freedesktop.
  PowerManagement` `Inhibit(application_name, reason) -> cookie`/
  `UnInhibit(cookie)` interfaces on the session bus - the same ones
  browsers (a YouTube tab in Firefox or Chromium), video players (VLC,
  mpv), and presentation software already call into on every major
  desktop specifically to keep the screen awake while they're actively
  playing, whether or not their window happens to be fullscreen. If
  something else - a full GNOME/KDE session's own screensaver service,
  say - already owns those names, Kohiko backs off entirely rather
  than fight over them; it only becomes the provider on a session that
  doesn't already have one (a bare `startx`, for instance). If an
  inhibiting application crashes without calling `UnInhibit`, its
  inhibit is released automatically the moment Kohiko notices that
  application disappear from the bus, so a crash can never wedge the
  display awake indefinitely.
- **Fullscreen fallback.** Whether or not the D-Bus service above is
  available, Kohiko also inhibits sleep any time a currently-visible
  window is fullscreen - covering content that doesn't (or, running an
  older version, can't yet) make the D-Bus call itself.

Either way, inhibiting works by periodically telling the X server
"activity just happened" (`XResetScreenSaver`) - exactly what real
keyboard/mouse input would do, and exactly the same idle counter DPMS's
own power-down timers are driven by - rather than ever touching DPMS's
configuration directly. The moment neither condition above still holds
(the video stops, the fullscreen window closes, every D-Bus inhibit is
released), this simply stops happening, and whatever idle time has
genuinely elapsed since resumes counting completely normally toward the
display's real timeout - the display still sleeps right on schedule once
you're actually away from the keyboard, exactly as if this feature
didn't exist at all.

## Fonts and languages

The bar, launcher, and notepad all draw their own text through Xft/
fontconfig (`include/Font.h`), the one dependency this project takes on
beyond plain libX11 - not for decoration, but because classic X11 core
fonts (the old `XCreateFontSet`/`Xutf8DrawString` approach this replaced)
essentially never have real glyph coverage for anything beyond Latin text
on a modern system, which meant Cyrillic, CJK, and most other scripts
silently rendered as missing-glyph boxes no matter what font name was
requested.

`general.font=` names one font, as a fontconfig pattern - not an XLFD name:

```ini
general.font=monospace:pixelsize=14
```

That font only has to cover whatever script *you* mostly type in - any
character it doesn't have (Ukrainian on a Latin-only font, Chinese on
almost any font, ...) is automatically looked up against every other font
installed on the system and drawn with whichever one actually has that
glyph, the same per-character fallback technique dwm's own Xft patch uses.
There's nothing to configure per-language: install a font that covers the
script you need (e.g. `noto-fonts-cjk` on Arch, `fonts-noto-cjk` on
Debian/Ubuntu, for Chinese/Japanese/Korean) and it's picked up automatically
the next time Kohiko starts.

If a codepoint genuinely isn't covered by any installed font, it still
falls back to drawing with `general.font=`'s own font, which typically
means a missing-glyph "tofu" box - that's a "no such font is installed"
problem, not something Kohiko's fallback logic can work around further.

## kohikoctl / IPC

Kohiko listens on a Unix socket (`/tmp/kohiko_<DISPLAY>.sock`) for simple
line-based commands, in the spirit of `hyprctl`:

```sh
kohikoctl dispatch workspace 3        # anything you could put after `bind=... `
kohikoctl dispatch close
kohikoctl dispatch focusmonitor right # see Multi-monitor above
kohikoctl dispatch choose_window       # the window-rule dialog for the focused window - see Window rules
kohikoctl clients                      # JSON: every managed window
kohikoctl monitors                     # JSON: detected monitors
kohikoctl activewindow                 # JSON: the focused window, or null
kohikoctl tree                         # JSON: the focused monitor's workspace's BSP tree (or `tree <id>` for any workspace)
kohikoctl reload
kohikoctl reloadlauncher              # re-scan applications/files live, no restart needed
kohikoctl restore-config [path]       # restore kohiko.conf from its .bak backup - works even
                                       # if kohiko isn't running; see Recovery mode below
kohikoctl configure-autologin [--undo]
                                       # opt-in display-manager autologin setup; see
                                       # Automatic login above
kohikoctl quit
```

`dispatch` accepts exactly the same action text as a `bind=` line (minus
the key combo), so anything you can bind to a key you can also trigger
from a script or a keybinding daemon that doesn't know about Kohiko
directly. `restore-config` and `configure-autologin` are the two
exceptions to all of this - neither touches the socket above at all
(the first has to work even when kohiko isn't running; the second edits
system-wide files kohiko itself has no part in) - both are plain,
direct filesystem operations instead.
